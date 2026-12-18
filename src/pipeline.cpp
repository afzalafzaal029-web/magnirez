#include "resolution_converter/pipeline.hpp"

#include "resolution_converter/audio_pipeline.hpp"
#include "resolution_converter/common.hpp"
#include "resolution_converter/encoder.hpp"
#include "resolution_converter/ffmpeg_raii.hpp"
#include "resolution_converter/input_media.hpp"
#include "resolution_converter/muxer.hpp"
#include "resolution_converter/progress.hpp"
#include "resolution_converter/resolution.hpp"
#include "resolution_converter/video_pipeline.hpp"

#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>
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
    return result != 0;
}

[[nodiscard]] std::string formatFrameRate(AVRational rate) {
    if (rate.num <= 0 || rate.den <= 0) {
        return "unknown";
    }
    std::ostringstream output;
    output << std::fixed << std::setprecision(3)
           << (static_cast<double>(rate.num) / rate.den) << " fps";
    return output.str();
}

[[nodiscard]] std::string formatScale(double scale) {
    std::ostringstream output;
    output << std::fixed << std::setprecision(3) << scale << 'x';
    return output.str();
}

[[nodiscard]] std::string formatResolutionLine(const ResolutionPlan& plan) {
    std::ostringstream output;
    output << plan.source.width << 'x' << plan.source.height << " -> "
           << plan.target.width << 'x' << plan.target.height << " ("
           << formatScale(plan.scale);
    if (plan.preservedAspect) {
        output << ", aspect preserved";
    }
    if (plan.adjustedForEven) {
        output << ", adjusted to even";
    }
    if (plan.portraitPresetBox) {
        output << ", portrait box";
    }
    if (!plan.upscaling) {
        output << ", not upscaling";
    }
    output << ')';
    return output.str();
}

struct SubtitlePlan {
    unsigned int inputIndex = 0;
    AVStream* inputStream = nullptr;
    AVStream* outputStream = nullptr;
};

[[nodiscard]] std::vector<SubtitlePlan> planSubtitles(
    const AVFormatContext& input, const AVOutputFormat& outputFormat,
    const Options& options) {
    std::vector<SubtitlePlan> subtitles;
    if (!options.copySubtitles) {
        return subtitles;
    }

    for (unsigned index = 0; index < input.nb_streams; ++index) {
        AVStream* stream = input.streams[index];
        if (stream == nullptr || stream->codecpar == nullptr) {
            continue;
        }
        if (stream->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) {
            continue;
        }

        const AVCodecID codecId = stream->codecpar->codec_id;
        if (!containerSupportsCodec(outputFormat, codecId)) {
            logWarning("Subtitle stream #" + std::to_string(index) + " (" +
                       codecName(codecId) + ") is not supported by " +
                       outputFormatName(outputFormat) +
                       "; skipping it. Use --no-subs to silence this warning.");
            continue;
        }

        SubtitlePlan plan;
        plan.inputIndex = index;
        plan.inputStream = stream;
        subtitles.push_back(plan);
        logInfo("Subtitles: stream #" + std::to_string(index) + " " +
                codecName(codecId) + " -> stream copy");
    }

    return subtitles;
}

}  // namespace

void runPipeline(const Options& options) {
    resetInterrupted();

    InputMedia input;
    input.open(options.input);
    const VideoStreamInfo& info = input.videoInfo();

    const ResolutionPlan resolution = planResolution(
        info.width, info.height, info.sampleAspectRatio, options.preset,
        options.width, options.height, options.keepAspect, options.stretch);

    logInfo("Input:  " + pathToUtf8(options.input));
    logInfo("        " + input.formatLongName() + ", " + std::to_string(info.width) +
            "x" + std::to_string(info.height) + ", " + info.codecName + ", " +
            formatFrameRate(info.frameRate) + ", " +
            formatDuration(input.durationSeconds()));
    logInfo("Output: " + pathToUtf8(options.output));
    logInfo("Resolution: " + formatResolutionLine(resolution));

    if (resolution.target.width == info.width &&
        resolution.target.height == info.height) {
        logInfo("Note: the output resolution matches the input; the video will "
                "be re-encoded at the same size.");
    }

    const std::string outputPathUtf8 = pathToUtf8(options.output);
    const AVOutputFormat* outputFormat =
        av_guess_format(nullptr, outputPathUtf8.c_str(), nullptr);
    if (outputFormat == nullptr) {
        throw Error("Unable to select an output container for '" +
                    outputPathUtf8 +
                    "'. Use a standard extension such as .mp4 or .mkv.");
    }

    const AVCodecID videoCodecId =
        options.codec == CodecChoice::Hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    if (!containerSupportsCodec(*outputFormat, videoCodecId)) {
        throw Error("The selected container (" + outputFormatName(*outputFormat) +
                    ") does not support " +
                    (options.codec == CodecChoice::Hevc ? "HEVC" : "H.264") +
                    " video. Choose .mp4, .mkv, or .mov.");
    }

    const std::vector<AudioStreamPlan> audioPlan =
        planAudioStreams(*input.context(), *outputFormat, options);
    if (!options.copyAudio) {
        logInfo("Audio:  disabled (--no-audio)");
    } else if (audioPlan.empty()) {
        logInfo("Audio:  no audio streams found");
    } else {
        for (const AudioStreamPlan& plan : audioPlan) {
            const AVStream* stream = input.context()->streams[plan.streamIndex];
            const AVCodecID codecId =
                stream != nullptr && stream->codecpar != nullptr
                    ? stream->codecpar->codec_id
                    : plan.codecId;
            logInfo("Audio:  stream #" + std::to_string(plan.streamIndex) + " " +
                    codecName(codecId) + " -> " + plan.note);
        }
    }

    if (!options.copySubtitles) {
        logInfo("Subtitles: disabled (--no-subs)");
    }
    std::vector<SubtitlePlan> subtitles =
        planSubtitles(*input.context(), *outputFormat, options);

    EncoderRequest encoderRequest;
    encoderRequest.codec = options.codec;
    encoderRequest.preference = options.encoder;
    encoderRequest.width = resolution.target.width;
    encoderRequest.height = resolution.target.height;
    encoderRequest.frameRate = info.frameRate;
    encoderRequest.timeBase = info.timeBase;
    encoderRequest.sourcePixelFormat = info.pixelFormat;
    encoderRequest.colorRange = info.colorRange;
    encoderRequest.colorSpace = info.colorSpace;
    encoderRequest.colorPrimaries = info.colorPrimaries;
    encoderRequest.colorTrc = info.colorTrc;
    encoderRequest.chromaLocation = info.chromaLocation;
    encoderRequest.crf = options.crf;
    encoderRequest.speed = options.speed;
    encoderRequest.threads = options.threads;
    encoderRequest.globalHeader =
        (outputFormat->flags & AVFMT_GLOBALHEADER) != 0;

    OpenedEncoder encoder = EncoderFactory::create(encoderRequest);
    logInfo("Video:  " + encoder.selection.displayName + ", " +
            pixelFormatName(encoder.selection.pixelFormat) + ", CRF " +
            std::to_string(encoder.selection.crf) + ", preset " +
            encoder.selection.speed);

    if (options.dryRun) {
        logInfo("Dry run: encoder and plan validated; no output was written.");
        return;
    }

    ProgressReporter progress(info.frameCount, info.durationSeconds,
                              !options.quiet);
    Muxer muxer(options.output, options.overwrite, options.faststart);

    AVStream* videoStream =
        muxer.addVideoStream(*encoder.context, *input.videoStream());
    VideoPipeline video(input, resolution, muxer, *videoStream,
                        std::move(encoder), progress);
    AudioPipeline audio(input, muxer, options, audioPlan);

    for (SubtitlePlan& plan : subtitles) {
        plan.outputStream =
            muxer.addCopiedStream(*plan.inputStream, AVMEDIA_TYPE_SUBTITLE);
    }

    muxer.copyMetadata(*input.context());
    muxer.copyChapters(*input.context());
    muxer.writeHeader();

    ffmpeg::PacketPtr packet = ffmpeg::makePacket();
    while (input.readPacket(*packet)) {
        if (interrupted()) {
            throw InterruptedError();
        }

        bool handled = false;
        if (packet->stream_index == info.streamIndex) {
            video.processPacket(*packet);
            handled = true;
        }
        if (!handled) {
            handled = audio.processPacket(*packet);
        }
        if (!handled) {
            for (const SubtitlePlan& plan : subtitles) {
                if (plan.inputIndex ==
                    static_cast<unsigned int>(packet->stream_index)) {
                    muxer.writePacket(*packet, *plan.outputStream,
                                      plan.inputStream->time_base);
                    handled = true;
                    break;
                }
            }
        }
        if (!handled) {
            av_packet_unref(packet.get());
        }
    }

    if (interrupted()) {
        throw InterruptedError();
    }

    video.flush();
    audio.flush();

    if (interrupted()) {
        throw InterruptedError();
    }

    muxer.finish();
    progress.finish(video.encodedFrames(), info.durationSeconds);

    std::error_code sizeError;
    const std::uintmax_t outputSize =
        std::filesystem::file_size(options.output, sizeError);
    std::string summary = "Finished: " + outputPathUtf8 + " (" +
                          std::to_string(video.encodedFrames()) + " frames, " +
                          formatDuration(info.durationSeconds);
    if (!sizeError) {
        summary += ", " + formatBytes(static_cast<std::uint64_t>(outputSize));
    }
    summary += ')';
    logInfo(summary);
}

}  // namespace upscaler
