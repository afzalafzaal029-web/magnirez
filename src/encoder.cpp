#include "resolution_converter/encoder.hpp"

#include "resolution_converter/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace upscaler {
namespace {

struct Candidate {
    std::string encoderName;
    std::string backend;
    bool hardware = false;
};

class ScopedAvLogLevel {
public:
    explicit ScopedAvLogLevel(int level) : previous_(av_log_get_level()) {
        av_log_set_level(level);
    }

    ~ScopedAvLogLevel() {
        av_log_set_level(previous_);
    }

    ScopedAvLogLevel(const ScopedAvLogLevel&) = delete;
    ScopedAvLogLevel& operator=(const ScopedAvLogLevel&) = delete;

private:
    int previous_;
};

[[nodiscard]] AVCodecID codecIdFor(CodecChoice codec) {
    return codec == CodecChoice::Hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
}

[[nodiscard]] std::string cpuEncoderName(CodecChoice codec) {
    return codec == CodecChoice::Hevc ? "libx265" : "libx264";
}

[[nodiscard]] std::vector<Candidate> candidateList(
    CodecChoice codec, EncoderChoice preference) {
    const bool hevc = codec == CodecChoice::Hevc;
    std::vector<Candidate> candidates;

    auto addNvenc = [&] {
        candidates.push_back(
            {hevc ? "hevc_nvenc" : "h264_nvenc", "NVIDIA NVENC", true});
    };
    auto addQsv = [&] {
        candidates.push_back(
            {hevc ? "hevc_qsv" : "h264_qsv", "Intel Quick Sync", true});
    };
    auto addAmf = [&] {
        candidates.push_back(
            {hevc ? "hevc_amf" : "h264_amf", "AMD AMF", true});
    };

    switch (preference) {
    case EncoderChoice::Auto:
        addNvenc();
        addQsv();
        addAmf();
        break;
    case EncoderChoice::Nvenc:
        addNvenc();
        break;
    case EncoderChoice::Qsv:
        addQsv();
        break;
    case EncoderChoice::Amf:
        addAmf();
        break;
    case EncoderChoice::Cpu:
        break;
    }

    candidates.push_back({cpuEncoderName(codec), "CPU", false});
    return candidates;
}

[[nodiscard]] std::vector<AVPixelFormat> preferredPixelFormats(
    const AVCodec* codec, AVPixelFormat sourceFormat, bool hardware,
    const std::string& encoderName) {
    const int depth = pixelFormatDepth(sourceFormat);
    const bool tenBit = depth > 8;

    std::vector<AVPixelFormat> preferred;
    if (tenBit) {
        if (!hardware) {
            preferred = {AV_PIX_FMT_YUV420P10LE, AV_PIX_FMT_YUV420P};
        } else if (encoderName.find("nvenc") != std::string::npos) {
            preferred = {AV_PIX_FMT_P010LE, AV_PIX_FMT_YUV420P10LE,
                         AV_PIX_FMT_YUV420P};
        } else {
            preferred = {AV_PIX_FMT_P010LE, AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P};
        }
    } else {
        if (!hardware) {
            preferred = {AV_PIX_FMT_YUV420P};
        } else if (encoderName.find("nvenc") != std::string::npos) {
            preferred = {AV_PIX_FMT_YUV420P, AV_PIX_FMT_NV12};
        } else {
            preferred = {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P};
        }
    }

    const void* configs = nullptr;
    int configCount = 0;
    const int ret = avcodec_get_supported_config(
        nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configs, &configCount);
    if (ret < 0 || configs == nullptr) {
        return preferred;
    }

    std::vector<AVPixelFormat> supported;
    const auto* formats = static_cast<const AVPixelFormat*>(configs);
    for (int i = 0; i < configCount && formats[i] != AV_PIX_FMT_NONE; ++i) {
        supported.push_back(formats[i]);
    }
    if (supported.empty()) {
        return {};
    }

    std::vector<AVPixelFormat> filtered;
    for (const AVPixelFormat format : preferred) {
        if (std::find(supported.begin(), supported.end(), format) != supported.end()) {
            filtered.push_back(format);
        }
    }
    return filtered;
}

[[nodiscard]] std::string nvencPreset(std::string_view speed) {
    if (speed == "ultrafast") return "p1";
    if (speed == "superfast") return "p2";
    if (speed == "veryfast") return "p3";
    if (speed == "faster" || speed == "fast") return "p4";
    if (speed == "medium") return "p5";
    if (speed == "slow") return "p6";
    return "p7";
}

[[nodiscard]] std::string qsvPreset(std::string_view speed) {
    if (speed == "ultrafast" || speed == "superfast") return "veryfast";
    if (speed == "placebo") return "veryslow";
    return std::string(speed);
}

[[nodiscard]] std::string amfQuality(std::string_view speed) {
    if (speed == "ultrafast" || speed == "superfast" || speed == "veryfast") {
        return "speed";
    }
    if (speed == "faster" || speed == "fast" || speed == "medium") {
        return "balanced";
    }
    return "quality";
}

void setOption(AVCodecContext* context, const char* key, const char* value,
               std::string_view encoderName) {
    const int ret = av_opt_set(context->priv_data, key, value, 0);
    if (ret < 0) {
        throw FfmpegError(ret, "Setting " + std::string(encoderName) +
                                   " option '" + key + "'");
    }
}

void setOptionInt(AVCodecContext* context, const char* key, int value,
                  std::string_view encoderName) {
    const int ret = av_opt_set_int(context->priv_data, key, value, 0);
    if (ret < 0) {
        throw FfmpegError(ret, "Setting " + std::string(encoderName) +
                                   " option '" + key + "'");
    }
}

// Some encoder options are optional depending on the codec (for example
// hevc_amf has no qp_b option). Only a missing option is tolerated; invalid
// values still fail loudly.
void setOptionOptional(AVCodecContext* context, const char* key,
                       const char* value, std::string_view encoderName) {
    const int ret = av_opt_set(context->priv_data, key, value, 0);
    if (ret < 0 && ret != AVERROR_OPTION_NOT_FOUND) {
        throw FfmpegError(ret, "Setting " + std::string(encoderName) +
                                   " option '" + key + "'");
    }
}

void setOptionIntOptional(AVCodecContext* context, const char* key, int value,
                          std::string_view encoderName) {
    const int ret = av_opt_set_int(context->priv_data, key, value, 0);
    if (ret < 0 && ret != AVERROR_OPTION_NOT_FOUND) {
        throw FfmpegError(ret, "Setting " + std::string(encoderName) +
                                   " option '" + key + "'");
    }
}

[[nodiscard]] ffmpeg::CodecContextPtr makeEncoderContext(
    const AVCodec* codec, const Candidate& candidate,
    const EncoderRequest& request, AVPixelFormat pixelFormat) {
    auto context = ffmpeg::makeCodecContext(codec);

    const AVRational frameRate =
        (request.frameRate.num > 0 && request.frameRate.den > 0)
            ? request.frameRate
            : AVRational{25, 1};

    context->time_base =
        (request.timeBase.num > 0 && request.timeBase.den > 0)
            ? request.timeBase
            : av_inv_q(frameRate);
    context->framerate = frameRate;
    context->width = request.width;
    context->height = request.height;
    context->pix_fmt = pixelFormat;
    context->gop_size = std::max(
        1, static_cast<int>(std::lround(av_q2d(frameRate) * 2.0)));
    context->bit_rate = 0;
    context->thread_count = candidate.hardware ? 0 : request.threads;
    context->sample_aspect_ratio = AVRational{1, 1};
    context->color_range =
        effectiveColorRange(request.colorRange, request.sourcePixelFormat);
    context->colorspace = request.colorSpace;
    context->color_primaries = request.colorPrimaries;
    context->color_trc = request.colorTrc;
    context->chroma_sample_location =
        request.chromaLocation != AVCHROMA_LOC_UNSPECIFIED
            ? request.chromaLocation
            : AVCHROMA_LOC_LEFT;
    context->flags |= request.globalHeader ? AV_CODEC_FLAG_GLOBAL_HEADER : 0;

    const std::string& name = candidate.encoderName;
    if (name == "libx264" || name == "libx265") {
        context->max_b_frames = 3;
        setOption(context.get(), "preset", request.speed.c_str(), name);
        setOptionInt(context.get(), "crf", request.crf, name);
        if (name == "libx265") {
            setOptionOptional(context.get(), "x265-params", "log-level=error",
                              name);
        }
    } else if (name.find("nvenc") != std::string::npos) {
        context->max_b_frames = 3;
        setOption(context.get(), "preset", nvencPreset(request.speed).c_str(),
                  name);
        setOptionInt(context.get(), "cq", request.crf, name);
        setOption(context.get(), "rc", "vbr", name);
        setOptionOptional(context.get(), "tune", "hq", name);
        setOptionIntOptional(context.get(), "spatial_aq", 1, name);
        setOptionIntOptional(context.get(), "temporal_aq", 1, name);
        setOptionOptional(context.get(), "multipass", "qres", name);
    } else if (name.find("qsv") != std::string::npos) {
        context->max_b_frames = 0;
        setOption(context.get(), "preset", qsvPreset(request.speed).c_str(),
                  name);
        // libavcodec's QSV wrapper reads the generic AVCodecContext field for
        // ICQ quality; global_quality is not an AVOption on the private data.
        context->global_quality = request.crf;
    } else if (name.find("amf") != std::string::npos) {
        context->max_b_frames = 0;
        setOption(context.get(), "quality", amfQuality(request.speed).c_str(),
                  name);
        setOption(context.get(), "rc", "cqp", name);
        setOptionInt(context.get(), "qp_i", request.crf, name);
        setOptionInt(context.get(), "qp_p", request.crf, name);
        setOptionIntOptional(context.get(), "qp_b", request.crf, name);
    } else {
        throw Error("Unsupported internal encoder candidate: " + name);
    }

    const int ret = avcodec_open2(context.get(), codec, nullptr);
    if (ret < 0) {
        throw FfmpegError(ret, "Opening encoder " + name);
    }
    if (context->pix_fmt == AV_PIX_FMT_NONE) {
        throw Error("Encoder " + name + " selected an invalid pixel format.");
    }
    return context;
}

[[nodiscard]] bool probeEncoder(const AVCodec* codec, const Candidate& candidate,
                                const EncoderRequest& request,
                                AVPixelFormat pixelFormat, std::string& error) {
    ScopedAvLogLevel quietLogLevel(isLogVerbose() ? AV_LOG_INFO : AV_LOG_QUIET);

    try {
        EncoderRequest probeRequest = request;
        probeRequest.globalHeader = false;
        auto context =
            makeEncoderContext(codec, candidate, probeRequest, pixelFormat);

        auto frame = ffmpeg::makeFrame();
        frame->format = context->pix_fmt;
        frame->width = context->width;
        frame->height = context->height;
        frame->color_range = context->color_range;
        frame->colorspace = context->colorspace;
        frame->color_primaries = context->color_primaries;
        frame->color_trc = context->color_trc;
        frame->chroma_location = context->chroma_sample_location;
        frame->sample_aspect_ratio = AVRational{1, 1};
        frame->pts = 0;
        frame->duration = 1;

        throwIfError(av_frame_get_buffer(frame.get(), 32),
                     "Allocating probe frame");
        const ptrdiff_t linesizes[4] = {
            frame->linesize[0], frame->linesize[1], frame->linesize[2],
            frame->linesize[3]};
        throwIfError(av_image_fill_black(
                         frame->data, linesizes,
                         static_cast<AVPixelFormat>(frame->format),
                         frame->color_range, frame->width, frame->height),
                     "Filling probe frame");

        auto packet = ffmpeg::makePacket();
        int sendResult = avcodec_send_frame(context.get(), frame.get());
        if (sendResult == AVERROR(EAGAIN)) {
            int receiveResult = avcodec_receive_packet(context.get(), packet.get());
            if (receiveResult != 0 && receiveResult != AVERROR(EAGAIN) &&
                receiveResult != AVERROR_EOF) {
                throw FfmpegError(receiveResult,
                                  "Draining probe encoder before retry");
            }
            av_packet_unref(packet.get());
            sendResult = avcodec_send_frame(context.get(), frame.get());
        }
        throwIfError(sendResult, "Submitting probe frame");

        throwIfError(avcodec_send_frame(context.get(), nullptr),
                     "Flushing probe encoder");

        bool producedPacket = false;
        while (true) {
            const int receiveResult =
                avcodec_receive_packet(context.get(), packet.get());
            if (receiveResult == AVERROR(EAGAIN)) {
                break;
            }
            if (receiveResult == AVERROR_EOF) {
                break;
            }
            if (receiveResult < 0) {
                throw FfmpegError(receiveResult, "Receiving probe packet");
            }
            producedPacket = true;
            av_packet_unref(packet.get());
        }

        if (!producedPacket) {
            error = "encoder produced no packet during probe";
            return false;
        }
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

[[nodiscard]] std::string joinFailures(
    const std::vector<std::pair<std::string, std::string>>& failures) {
    std::ostringstream output;
    bool first = true;
    for (const auto& [name, reason] : failures) {
        if (!first) {
            output << "; ";
        }
        first = false;
        output << name << ": " << reason;
    }
    return output.str();
}

}  // namespace

OpenedEncoder EncoderFactory::create(const EncoderRequest& request) {
    if (request.width <= 0 || request.height <= 0 ||
        (request.width % 2) != 0 || (request.height % 2) != 0) {
        throw Error("Encoder dimensions must be positive and even.");
    }
    if (request.frameRate.num <= 0 || request.frameRate.den <= 0) {
        throw Error("Encoder frame rate must be valid and positive.");
    }
    if (pixelFormatDepth(request.sourcePixelFormat) > 10 && isLogVerbose()) {
        logDebug("Source is more than 10 bits per component; output will be 10-bit.");
    }

    const AVCodecID codecId = codecIdFor(request.codec);
    const std::vector<Candidate> candidates =
        candidateList(request.codec, request.preference);
    std::vector<std::pair<std::string, std::string>> failures;
    bool hardwareAttempted = false;
    bool hardwareFailed = false;

    for (const Candidate& candidate : candidates) {
        if (candidate.hardware) {
            hardwareAttempted = true;
        }

        const AVCodec* codec = avcodec_find_encoder_by_name(candidate.encoderName.c_str());
        if (codec == nullptr) {
            logDebug("Encoder " + candidate.encoderName + " is not available in this FFmpeg build.");
            failures.emplace_back(candidate.encoderName, "not available in this FFmpeg build");
            if (candidate.hardware) {
                hardwareFailed = true;
            }
            continue;
        }
        if (codec->id != codecId) {
            failures.emplace_back(candidate.encoderName, "unexpected codec id");
            if (candidate.hardware) {
                hardwareFailed = true;
            }
            continue;
        }

        const std::vector<AVPixelFormat> pixelFormats = preferredPixelFormats(
            codec, request.sourcePixelFormat, candidate.hardware,
            candidate.encoderName);
        if (pixelFormats.empty()) {
            logDebug("Encoder " + candidate.encoderName +
                     " has no supported output pixel format for this source.");
            failures.emplace_back(candidate.encoderName,
                                  "no supported output pixel format");
            if (candidate.hardware) {
                hardwareFailed = true;
            }
            continue;
        }

        for (const AVPixelFormat pixelFormat : pixelFormats) {
            logDebug("Probing " + candidate.encoderName + " with " +
                     pixelFormatName(pixelFormat) + "...");
            std::string probeError;
            if (!probeEncoder(codec, candidate, request, pixelFormat, probeError)) {
                logDebug("  probe failed: " + probeError);
                failures.emplace_back(candidate.encoderName + "/" +
                                          pixelFormatName(pixelFormat),
                                      probeError);
                if (candidate.hardware) {
                    hardwareFailed = true;
                }
                continue;
            }

            try {
                auto context = makeEncoderContext(codec, candidate, request, pixelFormat);
                EncoderSelection selection;
                selection.codec = codec;
                selection.name = candidate.encoderName;
                selection.backend = candidate.backend;
                selection.pixelFormat = context->pix_fmt;
                selection.hardware = candidate.hardware;
                selection.crf = request.crf;
                selection.speed = request.speed;

                std::ostringstream display;
                if (candidate.hardware) {
                    display << candidate.backend << " (" << candidate.encoderName
                            << ")";
                } else {
                    display << candidate.encoderName << " (CPU)";
                }
                selection.displayName = display.str();

                if (candidate.hardware) {
                    logInfo("Using hardware encoder " + selection.displayName +
                            ", " + pixelFormatName(selection.pixelFormat) +
                            ", quality " + std::to_string(request.crf) + ".");
                } else {
                    if (hardwareAttempted && hardwareFailed) {
                        logInfo("No usable hardware encoder found; using CPU encoder " +
                                selection.displayName + " (CRF " +
                                std::to_string(request.crf) + ", preset " +
                                request.speed + ").");
                    } else {
                        logInfo("Using CPU encoder " + selection.displayName + " (CRF " +
                                std::to_string(request.crf) + ", preset " +
                                request.speed + ").");
                    }
                }

                return OpenedEncoder{std::move(context), std::move(selection)};
            } catch (const std::exception& exception) {
                logDebug("Encoder " + candidate.encoderName +
                         " opened during probe but failed final initialization: " +
                         exception.what());
                failures.emplace_back(candidate.encoderName + "/" +
                                          pixelFormatName(pixelFormat),
                                      exception.what());
                if (candidate.hardware) {
                    hardwareFailed = true;
                }
            }
        }
    }

    if (request.preference != EncoderChoice::Cpu && hardwareAttempted && hardwareFailed) {
        logWarning("Hardware encoding was unavailable; CPU fallback exhausted too.");
    }

    std::string message = "No usable " +
                          std::string(request.codec == CodecChoice::Hevc ? "HEVC" : "H.264") +
                          " encoder could be initialized.";
    if (!failures.empty()) {
        message += " Attempts: " + joinFailures(failures);
    }
    throw Error(message);
}

}  // namespace upscaler
