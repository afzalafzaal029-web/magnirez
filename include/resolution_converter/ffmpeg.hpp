#pragma once

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace upscaler {

class FfmpegError : public std::runtime_error {
public:
    FfmpegError(int code, std::string_view context);

    [[nodiscard]] int code() const noexcept { return code_; }

private:
    int code_;
};

[[nodiscard]] inline std::string ffmpegErrorString(int code) {
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    if (av_strerror(code, buffer, sizeof(buffer)) < 0) {
        return "Unknown FFmpeg error (" + std::to_string(code) + ")";
    }
    return std::string(buffer);
}

inline FfmpegError::FfmpegError(int code, std::string_view context)
    : std::runtime_error(std::string(context) + ": " + ffmpegErrorString(code)),
      code_(code) {}

inline void throwIfError(int code, std::string_view context) {
    if (code < 0) {
        throw FfmpegError(code, context);
    }
}

[[nodiscard]] inline std::string pathToUtf8(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

[[nodiscard]] inline std::filesystem::path pathFromUtf8(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const auto* begin = reinterpret_cast<const char8_t*>(utf8.data());
    return std::filesystem::path(std::u8string(begin, begin + utf8.size()));
}

[[nodiscard]] inline std::string pixelFormatName(AVPixelFormat format) {
    const char* name = av_get_pix_fmt_name(format);
    return name != nullptr ? std::string(name) : std::string("unknown");
}

[[nodiscard]] inline int pixelFormatDepth(AVPixelFormat format) {
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(format);
    if (descriptor == nullptr || descriptor->nb_components == 0) {
        return 8;
    }
    return descriptor->comp[0].depth;
}

[[nodiscard]] inline bool isFullRangePixelFormat(AVPixelFormat format) {
    switch (format) {
    case AV_PIX_FMT_YUVJ420P:
    case AV_PIX_FMT_YUVJ422P:
    case AV_PIX_FMT_YUVJ444P:
    case AV_PIX_FMT_YUVJ440P:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] inline AVColorRange effectiveColorRange(AVColorRange range,
                                                      AVPixelFormat format) {
    if (range == AVCOL_RANGE_JPEG || range == AVCOL_RANGE_MPEG) {
        return range;
    }
    return isFullRangePixelFormat(format) ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
}

}  // namespace upscaler
