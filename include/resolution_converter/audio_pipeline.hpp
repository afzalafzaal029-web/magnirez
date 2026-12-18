#pragma once

#include "cli.hpp"
#include "ffmpeg_raii.hpp"
#include "input_media.hpp"
#include "muxer.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace upscaler {

enum class AudioAction {
    Copy,
    Transcode,
    Skip,
};

struct AudioStreamPlan {
    unsigned int streamIndex = 0;
    AVCodecID codecId = AV_CODEC_ID_NONE;
    int sampleRate = 0;
    int channels = 0;
    AudioAction action = AudioAction::Skip;
    int outputSampleRate = 0;
    int outputChannels = 0;
    std::string note;
};

// Decides how every input audio stream will be handled. The returned list is
// empty when audio is disabled. Throws when the requested mode cannot be
// satisfied by the selected container.
[[nodiscard]] std::vector<AudioStreamPlan> planAudioStreams(
    const AVFormatContext& input, const AVOutputFormat& outputFormat,
    const Options& options);

// Stream-copies compatible audio and transcodes the rest to AAC through
// libswresample. All timestamps are kept on the source timeline.
class AudioPipeline {
public:
    AudioPipeline(const InputMedia& input, Muxer& muxer, const Options& options,
                  const std::vector<AudioStreamPlan>& plan);
    ~AudioPipeline();

    AudioPipeline(const AudioPipeline&) = delete;
    AudioPipeline& operator=(const AudioPipeline&) = delete;

    // Returns true when the packet belongs to an input audio stream (including
    // streams that were deliberately skipped).
    bool processPacket(AVPacket& packet);
    void flush();

private:
    struct StreamState;

    void openTranscoder(StreamState& state, const Options& options);
    void initializeResampler(StreamState& state, const AVFrame& frame);
    void processDecodedFrame(StreamState& state, AVFrame& frame);
    void queueResampledFrame(StreamState& state, const AVFrame& frame);
    void drainFifo(StreamState& state);
    void sendFifoFrame(StreamState& state, int samplesToRead);
    void sendFrame(StreamState& state, AVFrame& frame);
    void sendPacket(StreamState& state, const AVPacket& packet);
    void drainDecodedFrames(StreamState& state);
    void drainEncoderPackets(StreamState& state);
    void flushDecoder(StreamState& state);
    void flushResampler(StreamState& state);
    void flushEncoder(StreamState& state);

    const InputMedia& input_;
    Muxer& muxer_;
    std::vector<std::unique_ptr<StreamState>> streams_;
};

}  // namespace upscaler
