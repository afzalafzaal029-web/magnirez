#include "resolution_converter/audio_pipeline.hpp"

#include "resolution_converter/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace upscaler {
namespace {

[[nodiscard]] std::string codecName(AVCodecID codecId) {
    const char* name = avcodec_get_name(codecId);
    return name != nullptr ? std::string(name) : std::string("unknown");
}

[[nodiscard]] std::string outputFormatName(const AVOutputFormat& format) {
    if (format.long_name != nullptr) {
        return format.long_name;
    }
    return format.name != nullptr ? format.name : "unknown";
}

[[nodiscard]] bool containerSupportsCodec(const AVOutputFormat& format,
                                          AVCodecID codecId) {
    if (codecId == AV_CODEC_ID_NONE) {
        return false;
    }
    const int result =
        avformat_query_codec(&format, codecId, FF_COMPLIANCE_NORMAL);
    // A negative result means the query is unsupported; let the muxer try.
    return result != 0;
}

struct ChosenAudioConfig {
    int sampleRate = 0;
    AVSampleFormat sampleFormat = AV_SAMPLE_FMT_FLTP;
    AVChannelLayout layout{};

    ChosenAudioConfig() = default;
    ChosenAudioConfig(const ChosenAudioConfig&) = delete;
    ChosenAudioConfig& operator=(const ChosenAudioConfig&) = delete;

    ChosenAudioConfig(ChosenAudioConfig&& other) noexcept
        : sampleRate(other.sampleRate),
          sampleFormat(other.sampleFormat),
          layout(other.layout) {
        other.layout = AVChannelLayout{};
    }

    ~ChosenAudioConfig() { av_channel_layout_uninit(&layout); }
};

[[nodiscard]] int pickSampleRate(const AVCodec& codec, int sourceRate) {
    const int* rates = nullptr;
    int count = 0;
    const int result = avcodec_get_supported_config(
        nullptr, &codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0,
        reinterpret_cast<const void**>(&rates), &count);

    std::vector<int> supported;
    if (result >= 0 && rates != nullptr) {
        for (int index = 0; index < count; ++index) {
            if (rates[index] <= 0) {
                break;
            }
            supported.push_back(rates[index]);
        }
    }
    if (supported.empty()) {
        supported = {96000, 88200, 64000, 48000, 44100, 32000,
                     24000, 22050, 16000, 12000, 11025, 8000, 7350};
    }

    if (sourceRate <= 0) {
        return std::find(supported.begin(), supported.end(), 48000) !=
                       supported.end()
                   ? 48000
                   : supported.front();
    }

    int best = supported.front();
    int bestDistance = std::abs(best - sourceRate);
    for (const int rate : supported) {
        const int distance = std::abs(rate - sourceRate);
        if (distance < bestDistance ||
            (distance == bestDistance && rate > best)) {
            best = rate;
            bestDistance = distance;
        }
    }
    return best;
}

[[nodiscard]] AVSampleFormat pickSampleFormat(const AVCodec& codec) {
    const AVSampleFormat* formats = nullptr;
    int count = 0;
    const int result = avcodec_get_supported_config(
        nullptr, &codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
        reinterpret_cast<const void**>(&formats), &count);
    if (result >= 0 && formats != nullptr) {
        for (int index = 0; index < count; ++index) {
            if (formats[index] == AV_SAMPLE_FMT_NONE) {
                break;
            }
            if (av_get_bytes_per_sample(formats[index]) > 0) {
                return formats[index];
            }
        }
    }
    return AV_SAMPLE_FMT_FLTP;
}

// Returns an owned native-order layout. Unspecified layouts (common for PCM
// streams stored in Matroska) are converted to the default native layout for
// the channel count so that both libswresample and the AAC encoder can map the
// channels unambiguously.
[[nodiscard]] AVChannelLayout normalizeChannelLayout(
    const AVChannelLayout& input) {
    AVChannelLayout layout{};
    if (input.order != AV_CHANNEL_ORDER_UNSPEC &&
        av_channel_layout_check(&input) && input.nb_channels > 0) {
        if (av_channel_layout_copy(&layout, &input) < 0) {
            av_channel_layout_uninit(&layout);
        }
    }
    if (!av_channel_layout_check(&layout) || layout.nb_channels <= 0 ||
        layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_uninit(&layout);
        const int channels = input.nb_channels > 0 ? input.nb_channels : 2;
        av_channel_layout_default(&layout, channels);
    }
    if (!av_channel_layout_check(&layout) || layout.nb_channels <= 0 ||
        layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_uninit(&layout);
        av_channel_layout_default(&layout, 2);
    }
    return layout;
}

[[nodiscard]] AVChannelLayout sourceChannelLayout(
    const AVCodecParameters& parameters) {
    return normalizeChannelLayout(parameters.ch_layout);
}

void pickChannelLayout(const AVCodec& codec,
                       const AVCodecParameters& parameters,
                       AVChannelLayout& output) {
    AVChannelLayout source = sourceChannelLayout(parameters);
    const int sourceChannels = source.nb_channels;

    const AVChannelLayout* layouts = nullptr;
    int count = 0;
    const int result = avcodec_get_supported_config(
        nullptr, &codec, AV_CODEC_CONFIG_CHANNEL_LAYOUT, 0,
        reinterpret_cast<const void**>(&layouts), &count);

    if (result < 0 || layouts == nullptr || count <= 0) {
        // The native AAC encoder supports standard layouts up to 7.1 even
        // though it does not advertise a layout configuration list. Keep
        // standard layouts (normalized above) and only downmix > 8 channels.
        if (sourceChannels <= 8) {
            av_channel_layout_copy(&output, &source);
        } else {
            av_channel_layout_default(&output, 2);
        }
        av_channel_layout_uninit(&source);
        return;
    }

    auto copyLayout = [&](const AVChannelLayout& layout) {
        av_channel_layout_uninit(&output);
        av_channel_layout_copy(&output, &layout);
    };

    for (int index = 0; index < count; ++index) {
        if (layouts[index].nb_channels <= 0) {
            break;
        }
        if (av_channel_layout_compare(&layouts[index], &source) == 0) {
            copyLayout(layouts[index]);
            av_channel_layout_uninit(&source);
            return;
        }
    }

    for (int index = 0; index < count; ++index) {
        if (layouts[index].nb_channels <= 0) {
            break;
        }
        if (layouts[index].nb_channels == sourceChannels) {
            copyLayout(layouts[index]);
            av_channel_layout_uninit(&source);
            return;
        }
    }

    const int wanted = sourceChannels == 1 ? 1 : 2;
    for (int index = 0; index < count; ++index) {
        if (layouts[index].nb_channels <= 0) {
            break;
        }
        if (layouts[index].nb_channels == wanted) {
            copyLayout(layouts[index]);
            av_channel_layout_uninit(&source);
            return;
        }
    }

    for (int index = 0; index < count; ++index) {
        if (layouts[index].nb_channels > 0) {
            copyLayout(layouts[index]);
            av_channel_layout_uninit(&source);
            return;
        }
    }

    av_channel_layout_default(&output, wanted);
    av_channel_layout_uninit(&source);
}

[[nodiscard]] ChosenAudioConfig chooseAudioConfig(
    const AVCodec& encoder, const AVCodecParameters& parameters) {
    ChosenAudioConfig config;
    config.sampleRate = pickSampleRate(encoder, parameters.sample_rate);
    config.sampleFormat = pickSampleFormat(encoder);
    pickChannelLayout(encoder, parameters, config.layout);
    if (!av_channel_layout_check(&config.layout) ||
        config.layout.nb_channels <= 0) {
        av_channel_layout_uninit(&config.layout);
        av_channel_layout_default(&config.layout, 2);
    }
    return config;
}

[[nodiscard]] std::string describeChannels(const AVChannelLayout& layout) {
    char buffer[128] = {};
    if (av_channel_layout_describe(&layout, buffer, sizeof(buffer)) > 0) {
        return std::string(buffer);
    }
    return std::to_string(layout.nb_channels) + " ch";
}

}  // namespace

std::vector<AudioStreamPlan> planAudioStreams(
    const AVFormatContext& input, const AVOutputFormat& outputFormat,
    const Options& options) {
    std::vector<AudioStreamPlan> plans;
    if (!options.copyAudio) {
        return plans;
    }

    const AVCodec* aacEncoder = avcodec_find_encoder_by_name("aac");
    if (aacEncoder == nullptr) {
        aacEncoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
    }

    for (unsigned index = 0; index < input.nb_streams; ++index) {
        const AVStream* stream = input.streams[index];
        if (stream == nullptr || stream->codecpar == nullptr) {
            continue;
        }
        const AVCodecParameters& parameters = *stream->codecpar;
        if (parameters.codec_type != AVMEDIA_TYPE_AUDIO) {
            continue;
        }

        AudioStreamPlan plan;
        plan.streamIndex = index;
        plan.codecId = parameters.codec_id;
        plan.sampleRate = parameters.sample_rate;
        plan.channels = parameters.ch_layout.nb_channels;
        if (plan.channels <= 0) {
            plan.channels = 2;
        }

        const bool supported =
            containerSupportsCodec(outputFormat, parameters.codec_id);
        switch (options.audioMode) {
        case AudioMode::Copy:
            if (!supported) {
                throw Error(
                    "Audio stream #" + std::to_string(index) + " (" +
                    codecName(parameters.codec_id) +
                    ") cannot be stream-copied into the selected container (" +
                    outputFormatName(outputFormat) +
                    "). Use --audio-mode auto or --audio-mode aac.");
            }
            plan.action = AudioAction::Copy;
            plan.note = "stream copy";
            break;
        case AudioMode::Aac:
            plan.action = AudioAction::Transcode;
            break;
        case AudioMode::Auto:
            if (supported) {
                plan.action = AudioAction::Copy;
                plan.note = "stream copy";
            } else {
                plan.action = AudioAction::Transcode;
                plan.note = "AAC fallback (" +
                            codecName(parameters.codec_id) +
                            " is not supported by the container)";
            }
            break;
        }

        if (plan.action == AudioAction::Transcode) {
            if (aacEncoder == nullptr) {
                throw Error(
                    "Audio stream #" + std::to_string(index) +
                    " must be transcoded, but this FFmpeg build has no AAC "
                    "encoder.");
            }
            const ChosenAudioConfig config =
                chooseAudioConfig(*aacEncoder, parameters);
            plan.outputSampleRate = config.sampleRate;
            plan.outputChannels = config.layout.nb_channels;
            if (!plan.note.empty()) {
                plan.note += "; ";
            }
            plan.note += "AAC " + std::to_string(config.sampleRate / 1000) +
                         " kHz, " + describeChannels(config.layout) + ", " +
                         std::to_string(options.audioBitrate / 1000) + " kb/s";
            if (plan.channels > config.layout.nb_channels) {
                plan.note += " (downmixed)";
            }
        }

        plans.push_back(std::move(plan));
    }

    return plans;
}

struct AudioPipeline::StreamState {
    AudioAction action = AudioAction::Skip;
    unsigned int inputIndex = 0;
    AVStream* inputStream = nullptr;
    AVStream* outputStream = nullptr;
    AVRational sourceTimeBase{1, 1000};

    ffmpeg::CodecContextPtr decoder;
    ffmpeg::CodecContextPtr encoder;
    ffmpeg::SwrContextPtr resampler;
    ffmpeg::AudioFifoPtr fifo;
    ffmpeg::FramePtr decodedFrame;
    ffmpeg::FramePtr encodedFrame;
    ffmpeg::PacketPtr packet;

    AVChannelLayout resamplerInputLayout{};
    int resamplerInputRate = 0;
    AVSampleFormat resamplerInputFormat = AV_SAMPLE_FMT_NONE;
    bool resamplerInitialized = false;

    bool decoderEof = false;
    bool encoderEof = false;
    bool ptsInitialized = false;
    int encoderFrameSize = 0;
    int64_t nextPts = 0;

    ~StreamState() { av_channel_layout_uninit(&resamplerInputLayout); }
};

AudioPipeline::AudioPipeline(const InputMedia& input, Muxer& muxer,
                             const Options& options,
                             const std::vector<AudioStreamPlan>& plan)
    : input_(input), muxer_(muxer) {
    const AVFormatContext* format = input.context();
    if (format == nullptr) {
        throw Error("The audio pipeline requires an opened input file.");
    }

    streams_.reserve(plan.size());
    for (const AudioStreamPlan& item : plan) {
        if (item.streamIndex >= format->nb_streams) {
            throw Error("Internal error: audio stream index is out of range.");
        }

        auto state = std::make_unique<StreamState>();
        state->action = item.action;
        state->inputIndex = item.streamIndex;
        state->inputStream = format->streams[item.streamIndex];
        state->sourceTimeBase = state->inputStream->time_base;
        if (state->sourceTimeBase.num <= 0 ||
            state->sourceTimeBase.den <= 0) {
            state->sourceTimeBase = AVRational{1, 1000};
        }

        if (state->action == AudioAction::Copy) {
            state->outputStream = muxer_.addCopiedStream(
                *state->inputStream, AVMEDIA_TYPE_AUDIO);
        } else if (state->action == AudioAction::Transcode) {
            openTranscoder(*state, options);
            state->outputStream = muxer_.addEncodedAudioStream(
                *state->encoder, *state->inputStream);
        }

        streams_.push_back(std::move(state));
    }
}

AudioPipeline::~AudioPipeline() = default;

void AudioPipeline::openTranscoder(StreamState& state, const Options& options) {
    const AVCodecParameters* parameters = state.inputStream->codecpar;
    const AVCodec* decoderCodec =
        avcodec_find_decoder(parameters->codec_id);
    if (decoderCodec == nullptr) {
        throw Error("No audio decoder is available for codec '" +
                    codecName(parameters->codec_id) + "'.");
    }

    state.decoder = ffmpeg::makeCodecContext(decoderCodec);
    throwIfError(avcodec_parameters_to_context(state.decoder.get(), parameters),
                 "Initializing the audio decoder for '" +
                     codecName(parameters->codec_id) + "'");
    state.decoder->pkt_timebase = state.sourceTimeBase;
    throwIfError(avcodec_open2(state.decoder.get(), decoderCodec, nullptr),
                 "Opening the audio decoder for '" +
                     codecName(parameters->codec_id) + "'");

    const AVCodec* encoderCodec = avcodec_find_encoder_by_name("aac");
    if (encoderCodec == nullptr) {
        encoderCodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    }
    if (encoderCodec == nullptr) {
        throw Error("No AAC encoder is available in this FFmpeg build.");
    }

    ChosenAudioConfig config = chooseAudioConfig(*encoderCodec, *parameters);
    state.encoder = ffmpeg::makeCodecContext(encoderCodec);
    AVCodecContext* encoder = state.encoder.get();
    encoder->sample_rate = config.sampleRate;
    encoder->sample_fmt = config.sampleFormat;
    throwIfError(av_channel_layout_copy(&encoder->ch_layout, &config.layout),
                 "Configuring the AAC channel layout");
    encoder->time_base = AVRational{1, config.sampleRate};
    encoder->bit_rate = static_cast<int64_t>(options.audioBitrate);
    encoder->thread_count = 0;
    if (muxer_.outputFormat() != nullptr &&
        (muxer_.outputFormat()->flags & AVFMT_GLOBALHEADER) != 0) {
        encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    throwIfError(avcodec_open2(encoder, encoderCodec, nullptr),
                 "Opening the AAC encoder");

    state.encoderFrameSize = encoder->frame_size;
    if (state.encoderFrameSize <= 0) {
        state.encoderFrameSize = 1024;
    }

    const int channels = encoder->ch_layout.nb_channels;
    if (channels <= 0) {
        throw Error("The AAC encoder selected an invalid channel layout.");
    }

    state.fifo.reset(av_audio_fifo_alloc(
        encoder->sample_fmt, channels, state.encoderFrameSize));
    if (!state.fifo) {
        throw std::bad_alloc();
    }

    state.decodedFrame = ffmpeg::makeFrame();
    state.packet = ffmpeg::makePacket();

    state.encodedFrame = ffmpeg::makeFrame();
    state.encodedFrame->format = encoder->sample_fmt;
    state.encodedFrame->sample_rate = encoder->sample_rate;
    throwIfError(av_channel_layout_copy(&state.encodedFrame->ch_layout,
                                        &encoder->ch_layout),
                 "Configuring the AAC frame layout");
    state.encodedFrame->nb_samples = state.encoderFrameSize;
    throwIfError(av_frame_get_buffer(state.encodedFrame.get(), 0),
                 "Allocating the AAC encode frame");
    state.encodedFrame->time_base = encoder->time_base;

    logDebug("Audio transcoder: stream #" + std::to_string(state.inputIndex) +
             " " + codecName(parameters->codec_id) + " " +
             std::to_string(parameters->sample_rate) + " Hz -> AAC " +
             std::to_string(encoder->sample_rate) + " Hz, " +
             describeChannels(encoder->ch_layout) + ", frame size " +
             std::to_string(state.encoderFrameSize));
}

void AudioPipeline::initializeResampler(StreamState& state,
                                        const AVFrame& frame) {
    int inputRate = frame.sample_rate;
    if (inputRate <= 0) {
        inputRate = state.inputStream->codecpar->sample_rate;
    }
    if (inputRate <= 0) {
        inputRate = state.encoder->sample_rate;
    }

    const AVSampleFormat inputFormat =
        static_cast<AVSampleFormat>(frame.format);
    if (av_get_bytes_per_sample(inputFormat) <= 0) {
        throw Error("The audio decoder returned an invalid sample format.");
    }

    AVChannelLayout inputLayout{};
    if (av_channel_layout_check(&frame.ch_layout) &&
        frame.ch_layout.nb_channels > 0) {
        inputLayout = normalizeChannelLayout(frame.ch_layout);
    } else {
        av_channel_layout_default(&inputLayout, 2);
    }

    if (state.resampler && state.resamplerInputRate == inputRate &&
        state.resamplerInputFormat == inputFormat &&
        av_channel_layout_compare(&state.resamplerInputLayout, &inputLayout) ==
            0) {
        av_channel_layout_uninit(&inputLayout);
        return;
    }

    SwrContext* raw = nullptr;
    const int allocResult = swr_alloc_set_opts2(
        &raw, &state.encoder->ch_layout, state.encoder->sample_fmt,
        state.encoder->sample_rate, &inputLayout, inputFormat, inputRate, 0,
        nullptr);
    if (allocResult < 0 || raw == nullptr) {
        swr_free(&raw);
        av_channel_layout_uninit(&inputLayout);
        throw FfmpegError(allocResult, "Creating the audio resampler");
    }

    state.resampler.reset(raw);
    const int initResult = swr_init(state.resampler.get());
    if (initResult < 0) {
        state.resampler.reset();
        av_channel_layout_uninit(&inputLayout);
        throw FfmpegError(initResult, "Initializing the audio resampler");
    }

    av_channel_layout_uninit(&state.resamplerInputLayout);
    throwIfError(av_channel_layout_copy(&state.resamplerInputLayout,
                                        &inputLayout),
                 "Saving the resampler input layout");
    state.resamplerInputRate = inputRate;
    state.resamplerInputFormat = inputFormat;
    state.resamplerInitialized = true;
    av_channel_layout_uninit(&inputLayout);

    logDebug("Audio resampler: " + std::to_string(inputRate) + " Hz, " +
             describeChannels(state.resamplerInputLayout) + " -> " +
             std::to_string(state.encoder->sample_rate) + " Hz, " +
             describeChannels(state.encoder->ch_layout));
}

void AudioPipeline::processDecodedFrame(StreamState& state, AVFrame& frame) {
    if (frame.nb_samples <= 0) {
        return;
    }

    if (!state.ptsInitialized) {
        int64_t pts = frame.pts;
        if (pts == AV_NOPTS_VALUE) {
            pts = frame.best_effort_timestamp;
        }
        if (pts == AV_NOPTS_VALUE) {
            pts = 0;
        }
        AVRational timeBase =
            (frame.time_base.num > 0 && frame.time_base.den > 0)
                ? frame.time_base
                : state.decoder->pkt_timebase;
        if (timeBase.num <= 0 || timeBase.den <= 0) {
            timeBase = state.sourceTimeBase;
        }
        state.nextPts =
            av_rescale_q(pts, timeBase, state.encoder->time_base);
        state.ptsInitialized = true;
    }

    initializeResampler(state, frame);
    queueResampledFrame(state, frame);
    drainFifo(state);
}

void AudioPipeline::queueResampledFrame(StreamState& state,
                                        const AVFrame& frame) {
    const int inputSamples = frame.nb_samples;
    const int capacity =
        swr_get_out_samples(state.resampler.get(), inputSamples);
    if (capacity <= 0) {
        return;
    }

    auto output = ffmpeg::makeFrame();
    output->format = state.encoder->sample_fmt;
    output->sample_rate = state.encoder->sample_rate;
    throwIfError(av_channel_layout_copy(&output->ch_layout,
                                        &state.encoder->ch_layout),
                 "Configuring the resampled audio frame");
    output->nb_samples = capacity;
    throwIfError(av_frame_get_buffer(output.get(), 0),
                 "Allocating the resampled audio frame");

    const int converted = swr_convert(
        state.resampler.get(), output->extended_data, capacity,
        reinterpret_cast<const uint8_t* const*>(frame.extended_data),
        inputSamples);
    throwIfError(converted, "Resampling an audio frame");
    if (converted <= 0) {
        return;
    }

    output->nb_samples = converted;
    const int written = av_audio_fifo_write(
        state.fifo.get(), reinterpret_cast<void**>(output->extended_data),
        converted);
    if (written < 0) {
        throw FfmpegError(written, "Buffering resampled audio");
    }
    if (written != converted) {
        throw Error("The audio FIFO accepted fewer samples than expected.");
    }
}

void AudioPipeline::drainFifo(StreamState& state) {
    while (!state.encoderEof && state.fifo != nullptr &&
           av_audio_fifo_size(state.fifo.get()) >= state.encoderFrameSize) {
        sendFifoFrame(state, state.encoderFrameSize);
    }
}

void AudioPipeline::sendFifoFrame(StreamState& state, int samplesToRead) {
    if (samplesToRead <= 0 || samplesToRead > state.encoderFrameSize) {
        throw Error("Internal error: invalid AAC frame size request.");
    }

    AVFrame* frame = state.encodedFrame.get();
    throwIfError(av_frame_make_writable(frame), "Preparing the AAC frame");

    frame->nb_samples = state.encoderFrameSize;
    frame->pts = state.nextPts;
    frame->duration = state.encoderFrameSize;
    frame->time_base = state.encoder->time_base;

    const int read = av_audio_fifo_read(
        state.fifo.get(), reinterpret_cast<void**>(frame->extended_data),
        samplesToRead);
    if (read < 0) {
        throw FfmpegError(read, "Reading samples from the audio FIFO");
    }
    if (read != samplesToRead) {
        throw Error("The audio FIFO returned fewer samples than requested.");
    }
    if (read < state.encoderFrameSize) {
        throwIfError(
            av_samples_set_silence(frame->extended_data, read,
                                   state.encoderFrameSize - read,
                                   state.encoder->ch_layout.nb_channels,
                                   state.encoder->sample_fmt),
            "Padding the final AAC frame");
    }

    state.nextPts += state.encoderFrameSize;
    sendFrame(state, *frame);
}

void AudioPipeline::sendFrame(StreamState& state, AVFrame& frame) {
    if (state.encoderEof) {
        return;
    }

    int result = avcodec_send_frame(state.encoder.get(), &frame);
    if (result == AVERROR(EAGAIN)) {
        drainEncoderPackets(state);
        result = avcodec_send_frame(state.encoder.get(), &frame);
    }
    if (result == AVERROR_EOF) {
        state.encoderEof = true;
        return;
    }
    throwIfError(result, "Submitting an audio frame to the AAC encoder");
    drainEncoderPackets(state);
}

void AudioPipeline::sendPacket(StreamState& state, const AVPacket& packet) {
    if (state.decoderEof) {
        return;
    }

    int result = avcodec_send_packet(state.decoder.get(), &packet);
    if (result == AVERROR(EAGAIN)) {
        drainDecodedFrames(state);
        result = avcodec_send_packet(state.decoder.get(), &packet);
    }
    if (result == AVERROR_EOF) {
        state.decoderEof = true;
        return;
    }
    throwIfError(result, "Submitting an audio packet to the decoder");
    drainDecodedFrames(state);
}

void AudioPipeline::drainDecodedFrames(StreamState& state) {
    while (true) {
        const int result =
            avcodec_receive_frame(state.decoder.get(), state.decodedFrame.get());
        if (result == AVERROR(EAGAIN)) {
            return;
        }
        if (result == AVERROR_EOF) {
            state.decoderEof = true;
            return;
        }
        throwIfError(result, "Decoding an audio frame");

        processDecodedFrame(state, *state.decodedFrame);
        av_frame_unref(state.decodedFrame.get());
    }
}

void AudioPipeline::drainEncoderPackets(StreamState& state) {
    if (state.encoderEof) {
        return;
    }

    while (true) {
        av_packet_unref(state.packet.get());
        const int result =
            avcodec_receive_packet(state.encoder.get(), state.packet.get());
        if (result == AVERROR(EAGAIN)) {
            return;
        }
        if (result == AVERROR_EOF) {
            state.encoderEof = true;
            return;
        }
        throwIfError(result, "Receiving an AAC packet");
        muxer_.writePacket(*state.packet, *state.outputStream,
                           state.encoder->time_base);
    }
}

void AudioPipeline::flushDecoder(StreamState& state) {
    if (state.decoder == nullptr || state.decoderEof) {
        return;
    }

    int result = avcodec_send_packet(state.decoder.get(), nullptr);
    if (result == AVERROR(EAGAIN)) {
        drainDecodedFrames(state);
        result = avcodec_send_packet(state.decoder.get(), nullptr);
    }
    if (result != AVERROR_EOF) {
        throwIfError(result, "Flushing the audio decoder");
    }
    state.decoderEof = true;
    drainDecodedFrames(state);
}

void AudioPipeline::flushResampler(StreamState& state) {
    if (!state.resampler || !state.resamplerInitialized) {
        return;
    }

    while (true) {
        const int capacity = swr_get_out_samples(state.resampler.get(), 0);
        if (capacity <= 0) {
            break;
        }

        auto output = ffmpeg::makeFrame();
        output->format = state.encoder->sample_fmt;
        output->sample_rate = state.encoder->sample_rate;
        throwIfError(av_channel_layout_copy(&output->ch_layout,
                                            &state.encoder->ch_layout),
                     "Configuring the resampler flush frame");
        output->nb_samples = capacity;
        throwIfError(av_frame_get_buffer(output.get(), 0),
                     "Allocating the resampler flush frame");

        const int converted =
            swr_convert(state.resampler.get(), output->extended_data, capacity,
                        nullptr, 0);
        throwIfError(converted, "Flushing the audio resampler");
        if (converted <= 0) {
            break;
        }

        output->nb_samples = converted;
        const int written = av_audio_fifo_write(
            state.fifo.get(), reinterpret_cast<void**>(output->extended_data),
            converted);
        if (written < 0) {
            throw FfmpegError(written, "Buffering flushed audio");
        }
        if (written != converted) {
            throw Error(
                "The audio FIFO accepted fewer samples than expected while "
                "flushing.");
        }
        drainFifo(state);
        if (converted < capacity) {
            break;
        }
    }
}

void AudioPipeline::flushEncoder(StreamState& state) {
    if (state.encoder == nullptr || state.encoderEof) {
        return;
    }

    while (true) {
        const int result = avcodec_send_frame(state.encoder.get(), nullptr);
        if (result == AVERROR(EAGAIN)) {
            drainEncoderPackets(state);
            continue;
        }
        if (result == AVERROR_EOF) {
            state.encoderEof = true;
            break;
        }
        throwIfError(result, "Flushing the AAC encoder");
        break;
    }

    if (!state.encoderEof) {
        drainEncoderPackets(state);
    }
}

bool AudioPipeline::processPacket(AVPacket& packet) {
    for (const auto& state : streams_) {
        if (!state || state->inputIndex !=
                          static_cast<unsigned int>(packet.stream_index)) {
            continue;
        }

        switch (state->action) {
        case AudioAction::Copy:
            muxer_.writePacket(packet, *state->outputStream,
                               state->sourceTimeBase);
            return true;
        case AudioAction::Transcode:
            sendPacket(*state, packet);
            return true;
        case AudioAction::Skip:
            return true;
        }
    }
    return false;
}

void AudioPipeline::flush() {
    for (const auto& state : streams_) {
        if (!state || state->action != AudioAction::Transcode) {
            continue;
        }

        flushDecoder(*state);
        flushResampler(*state);

        if (state->fifo != nullptr && !state->encoderEof) {
            const int remaining = av_audio_fifo_size(state->fifo.get());
            if (remaining > 0) {
                sendFifoFrame(*state, remaining);
            }
        }

        flushEncoder(*state);
    }
}

}  // namespace upscaler
