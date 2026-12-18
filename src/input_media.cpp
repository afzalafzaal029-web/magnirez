#include "resolution_converter/input_media.hpp"

#include "resolution_converter/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace upscaler {
namespace {

int interruptCallback(void*) {
    return interrupted() ? 1 : 0;
}

[[noreturn]] void throwInputError(int code, std::string_view context) {
    if (code == AVERROR_EXIT || interrupted()) {
        throw InterruptedError();
    }
    throw FfmpegError(code, context);
}

[[nodiscard]] std::string streamCodecName(const AVCodecParameters& parameters) {
    const char* name = avcodec_get_name(parameters.codec_id);
    return name != nullptr ? std::string(name) : std::string("unknown");
}

[[nodiscard]] AVStream* selectVideoStream(AVFormatContext& format) {
    AVStream* best = nullptr;
    std::int64_t bestScore = -1;

    for (unsigned index = 0; index < format.nb_streams; ++index) {
        AVStream* stream = format.streams[index];
        const AVCodecParameters* parameters = stream->codecpar;
        if (parameters->codec_type != AVMEDIA_TYPE_VIDEO) {
            continue;
        }
        if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0) {
            continue;
        }
        if (parameters->width <= 0 || parameters->height <= 0) {
            continue;
        }

        std::int64_t score = static_cast<std::int64_t>(parameters->width) *
                             static_cast<std::int64_t>(parameters->height);
        if ((stream->disposition & AV_DISPOSITION_DEFAULT) != 0) {
            score += std::int64_t{1} << 40;
        }
        if ((stream->disposition & AV_DISPOSITION_TIMED_THUMBNAILS) != 0) {
            score -= std::int64_t{1} << 30;
        }
        if (score > bestScore) {
            bestScore = score;
            best = stream;
        }
    }

    return best;
}

[[nodiscard]] AVRational sanitizedFrameRate(AVFormatContext& format,
                                            AVStream& stream) {
    AVRational rate = av_guess_frame_rate(&format, &stream, nullptr);
    if (rate.num <= 0 || rate.den <= 0) {
        rate = stream.avg_frame_rate;
    }
    if (rate.num <= 0 || rate.den <= 0) {
        rate = stream.r_frame_rate;
    }
    if (rate.num <= 0 || rate.den <= 0) {
        rate = AVRational{25, 1};
    }
    return rate;
}

[[nodiscard]] AVRational sanitizedTimeBase(AVStream& stream,
                                           AVRational frameRate) {
    AVRational timeBase = stream.time_base;
    if (timeBase.num <= 0 || timeBase.den <= 0) {
        timeBase = av_inv_q(frameRate);
    }
    if (timeBase.num <= 0 || timeBase.den <= 0) {
        timeBase = AVRational{1, 25};
    }
    return timeBase;
}

}  // namespace

void InputMedia::open(const std::filesystem::path& path) {
    close();

    AVFormatContext* raw = avformat_alloc_context();
    if (raw == nullptr) {
        throw std::bad_alloc();
    }
    raw->interrupt_callback.callback = interruptCallback;
    raw->interrupt_callback.opaque = nullptr;

    const std::string pathUtf8 = pathToUtf8(path);
    AVFormatContext* opened = raw;
    const int openResult =
        avformat_open_input(&opened, pathUtf8.c_str(), nullptr, nullptr);
    if (openResult < 0) {
        // avformat_open_input() frees the context and clears the pointer on
        // failure, so there is nothing to release here.
        throwInputError(openResult, "Opening input file '" + pathUtf8 + "'");
    }
    if (opened == nullptr) {
        throw Error("FFmpeg returned no input context for '" + pathUtf8 + "'.");
    }
    format_.reset(opened);

    const int infoResult = avformat_find_stream_info(format_.get(), nullptr);
    if (infoResult < 0) {
        throwInputError(infoResult,
                        "Reading stream information from '" + pathUtf8 + "'");
    }

    videoStream_ = selectVideoStream(*format_);
    if (videoStream_ == nullptr) {
        throw Error("No usable video stream was found in '" + pathUtf8 + "'.");
    }

    const AVCodecParameters* parameters = videoStream_->codecpar;
    videoInfo_.streamIndex = videoStream_->index;
    videoInfo_.width = parameters->width;
    videoInfo_.height = parameters->height;
    videoInfo_.pixelFormat = static_cast<AVPixelFormat>(parameters->format);
    if (videoInfo_.pixelFormat == AV_PIX_FMT_NONE) {
        logWarning("The source pixel format is unspecified; assuming yuv420p.");
        videoInfo_.pixelFormat = AV_PIX_FMT_YUV420P;
    }
    videoInfo_.colorRange = parameters->color_range;
    videoInfo_.colorSpace = parameters->color_space;
    videoInfo_.colorPrimaries = parameters->color_primaries;
    videoInfo_.colorTrc = parameters->color_trc;
    videoInfo_.chromaLocation = parameters->chroma_location;
    videoInfo_.codecName = streamCodecName(*parameters);
    videoInfo_.interlaced =
        parameters->field_order != AV_FIELD_PROGRESSIVE &&
        parameters->field_order != AV_FIELD_UNKNOWN;

    AVRational aspectRatio =
        av_guess_sample_aspect_ratio(format_.get(), videoStream_, nullptr);
    if (aspectRatio.num <= 0 || aspectRatio.den <= 0) {
        aspectRatio = AVRational{1, 1};
    }
    videoInfo_.sampleAspectRatio = aspectRatio;

    videoInfo_.frameRate = sanitizedFrameRate(*format_, *videoStream_);
    videoInfo_.timeBase =
        sanitizedTimeBase(*videoStream_, videoInfo_.frameRate);

    double duration = 0.0;
    if (format_->duration != AV_NOPTS_VALUE && format_->duration > 0) {
        duration = static_cast<double>(format_->duration) / AV_TIME_BASE;
    } else if (videoStream_->duration != AV_NOPTS_VALUE &&
               videoStream_->duration > 0) {
        duration = static_cast<double>(videoStream_->duration) *
                   av_q2d(videoStream_->time_base);
    }
    durationSeconds_ = std::max(0.0, duration);
    videoInfo_.durationSeconds = durationSeconds_;

    if (videoStream_->nb_frames > 0) {
        videoInfo_.frameCount = videoStream_->nb_frames;
    } else if (durationSeconds_ > 0.0) {
        const double fps = av_q2d(videoInfo_.frameRate);
        if (fps > 0.0) {
            videoInfo_.frameCount =
                static_cast<std::int64_t>(std::llround(durationSeconds_ * fps));
        }
    }

    formatName_ = format_->iformat != nullptr && format_->iformat->name != nullptr
                      ? format_->iformat->name
                      : "";
    formatLongName_ =
        format_->iformat != nullptr && format_->iformat->long_name != nullptr
            ? format_->iformat->long_name
            : formatName_;

    if (videoInfo_.interlaced) {
        logWarning("The source appears to be interlaced; scaling is performed "
                   "on the decoded frames without deinterlacing.");
    }

    logDebug("Opened input: container=" + formatName_ +
             ", streams=" + std::to_string(format_->nb_streams) +
             ", duration=" + formatDuration(durationSeconds_) +
             ", video stream #" + std::to_string(videoInfo_.streamIndex) +
             " codec=" + videoInfo_.codecName +
             " size=" + std::to_string(videoInfo_.width) + "x" +
             std::to_string(videoInfo_.height) +
             " fps=" + std::to_string(av_q2d(videoInfo_.frameRate)));
}

void InputMedia::close() noexcept {
    format_.reset();
    videoStream_ = nullptr;
    videoInfo_ = {};
    formatName_.clear();
    formatLongName_.clear();
    durationSeconds_ = 0.0;
}

bool InputMedia::readPacket(AVPacket& packet) {
    if (!format_) {
        throw Error("Input was read before it was opened.");
    }

    av_packet_unref(&packet);
    const int result = av_read_frame(format_.get(), &packet);
    if (result == AVERROR_EOF) {
        return false;
    }
    if (result < 0) {
        throwInputError(result, "Reading the next input packet");
    }
    return true;
}

}  // namespace upscaler
