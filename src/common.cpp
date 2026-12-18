#include "resolution_converter/common.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>

namespace upscaler {
namespace {

std::atomic_bool g_verbose{false};
std::atomic_bool g_quiet{false};
std::atomic_bool g_interrupted{false};

void handleSignal(int) {
    g_interrupted.store(true, std::memory_order_relaxed);
}

}  // namespace

void setLogVerbose(bool verbose) {
    g_verbose.store(verbose, std::memory_order_relaxed);
}

void setLogQuiet(bool quiet) {
    g_quiet.store(quiet, std::memory_order_relaxed);
}

bool isLogVerbose() noexcept {
    return g_verbose.load(std::memory_order_relaxed);
}

void logDebug(std::string_view message) {
    if (!g_verbose.load(std::memory_order_relaxed)) {
        return;
    }
    std::cerr << "debug: " << message << '\n';
}

void logInfo(std::string_view message) {
    if (g_quiet.load(std::memory_order_relaxed)) {
        return;
    }
    std::cerr << message << '\n';
}

void logWarning(std::string_view message) {
    std::cerr << "warning: " << message << '\n';
}

void logError(std::string_view message) {
    std::cerr << "error: " << message << '\n';
}

void installSignalHandlers() {
    std::signal(SIGINT, handleSignal);
#ifdef SIGBREAK
    std::signal(SIGBREAK, handleSignal);
#endif
#ifdef SIGTERM
    std::signal(SIGTERM, handleSignal);
#endif
}

bool interrupted() noexcept {
    return g_interrupted.load(std::memory_order_relaxed);
}

void resetInterrupted() noexcept {
    g_interrupted.store(false, std::memory_order_relaxed);
}

std::string formatDuration(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) {
        seconds = 0.0;
    }

    const auto total = static_cast<std::int64_t>(std::llround(seconds));
    const std::int64_t hours = total / 3600;
    const std::int64_t minutes = (total % 3600) / 60;
    const std::int64_t secs = total % 60;

    std::ostringstream stream;
    if (hours > 0) {
        stream << hours << ':' << std::setfill('0') << std::setw(2) << minutes << ':'
               << std::setw(2) << secs;
    } else {
        stream << minutes << ':' << std::setfill('0') << std::setw(2) << secs;
    }
    return stream.str();
}

std::string formatBytes(std::uint64_t bytes) {
    static constexpr const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(units)) {
        value /= 1024.0;
        ++unit;
    }

    std::ostringstream stream;
    stream << std::fixed << std::setprecision(unit == 0 ? 0 : 1) << value << ' '
           << units[unit];
    return stream.str();
}

std::string toLower(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
        result.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch))));
    }
    return result;
}

std::string trim(std::string_view text) {
    std::size_t begin = 0;
    while (begin < text.size() &&
           std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    std::size_t end = text.size();
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

}  // namespace upscaler
