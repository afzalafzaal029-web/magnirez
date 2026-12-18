#pragma once

#include "resolution.hpp"

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace upscaler {

enum class CodecChoice {
    H264,
    Hevc,
};

enum class EncoderChoice {
    Auto,
    Cpu,
    Nvenc,
    Qsv,
    Amf,
};

enum class AudioMode {
    Auto,
    Copy,
    Aac,
};

struct Options {
    std::filesystem::path input;
    std::filesystem::path output;

    std::optional<ResolutionSize> preset;
    std::optional<int> width;
    std::optional<int> height;
    bool keepAspect = false;
    bool stretch = false;

    CodecChoice codec = CodecChoice::H264;
    EncoderChoice encoder = EncoderChoice::Auto;
    int crf = 18;
    std::string speed = "slow";
    bool fast = false;
    int threads = 0;

    bool copyAudio = true;
    AudioMode audioMode = AudioMode::Auto;
    std::uint64_t audioBitrate = 192000;
    bool copySubtitles = true;

    bool overwrite = false;
    bool faststart = true;
    bool verbose = false;
    bool quiet = false;
    bool dryRun = false;
};

struct CliResult {
    Options options;
    bool showHelp = false;
    bool showVersion = false;
};

[[nodiscard]] CliResult parseCommandLine(int argc, char* argv[]);
void printHelp(std::ostream& output, std::string_view programName);
[[nodiscard]] std::string versionText();

}  // namespace upscaler
