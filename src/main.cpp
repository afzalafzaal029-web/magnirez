#include "resolution_converter/cli.hpp"
#include "resolution_converter/common.hpp"
#include "resolution_converter/ffmpeg.hpp"
#include "resolution_converter/pipeline.hpp"

#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

#ifdef _WIN32
[[nodiscard]] std::string wideToUtf8(const wchar_t* text) {
    if (text == nullptr) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr,
                        nullptr);
    result.resize(static_cast<std::size_t>(size - 1));
    return result;
}

[[nodiscard]] std::vector<std::string> collectArguments() {
    int argumentCount = 0;
    LPWSTR* wideArguments =
        CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (wideArguments == nullptr) {
        return {};
    }

    std::vector<std::string> arguments;
    arguments.reserve(static_cast<std::size_t>(argumentCount));
    for (int index = 0; index < argumentCount; ++index) {
        arguments.push_back(wideToUtf8(wideArguments[index]));
    }
    LocalFree(wideArguments);
    return arguments;
}

void enableUtf8Console() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    // Make sure Ctrl+C reaches this process even when the launcher ignored it.
    SetConsoleCtrlHandler(nullptr, FALSE);
}
#else
[[nodiscard]] std::vector<std::string> collectArguments(int argc,
                                                        char* argv[]) {
    std::vector<std::string> arguments;
    arguments.reserve(static_cast<std::size_t>(argc > 0 ? argc : 0));
    for (int index = 0; index < argc; ++index) {
        if (argv[index] != nullptr) {
            arguments.emplace_back(argv[index]);
        }
    }
    return arguments;
}

void enableUtf8Console() {}
#endif

[[nodiscard]] std::string programNameFrom(const std::vector<std::string>& args) {
    if (args.empty()) {
        return "video_upscaler";
    }
    const std::filesystem::path path = upscaler::pathFromUtf8(args.front());
    const std::string name = upscaler::pathToUtf8(path.filename());
    return name.empty() ? std::string("video_upscaler") : name;
}

}  // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    (void)argc;
    (void)argv;
    enableUtf8Console();
    std::vector<std::string> arguments = collectArguments();
#else
    enableUtf8Console();
    std::vector<std::string> arguments = collectArguments(argc, argv);
#endif

    if (arguments.empty()) {
        upscaler::logError("Could not read the command line arguments.");
        return 1;
    }

    upscaler::installSignalHandlers();

    std::vector<char*> argumentPointers;
    argumentPointers.reserve(arguments.size());
    for (std::string& argument : arguments) {
        argumentPointers.push_back(argument.data());
    }
    const int argumentCount = static_cast<int>(argumentPointers.size());
    const std::string programName = programNameFrom(arguments);

    try {
        const upscaler::CliResult parsed =
            upscaler::parseCommandLine(argumentCount, argumentPointers.data());

        if (parsed.showHelp) {
            upscaler::printHelp(std::cout, programName);
            return 0;
        }
        if (parsed.showVersion) {
            std::cout << upscaler::versionText();
            return 0;
        }

        const upscaler::Options& options = parsed.options;
        upscaler::setLogVerbose(options.verbose);
        upscaler::setLogQuiet(options.quiet);
        av_log_set_flags(AV_LOG_SKIP_REPEATED);
        av_log_set_level(options.quiet ? AV_LOG_QUIET
                                       : (options.verbose ? AV_LOG_INFO
                                                          : AV_LOG_WARNING));

        upscaler::runPipeline(options);
        return 0;
    } catch (const upscaler::CliError& error) {
        upscaler::logError(error.what());
        std::cerr << "Run '" << programName << " --help' for usage.\n";
        return 2;
    } catch (const upscaler::InterruptedError& error) {
        upscaler::logError(error.what());
        return 130;
    } catch (const upscaler::FfmpegError& error) {
        upscaler::logError(error.what());
        return 1;
    } catch (const upscaler::Error& error) {
        upscaler::logError(error.what());
        return 1;
    } catch (const std::bad_alloc&) {
        upscaler::logError("Out of memory.");
        return 1;
    } catch (const std::exception& error) {
        upscaler::logError(std::string("Unexpected error: ") + error.what());
        return 1;
    } catch (...) {
        upscaler::logError("An unknown error occurred.");
        return 1;
    }
}
