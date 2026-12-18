#pragma once

#include "encoder.hpp"
#include "input_media.hpp"
#include "muxer.hpp"
#include "resolution.hpp"

#include <cstdint>

namespace upscaler {

class ProgressReporter;

class VideoPipeline {
public:
    VideoPipeline(const InputMedia& input, const ResolutionPlan& plan,
                  Muxer& muxer, AVStream& outputStream,
                  OpenedEncoder encoder, ProgressReporter& progress);
    ~VideoPipeline() = default;

    VideoPipeline(const VideoPipeline&) = delete;
    VideoPipeline& operator=(const VideoPipeline&) = delete;

    // Returns true when the packet belonged to the source video stream.
    bool processPacket(const AVPacket& packet);
    void flush();

    [[nodiscard]] const OpenedEncoder& encoderInfo() const noexcept {
        return encoder_;
    }
    [[nodiscard]] std::int64_t encodedFrames() const noexcept {
        return encodedFrames_;
    }

private:
    void openDecoder();
    void initializeScaler();
    void configureScaledFrame();
    void ensureScaledFrame();
    void processDecodedFrame(AVFrame* frame);
    void sendScaledFrame(int64_t pts, int64_t duration, double mediaSeconds);
    void drainDecoderFrames();
    void drainEncoderPackets();

    const InputMedia& input_;
    const ResolutionPlan& plan_;
    Muxer& muxer_;
    AVStream& outputStream_;
    OpenedEncoder encoder_;
    ProgressReporter& progress_;

    ffmpeg::CodecContextPtr decoder_;
    ffmpeg::SwsContextPtr scaler_;
    ffmpeg::FramePtr decodedFrame_;
    ffmpeg::FramePtr scaledFrame_;
    ffmpeg::PacketPtr encodedPacket_;

    AVRational inputTimeBase_{0, 1};
    int64_t generatedPts_ = 0;
    int64_t lastEncoderPts_ = AV_NOPTS_VALUE;
    int64_t encodedFrames_ = 0;
    bool decoderEof_ = false;
    bool encoderEof_ = false;
};

}  // namespace upscaler
