#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace upscaler {

class Error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class CliError : public Error {
public:
    using Error::Error;
};

class InterruptedError : public Error {
public:
    InterruptedError() : Error("Interrupted by user") {}
};

void setLogVerbose(bool verbose);
void setLogQuiet(bool quiet);
[[nodiscard]] bool isLogVerbose() noexcept;

void logDebug(std::string_view message);
void logInfo(std::string_view message);
void logWarning(std::string_view message);
void logError(std::string_view message);

void installSignalHandlers();
[[nodiscard]] bool interrupted() noexcept;
void resetInterrupted() noexcept;

[[nodiscard]] std::string formatDuration(double seconds);
[[nodiscard]] std::string formatBytes(std::uint64_t bytes);
[[nodiscard]] std::string toLower(std::string_view text);
[[nodiscard]] std::string trim(std::string_view text);

}  // namespace upscaler
