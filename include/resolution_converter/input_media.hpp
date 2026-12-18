#pragma once

#include "ffmpeg_raii.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace upscaler {

struct VideoStreamInfo {
    int streamIndex = -1;
    int width = 0;
    int height = 0;
    AVPixelFormat pixelFormat = AV_PIX_FMT_NONE;
    AVColorRange colorRange = AVCOL_RANGE_UNSPECIFIED;
    AVColorSpace colorSpace = AVCOL_SPC_UNSPECIFIED;
    AVColorPrimaries colorPrimaries = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic colorTrc = AVCOL_TRC_UNSPECIFIED;
    AVChromaLocation chromaLocation = AVCHROMA_LOC_UNSPECIFIED;
    AVRational sampleAspectRatio{1, 1};
    AVRational frameRate{25, 1};
    AVRational timeBase{1, 25};
    bool interlaced = false;
    int64_t frameCount = 0;
    double durationSeconds = 0.0;
    std::string codecName;
};

class InputMedia {
public:
    InputMedia() = default;
    ~InputMedia() = default;

    InputMedia(const InputMedia&) = delete;
    InputMedia& operator=(const InputMedia&) = delete;

    void open(const std::filesystem::path& path);
    void close() noexcept;

    [[nodiscard]] AVFormatContext* context() const noexcept {
        return format_.get();
    }
    [[nodiscard]] AVStream* videoStream() const noexcept { return videoStream_; }
    [[nodiscard]] const VideoStreamInfo& videoInfo() const noexcept {
        return videoInfo_;
    }
    [[nodiscard]] const std::string& formatName() const noexcept {
        return formatName_;
    }
    [[nodiscard]] const std::string& formatLongName() const noexcept {
        return formatLongName_;
    }
    [[nodiscard]] double durationSeconds() const noexcept {
        return durationSeconds_;
    }

    // Reads the next packet. Returns false on clean EOF. Throws on errors and
    // on user interruption.
    bool readPacket(AVPacket& packet);

private:
    ffmpeg::InputFormatPtr format_;
    AVStream* videoStream_ = nullptr;
    VideoStreamInfo videoInfo_;
    std::string formatName_;
    std::string formatLongName_;
    double durationSeconds_ = 0.0;
};

}  // namespace upscaler
