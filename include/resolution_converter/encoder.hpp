#pragma once

#include "cli.hpp"
#include "ffmpeg_raii.hpp"

#include <string>

namespace upscaler {

struct EncoderRequest {
    CodecChoice codec = CodecChoice::H264;
    EncoderChoice preference = EncoderChoice::Auto;
    int width = 0;
    int height = 0;
    AVRational frameRate{0, 1};
    AVRational timeBase{0, 1};
    AVPixelFormat sourcePixelFormat = AV_PIX_FMT_NONE;
    AVColorRange colorRange = AVCOL_RANGE_UNSPECIFIED;
    AVColorSpace colorSpace = AVCOL_SPC_UNSPECIFIED;
    AVColorPrimaries colorPrimaries = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic colorTrc = AVCOL_TRC_UNSPECIFIED;
    AVChromaLocation chromaLocation = AVCHROMA_LOC_UNSPECIFIED;
    int crf = 18;
    std::string speed = "slow";
    int threads = 0;
    bool globalHeader = false;
};

struct EncoderSelection {
    const AVCodec* codec = nullptr;
    std::string name;
    std::string displayName;
    std::string backend;
    AVPixelFormat pixelFormat = AV_PIX_FMT_NONE;
    bool hardware = false;
    int crf = 18;
    std::string speed;
};

struct OpenedEncoder {
    ffmpeg::CodecContextPtr context;
    EncoderSelection selection;
};

class EncoderFactory {
public:
    [[nodiscard]] static OpenedEncoder create(const EncoderRequest& request);
};

}  // namespace upscaler
