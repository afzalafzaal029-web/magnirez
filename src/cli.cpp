#include "resolution_converter/cli.hpp"

#include "resolution_converter/common.hpp"
#include "resolution_converter/ffmpeg.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <ostream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifndef VIDEO_UPSCALER_VERSION
#define VIDEO_UPSCALER_VERSION "1.0.0"
#endif

namespace upscaler {
namespace {

[[nodiscard]] int parseInt(std::string_view text, std::string_view option) {
    if (text.empty()) {
        throw CliError("Missing numeric value for " + std::string(option) + ".");
    }
    int value = 0;
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        throw CliError("Invalid value for " + std::string(option) + ": '" +
                       std::string(text) + "'.");
    }
    return value;
}

[[nodiscard]] std::uint64_t parseBitrate(std::string_view text) {
    if (text.empty()) {
        throw CliError("Missing value for --audio-bitrate.");
    }

    std::uint64_t multiplier = 1;
    std::string_view number = text;
    const char suffix = static_cast<char>(
        std::tolower(static_cast<unsigned char>(text.back())));
    if (suffix == 'k') {
        multiplier = 1000;
        number.remove_suffix(1);
    } else if (suffix == 'm') {
        multiplier = 1000000;
        number.remove_suffix(1);
    }

    if (number.empty()) {
        throw CliError("Invalid value for --audio-bitrate: '" + std::string(text) + "'.");
    }

    std::uint64_t value = 0;
    const auto result = std::from_chars(number.data(), number.data() + number.size(), value);
    if (result.ec != std::errc{} || result.ptr != number.data() + number.size()) {
        throw CliError("Invalid value for --audio-bitrate: '" + std::string(text) + "'.");
    }
    if (value > 100000000ULL / multiplier) {
        throw CliError("--audio-bitrate value is too large.");
    }
    return value * multiplier;
}

[[nodiscard]] CodecChoice parseCodec(std::string_view value) {
    const std::string key = toLower(value);
    if (key == "h264" || key == "avc" || key == "x264") {
        return CodecChoice::H264;
    }
    if (key == "hevc" || key == "h265" || key == "x265") {
        return CodecChoice::Hevc;
    }
    throw CliError("Invalid --codec value '" + std::string(value) +
                   "'. Use h264 or hevc.");
}

[[nodiscard]] EncoderChoice parseEncoder(std::string_view value) {
    const std::string key = toLower(value);
    if (key == "auto" || key == "gpu") {
        return EncoderChoice::Auto;
    }
    if (key == "cpu" || key == "software" || key == "x264" || key == "x265") {
        return EncoderChoice::Cpu;
    }
    if (key == "nvenc" || key == "nvidia") {
        return EncoderChoice::Nvenc;
    }
    if (key == "qsv" || key == "intel" || key == "quicksync") {
        return EncoderChoice::Qsv;
    }
    if (key == "amf" || key == "amd") {
        return EncoderChoice::Amf;
    }
    throw CliError("Invalid --encoder value '" + std::string(value) +
                   "'. Use auto, cpu, nvenc, qsv, or amf.");
}

[[nodiscard]] AudioMode parseAudioMode(std::string_view value) {
    const std::string key = toLower(value);
    if (key == "auto") {
        return AudioMode::Auto;
    }
    if (key == "copy" || key == "remux") {
        return AudioMode::Copy;
    }
    if (key == "aac" || key == "transcode" || key == "encode") {
        return AudioMode::Aac;
    }
    throw CliError("Invalid --audio-mode value '" + std::string(value) +
                   "'. Use auto, copy, or aac.");
}

[[nodiscard]] ResolutionSize parsePreset(std::string_view value) {
    const auto preset = presetResolution(value);
    if (!preset.has_value()) {
        throw CliError("Unknown preset '" + std::string(value) +
                       "'. Use 720p, 1080p, 2k, 4k, or 8k.");
    }
    return *preset;
}

void requireNoInlineValue(bool hasInlineValue, std::string_view option) {
    if (hasInlineValue) {
        throw CliError("Option " + std::string(option) + " does not take a value.");
    }
}

[[nodiscard]] std::string canonicalKey(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::path absolute = std::filesystem::weakly_canonical(path, error);
    if (error) {
        absolute = std::filesystem::absolute(path, error);
        if (error) {
            absolute = path;
        }
    }
    std::string key = pathToUtf8(absolute.lexically_normal());
#ifdef _WIN32
    key = toLower(key);
#endif
    return key;
}

void validateOptions(Options& options) {
    if (options.input.empty()) {
        throw CliError("No input file specified. Use -i/--input.");
    }
    if (options.output.empty()) {
        throw CliError("No output file specified. Use -o/--output.");
    }
    if (!std::filesystem::exists(options.input)) {
        throw CliError("Input file does not exist: '" +
                       pathToUtf8(options.input) + "'.");
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(options.input, error)) {
        throw CliError("Input path is not a regular file: '" +
                       pathToUtf8(options.input) + "'.");
    }
    if (options.output.extension().empty()) {
        throw CliError("Output path must have a file extension so the container can "
                       "be selected (for example .mp4 or .mkv).");
    }
    if (canonicalKey(options.input) == canonicalKey(options.output)) {
        throw CliError("Input and output refer to the same file.");
    }

    if (!options.preset.has_value() && !options.width.has_value() &&
        !options.height.has_value()) {
        throw CliError("No target resolution specified. Use --preset, --width, "
                       "or --height.");
    }
    if (options.preset.has_value() &&
        (options.width.has_value() || options.height.has_value())) {
        throw CliError("Use --preset or --width/--height, not both.");
    }
    if (options.keepAspect && options.stretch) {
        throw CliError("--keep-aspect and --stretch are mutually exclusive.");
    }
    if (options.stretch && !options.preset.has_value() &&
        !(options.width.has_value() && options.height.has_value())) {
        throw CliError("--stretch requires both --width and --height (or --preset).");
    }
    for (const auto value : {options.width, options.height}) {
        if (value.has_value() && (*value < kMinDimension || *value > kMaxDimension)) {
            throw CliError("Custom dimensions must be between " +
                           std::to_string(kMinDimension) + " and " +
                           std::to_string(kMaxDimension) + " pixels.");
        }
    }

    static const std::set<std::string> kSpeeds = {
        "ultrafast", "superfast", "veryfast", "faster", "fast",
        "medium",    "slow",      "slower",   "veryslow", "placebo",
    };
    if (kSpeeds.find(options.speed) == kSpeeds.end()) {
        throw CliError("Invalid --speed value '" + options.speed +
                       "'. Use ultrafast, superfast, veryfast, faster, fast, "
                       "medium, slow, slower, veryslow, or placebo.");
    }
    if (options.crf < 0 || options.crf > 51) {
        throw CliError("--crf must be between 0 and 51.");
    }
    if (options.threads < 0 || options.threads > 256) {
        throw CliError("--threads must be between 0 and 256 (0 = auto).");
    }
    if (options.audioBitrate < 8000 || options.audioBitrate > 1024000) {
        throw CliError("--audio-bitrate must be between 8000 and 1024000 bits/s.");
    }
    if (options.verbose && options.quiet) {
        throw CliError("--verbose and --quiet are mutually exclusive.");
    }

    if (!options.dryRun && std::filesystem::exists(options.output, error)) {
        if (std::filesystem::is_directory(options.output, error)) {
            throw CliError("Output path is a directory: '" +
                           pathToUtf8(options.output) + "'.");
        }
        if (!options.overwrite) {
            throw CliError("Output file already exists: '" +
                           pathToUtf8(options.output) +
                           "'. Use -y/--overwrite to replace it.");
        }
    }
}

}  // namespace

CliResult parseCommandLine(int argc, char* argv[]) {
    CliResult result;
    Options& options = result.options;
    std::vector<std::string> positionals;
    bool speedSpecified = false;
    bool crfSpecified = false;

    auto requireValue = [&](int& index, std::string_view option, bool hasInline,
                            const std::string& inlineValue) -> std::string {
        if (hasInline) {
            if (inlineValue.empty()) {
                throw CliError("Missing value for " + std::string(option) + ".");
            }
            return inlineValue;
        }
        if (index + 1 >= argc) {
            throw CliError("Missing value for " + std::string(option) + ".");
        }
        return argv[++index];
    };

    for (int i = 1; i < argc; ++i) {
        std::string argument = argv[i];
        if (argument == "--") {
            for (++i; i < argc; ++i) {
                positionals.emplace_back(argv[i]);
            }
            break;
        }
        if (argument.empty() || argument[0] != '-' || argument == "-") {
            positionals.push_back(std::move(argument));
            continue;
        }

        std::string name = argument;
        std::string inlineValue;
        bool hasInline = false;
        if (const auto equals = argument.find('='); equals != std::string::npos) {
            name = argument.substr(0, equals);
            inlineValue = argument.substr(equals + 1);
            hasInline = true;
        }

        if (name == "-i" || name == "--input") {
            if (!options.input.empty()) {
                throw CliError("Input was specified more than once.");
            }
            options.input =
                pathFromUtf8(requireValue(i, name, hasInline, inlineValue));
        } else if (name == "-o" || name == "--output") {
            if (!options.output.empty()) {
                throw CliError("Output was specified more than once.");
            }
            options.output =
                pathFromUtf8(requireValue(i, name, hasInline, inlineValue));
        } else if (name == "-p" || name == "--preset") {
            options.preset = parsePreset(requireValue(i, name, hasInline, inlineValue));
        } else if (name == "--width") {
            options.width = parseInt(requireValue(i, name, hasInline, inlineValue), name);
        } else if (name == "--height") {
            options.height = parseInt(requireValue(i, name, hasInline, inlineValue), name);
        } else if (name == "--keep-aspect") {
            requireNoInlineValue(hasInline, name);
            options.keepAspect = true;
        } else if (name == "--stretch") {
            requireNoInlineValue(hasInline, name);
            options.stretch = true;
        } else if (name == "-c" || name == "--codec") {
            options.codec = parseCodec(requireValue(i, name, hasInline, inlineValue));
        } else if (name == "-e" || name == "--encoder") {
            options.encoder = parseEncoder(requireValue(i, name, hasInline, inlineValue));
        } else if (name == "--crf") {
            options.crf = parseInt(requireValue(i, name, hasInline, inlineValue), name);
            crfSpecified = true;
        } else if (name == "--speed") {
            options.speed = toLower(requireValue(i, name, hasInline, inlineValue));
            speedSpecified = true;
        } else if (name == "--fast") {
            requireNoInlineValue(hasInline, name);
            options.fast = true;
        } else if (name == "--threads") {
            options.threads = parseInt(requireValue(i, name, hasInline, inlineValue), name);
        } else if (name == "--audio-mode") {
            options.audioMode = parseAudioMode(requireValue(i, name, hasInline, inlineValue));
        } else if (name == "--audio-bitrate") {
            options.audioBitrate =
                parseBitrate(requireValue(i, name, hasInline, inlineValue));
        } else if (name == "--no-audio") {
            requireNoInlineValue(hasInline, name);
            options.copyAudio = false;
        } else if (name == "--no-subs") {
            requireNoInlineValue(hasInline, name);
            options.copySubtitles = false;
        } else if (name == "-y" || name == "--overwrite") {
            requireNoInlineValue(hasInline, name);
            options.overwrite = true;
        } else if (name == "--no-faststart") {
            requireNoInlineValue(hasInline, name);
            options.faststart = false;
        } else if (name == "--dry-run") {
            requireNoInlineValue(hasInline, name);
            options.dryRun = true;
        } else if (name == "-v" || name == "--verbose") {
            requireNoInlineValue(hasInline, name);
            options.verbose = true;
        } else if (name == "-q" || name == "--quiet") {
            requireNoInlineValue(hasInline, name);
            options.quiet = true;
        } else if (name == "-h" || name == "--help") {
            requireNoInlineValue(hasInline, name);
            result.showHelp = true;
        } else if (name == "-V" || name == "--version") {
            requireNoInlineValue(hasInline, name);
            result.showVersion = true;
        } else {
            throw CliError("Unknown option: '" + name + "'. Use --help for usage.");
        }
    }

    if (result.showHelp || result.showVersion) {
        return result;
    }

    // --fast only supplies defaults; any explicit --speed/--crf/--encoder
    // option still wins. The encoder itself stays on auto (hardware first).
    if (options.fast) {
        if (!speedSpecified) {
            options.speed = "veryfast";
        }
        if (!crfSpecified) {
            options.crf = 20;
        }
    }

    if (!positionals.empty()) {
        if (options.input.empty() && options.output.empty() && positionals.size() == 2) {
            options.input = pathFromUtf8(positionals[0]);
            options.output = pathFromUtf8(positionals[1]);
        } else if (options.output.empty() && positionals.size() == 1) {
            options.output = pathFromUtf8(positionals[0]);
        } else if (options.input.empty() && positionals.size() == 1) {
            options.input = pathFromUtf8(positionals[0]);
        } else {
            throw CliError("Too many positional arguments, or input/output were "
                           "already specified with -i/-o.");
        }
    }

    validateOptions(options);
    return result;
}

void printHelp(std::ostream& output, std::string_view programName) {
    output << "video_upscaler " << VIDEO_UPSCALER_VERSION
           << " - native FFmpeg video resolution upscaler and converter\n\n"
           << "Usage:\n  " << programName
           << " -i <input> -o <output> [options]\n\n"
           << "Required:\n"
           << "  -i, --input <file>       Input video file\n"
           << "  -o, --output <file>      Output file (extension selects the container)\n\n"
           << "Resolution (choose one):\n"
           << "  -p, --preset <name>      720p, 1080p, 2k, 4k, 8k\n"
           << "                           aliases: 1440p, 2160p, 4320p\n"
           << "      --width <px>         Custom width; height is derived unless set\n"
           << "      --height <px>        Custom height; width is derived unless set\n"
           << "      --keep-aspect        Fit both custom dimensions inside the box\n"
           << "      --stretch            Ignore aspect ratio and force exact dimensions\n\n"
           << "Encoding:\n"
           << "  -c, --codec <h264|hevc>  Output codec (default: h264)\n"
           << "  -e, --encoder <mode>     auto, cpu, nvenc, qsv, amf (default: auto)\n"
           << "      --crf <0-51>         Quality, lower is better (default: 18)\n"
           << "      --speed <preset>     x264/x265 speed preset (default: slow)\n"
           << "      --fast               Speed shortcut: hardware-first encoder,\n"
           << "                           preset veryfast, CRF 20 (explicit flags win)\n"
           << "      --threads <n>        CPU encoder threads (0 = auto)\n\n"
           << "Audio and subtitles:\n"
           << "      --audio-mode <mode>  auto, copy, aac (default: auto)\n"
           << "                           auto stream-copies when possible, otherwise AAC\n"
           << "      --audio-bitrate <b>  AAC fallback bitrate (default: 192k)\n"
           << "      --no-audio           Drop all audio streams\n"
           << "      --no-subs            Drop all subtitle streams\n\n"
           << "Output:\n"
           << "  -y, --overwrite          Replace an existing output file\n"
           << "      --no-faststart       Disable MP4/MOV faststart\n"
           << "      --dry-run            Detect encoder and print the plan, write nothing\n"
           << "  -v, --verbose            Verbose diagnostics\n"
           << "  -q, --quiet              Suppress progress and informational output\n"
           << "  -h, --help               Show this help\n"
           << "  -V, --version            Show version and FFmpeg library versions\n\n"
           << "Examples:\n"
           << "  " << programName << " -i input.mp4 -o output_4k.mp4 --preset 4k\n"
           << "  " << programName
           << " -i movie.mp4 -o movie_4k.mp4 --preset 4k --fast\n"
           << "  " << programName
           << " -i input.mkv -o output_1440p.mkv --width 2560 --codec hevc\n"
           << "  " << programName
           << " -i input.mp4 -o output.mp4 --preset 1080p --encoder cpu --crf 16\n";
}

std::string versionText() {
    std::ostringstream output;
    output << "video_upscaler " << VIDEO_UPSCALER_VERSION << '\n'
           << "FFmpeg: " << av_version_info() << '\n'
           << "libavformat: " << AV_VERSION_MAJOR(avformat_version()) << '.'
           << AV_VERSION_MINOR(avformat_version()) << '.'
           << AV_VERSION_MICRO(avformat_version()) << '\n'
           << "libavcodec: " << AV_VERSION_MAJOR(avcodec_version()) << '.'
           << AV_VERSION_MINOR(avcodec_version()) << '.'
           << AV_VERSION_MICRO(avcodec_version()) << '\n'
           << "libavutil: " << AV_VERSION_MAJOR(avutil_version()) << '.'
           << AV_VERSION_MINOR(avutil_version()) << '.'
           << AV_VERSION_MICRO(avutil_version()) << '\n'
           << "libswscale: " << AV_VERSION_MAJOR(swscale_version()) << '.'
           << AV_VERSION_MINOR(swscale_version()) << '.'
           << AV_VERSION_MICRO(swscale_version()) << '\n'
           << "libswresample: " << AV_VERSION_MAJOR(swresample_version()) << '.'
           << AV_VERSION_MINOR(swresample_version()) << '.'
           << AV_VERSION_MICRO(swresample_version()) << '\n';
#ifdef __VERSION__
    output << "Compiler: GCC " << __VERSION__ << '\n';
#endif
    return output.str();
}

}  // namespace upscaler
