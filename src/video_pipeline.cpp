#include "resolution_converter/video_pipeline.hpp"

#include "resolution_converter/common.hpp"
#include "resolution_converter/progress.hpp"

#include <algorithm>
#include <string>

namespace upscaler {
namespace {

[[nodiscard]] int64_t fallbackFrameDuration(AVRational frameRate,
                                            AVRational timeBase) {
    if (frameRate.num <= 0 || frameRate.den <= 0 || timeBase.num <= 0 ||
        timeBase.den <= 0) {
        return 1;
    }
    const int64_t duration =
        av_rescale_q(1, av_inv_q(frameRate), timeBase);
    return duration > 0 ? duration : 1;
}

}  // namespace

VideoPipeline::VideoPipeline(const InputMedia& input,
                             const ResolutionPlan& plan, Muxer& muxer,
                             AVStream& outputStream, OpenedEncoder encoder,
                             ProgressReporter& progress)
    : input_(input),
      plan_(plan),
      muxer_(muxer),
      outputStream_(outputStream),
      encoder_(std::move(encoder)),
      progress_(progress),
      decodedFrame_(ffmpeg::makeFrame()),
      scaledFrame_(ffmpeg::makeFrame()),
      encodedPacket_(ffmpeg::makePacket()) {
    inputTimeBase_ = input.videoStream()->time_base;
    if (inputTimeBase_.num <= 0 || inputTimeBase_.den <= 0) {
        inputTimeBase_ = AVRational{1, 25};
    }
    openDecoder();
    initializeScaler();

    logDebug("Video pipeline: " + std::to_string(plan_.source.width) + "x" +
             std::to_string(plan_.source.height) + " -> " +
             std::to_string(plan_.target.width) + "x" +
             std::to_string(plan_.target.height) + ", input " +
             pixelFormatName(input_.videoInfo().pixelFormat) + " -> " +
             pixelFormatName(encoder_.context->pix_fmt) + ", time base " +
             std::to_string(encoder_.context->time_base.num) + "/" +
             std::to_string(encoder_.context->time_base.den));
}

void VideoPipeline::openDecoder() {
    AVStream* stream = input_.videoStream();
    const AVCodecParameters* parameters = stream->codecpar;
    const AVCodec* codec = avcodec_find_decoder(parameters->codec_id);
    if (codec == nullptr) {
        throw Error("No video decoder is available for codec '" +
                    input_.videoInfo().codecName + "'.");
    }

    decoder_ = ffmpeg::makeCodecContext(codec);
    throwIfError(avcodec_parameters_to_context(decoder_.get(), parameters),
                 "Initializing the video decoder for '" +
                     input_.videoInfo().codecName + "'");
    decoder_->pkt_timebase = inputTimeBase_;
    decoder_->thread_count = 0;
    throwIfError(avcodec_open2(decoder_.get(), codec, nullptr),
                 "Opening the video decoder for '" +
                     input_.videoInfo().codecName + "'");
}

void VideoPipeline::initializeScaler() {
    SwsContext* raw = sws_alloc_context();
    if (raw == nullptr) {
        throw std::bad_alloc();
    }
    ffmpeg::SwsContextPtr scaler(raw);
    scaler->flags = SWS_LANCZOS | SWS_ACCURATE_RND | SWS_BITEXACT;
    scaler->threads = 0;
    scaler_ = std::move(scaler);
}

void VideoPipeline::configureScaledFrame() {
    scaledFrame_->format = encoder_.context->pix_fmt;
    scaledFrame_->width = plan_.target.width;
    scaledFrame_->height = plan_.target.height;
    scaledFrame_->sample_aspect_ratio = AVRational{1, 1};
    scaledFrame_->color_range = encoder_.context->color_range;
    scaledFrame_->colorspace = encoder_.context->colorspace;
    scaledFrame_->color_primaries = encoder_.context->color_primaries;
    scaledFrame_->color_trc = encoder_.context->color_trc;
    scaledFrame_->chroma_location = encoder_.context->chroma_sample_location;
}

void VideoPipeline::ensureScaledFrame() {
    if (scaledFrame_->buf[0] == nullptr) {
        configureScaledFrame();
        const int allocateResult = av_frame_get_buffer(scaledFrame_.get(), 32);
        if (allocateResult < 0) {
            throw FfmpegError(allocateResult,
                              "Allocating the scaled output frame");
        }
        return;
    }

    const int writableResult = av_frame_make_writable(scaledFrame_.get());
    if (writableResult < 0) {
        av_frame_unref(scaledFrame_.get());
        configureScaledFrame();
        throwIfError(av_frame_get_buffer(scaledFrame_.get(), 32),
                     "Reallocating the scaled output frame");
    }
}

bool VideoPipeline::processPacket(const AVPacket& packet) {
    if (packet.stream_index != input_.videoInfo().streamIndex) {
        return false;
    }
    if (decoderEof_) {
        return true;
    }

    int result = avcodec_send_packet(decoder_.get(), &packet);
    if (result == AVERROR(EAGAIN)) {
        drainDecoderFrames();
        result = avcodec_send_packet(decoder_.get(), &packet);
    }
    if (result == AVERROR_EOF) {
        decoderEof_ = true;
        return true;
    }
    throwIfError(result, "Submitting a video packet to the decoder");
    drainDecoderFrames();
    return true;
}

void VideoPipeline::drainDecoderFrames() {
    while (true) {
        const int result =
            avcodec_receive_frame(decoder_.get(), decodedFrame_.get());
        if (result == AVERROR(EAGAIN)) {
            return;
        }
        if (result == AVERROR_EOF) {
            decoderEof_ = true;
            return;
        }
        throwIfError(result, "Decoding a video frame");

        processDecodedFrame(decodedFrame_.get());
        av_frame_unref(decodedFrame_.get());
    }
}

void VideoPipeline::processDecodedFrame(AVFrame* frame) {
    const AVPixelFormat sourceFormat =
        static_cast<AVPixelFormat>(frame->format);
    if (frame->width <= 0 || frame->height <= 0) {
        throw Error("The decoder returned a frame with invalid dimensions.");
    }
    if (sourceFormat == AV_PIX_FMT_NONE) {
        throw Error("The decoder returned a frame with an unknown pixel format.");
    }

    const AVRational frameTimeBase =
        (frame->time_base.num > 0 && frame->time_base.den > 0)
            ? frame->time_base
            : inputTimeBase_;

    int64_t sourcePts = frame->pts;
    if (sourcePts == AV_NOPTS_VALUE) {
        sourcePts = frame->best_effort_timestamp;
    }

    int64_t frameDuration = frame->duration;
    if (frameDuration <= 0) {
        frameDuration = fallbackFrameDuration(input_.videoInfo().frameRate,
                                              frameTimeBase);
    }

    const int64_t durationInInputTimeBase =
        std::max<int64_t>(
            1, av_rescale_q(frameDuration, frameTimeBase, inputTimeBase_));
    const int64_t mediaPts =
        sourcePts != AV_NOPTS_VALUE
            ? av_rescale_q(sourcePts, frameTimeBase, inputTimeBase_)
            : generatedPts_;
    const double mediaSeconds =
        static_cast<double>(mediaPts) * av_q2d(inputTimeBase_);

    int64_t encodePts = 0;
    if (sourcePts != AV_NOPTS_VALUE) {
        encodePts =
            av_rescale_q(sourcePts, frameTimeBase, encoder_.context->time_base);
    } else {
        encodePts = av_rescale_q(generatedPts_, inputTimeBase_,
                                 encoder_.context->time_base);
    }
    if (lastEncoderPts_ != AV_NOPTS_VALUE && encodePts <= lastEncoderPts_) {
        int64_t step = fallbackFrameDuration(input_.videoInfo().frameRate,
                                             encoder_.context->time_base);
        if (step <= 0) {
            step = 1;
        }
        encodePts = lastEncoderPts_ + step;
    }

    int64_t encodeDuration =
        av_rescale_q(frameDuration, frameTimeBase, encoder_.context->time_base);
    if (encodeDuration <= 0) {
        encodeDuration =
            fallbackFrameDuration(input_.videoInfo().frameRate,
                                  encoder_.context->time_base);
    }
    generatedPts_ = mediaPts + durationInInputTimeBase;

    if (frame->color_range == AVCOL_RANGE_UNSPECIFIED) {
        frame->color_range = effectiveColorRange(AVCOL_RANGE_UNSPECIFIED,
                                                 sourceFormat);
    }

    // The scaler rejects a mismatch between interlaced and progressive frames.
    // This tool does not deinterlace, so scale the decoded frame as-is and let
    // the encoder produce progressive output.
    frame->flags &=
        ~(AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_TOP_FIELD_FIRST);

    ensureScaledFrame();
    scaledFrame_->pts = encodePts;
    scaledFrame_->duration = encodeDuration;
    scaledFrame_->time_base = encoder_.context->time_base;
    scaledFrame_->sample_aspect_ratio = AVRational{1, 1};
    scaledFrame_->color_range = encoder_.context->color_range;
    scaledFrame_->colorspace =
        frame->colorspace != AVCOL_SPC_UNSPECIFIED
            ? frame->colorspace
            : encoder_.context->colorspace;
    scaledFrame_->color_primaries =
        frame->color_primaries != AVCOL_PRI_UNSPECIFIED
            ? frame->color_primaries
            : encoder_.context->color_primaries;
    scaledFrame_->color_trc =
        frame->color_trc != AVCOL_TRC_UNSPECIFIED
            ? frame->color_trc
            : encoder_.context->color_trc;
    scaledFrame_->chroma_location = encoder_.context->chroma_sample_location;

    const int scaleResult =
        sws_scale_frame(scaler_.get(), scaledFrame_.get(), frame);
    if (scaleResult < 0) {
        throw FfmpegError(scaleResult,
                          "Scaling " + std::to_string(frame->width) + "x" +
                              std::to_string(frame->height) + " " +
                              pixelFormatName(sourceFormat) + " to " +
                              std::to_string(plan_.target.width) + "x" +
                              std::to_string(plan_.target.height) + " " +
                              pixelFormatName(encoder_.context->pix_fmt));
    }

    // Keep frame properties intact even if a scaler implementation resets
    // them while writing the destination frame.
    scaledFrame_->pts = encodePts;
    scaledFrame_->duration = encodeDuration;
    scaledFrame_->time_base = encoder_.context->time_base;
    scaledFrame_->sample_aspect_ratio = AVRational{1, 1};
    scaledFrame_->color_range = encoder_.context->color_range;

    lastEncoderPts_ = encodePts;
    sendScaledFrame(encodePts, encodeDuration, mediaSeconds);
}

void VideoPipeline::sendScaledFrame(int64_t pts, int64_t duration,
                                    double mediaSeconds) {
    int result = avcodec_send_frame(encoder_.context.get(), scaledFrame_.get());
    if (result == AVERROR(EAGAIN)) {
        drainEncoderPackets();
        result = avcodec_send_frame(encoder_.context.get(), scaledFrame_.get());
    }
    if (result == AVERROR_EOF) {
        encoderEof_ = true;
        return;
    }
    throwIfError(result, "Submitting a frame to encoder " +
                             encoder_.selection.name);

    drainEncoderPackets();
    ++encodedFrames_;
    progress_.update(encodedFrames_, mediaSeconds);

    logDebug("Encoded frame #" + std::to_string(encodedFrames_) + " pts=" +
             std::to_string(pts) + " duration=" + std::to_string(duration));
}

void VideoPipeline::drainEncoderPackets() {
    if (encoderEof_) {
        return;
    }

    while (true) {
        av_packet_unref(encodedPacket_.get());
        const int result =
            avcodec_receive_packet(encoder_.context.get(), encodedPacket_.get());
        if (result == AVERROR(EAGAIN)) {
            return;
        }
        if (result == AVERROR_EOF) {
            encoderEof_ = true;
            return;
        }
        throwIfError(result, "Receiving an encoded video packet");
        muxer_.writePacket(*encodedPacket_, outputStream_,
                           encoder_.context->time_base);
    }
}

void VideoPipeline::flush() {
    // 1. Signal EOF to the decoder and drain all remaining frames. Each frame
    //    is scaled and submitted to the encoder before the encoder is flushed.
    if (!decoderEof_) {
        while (true) {
            const int result = avcodec_send_packet(decoder_.get(), nullptr);
            if (result == AVERROR(EAGAIN)) {
                drainDecoderFrames();
                continue;
            }
            if (result != AVERROR_EOF) {
                throwIfError(result, "Flushing the video decoder");
            }
            break;
        }
        decoderEof_ = true;
        drainDecoderFrames();
    }

    // 2. Signal EOF to the encoder and drain every delayed packet.
    if (!encoderEof_) {
        while (true) {
            const int result =
                avcodec_send_frame(encoder_.context.get(), nullptr);
            if (result == AVERROR(EAGAIN)) {
                drainEncoderPackets();
                continue;
            }
            if (result < 0 && result != AVERROR_EOF) {
                throwIfError(result, "Flushing encoder " +
                                         encoder_.selection.name);
            }
            break;
        }
        drainEncoderPackets();
        if (!encoderEof_) {
            throw Error("Encoder " + encoder_.selection.name +
                        " did not finish draining after being flushed.");
        }
    }
}

}  // namespace upscaler
