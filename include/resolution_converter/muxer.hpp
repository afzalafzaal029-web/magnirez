#pragma once

#include "ffmpeg_raii.hpp"

#include <filesystem>
#include <string>

namespace upscaler {

class Muxer {
public:
    Muxer(const std::filesystem::path& outputPath, bool overwrite,
          bool faststart);
    ~Muxer();

    Muxer(const Muxer&) = delete;
    Muxer& operator=(const Muxer&) = delete;

    [[nodiscard]] AVFormatContext* context() const noexcept {
        return context_.get();
    }
    [[nodiscard]] const AVOutputFormat* outputFormat() const noexcept {
        return context_ != nullptr ? context_->oformat : nullptr;
    }
    [[nodiscard]] std::string formatName() const;

    // Returns true when the container can hold the codec, false when it
    // certainly cannot. Unknown muxers are treated as capable so that the
    // muxer itself can make the final decision.
    [[nodiscard]] bool supportsCodec(AVCodecID codecId) const;

    void copyMetadata(const AVFormatContext& input);
    void copyChapters(const AVFormatContext& input);

    AVStream* addVideoStream(const AVCodecContext& encoder,
                             const AVStream& source);
    AVStream* addEncodedAudioStream(const AVCodecContext& encoder,
                                    const AVStream& source);
    AVStream* addCopiedStream(const AVStream& source, AVMediaType type);

    void writeHeader();
    void writePacket(AVPacket& packet, AVStream& outputStream,
                     AVRational sourceTimeBase);
    void finish();

private:
    [[nodiscard]] bool usesMovFlags() const noexcept;
    void closeIo() noexcept;
    void removeTemp() noexcept;
    void replaceOutput();

    std::filesystem::path outputPath_;
    std::filesystem::path tempPath_;
    ffmpeg::OutputFormatPtr context_;
    bool overwrite_ = false;
    bool faststart_ = false;
    bool headerWritten_ = false;
    bool finished_ = false;
};

}  // namespace upscaler
