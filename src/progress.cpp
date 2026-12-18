#include "resolution_converter/progress.hpp"

#include "resolution_converter/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <sstream>

#ifdef _WIN32
#include <io.h>
#endif

namespace upscaler {
namespace {

[[nodiscard]] bool stderrIsTerminal() {
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}

[[nodiscard]] double clampPercent(double value) {
    return std::clamp(value, 0.0, 100.0);
}

}  // namespace

ProgressReporter::ProgressReporter(std::int64_t totalFrames,
                                   double durationSeconds, bool enabled)
    : enabled_(enabled),
      interactive_(enabled && stderrIsTerminal()),
      totalFrames_(std::max<std::int64_t>(0, totalFrames)),
      durationSeconds_(std::max(0.0, durationSeconds)),
      started_(std::chrono::steady_clock::now()),
      lastUpdate_(started_) {}

std::string ProgressReporter::renderLine(std::int64_t completedFrames,
                                         double mediaSeconds,
                                         bool finalLine) const {
    const auto now = std::chrono::steady_clock::now();
    const double elapsed =
        std::chrono::duration<double>(now - started_).count();

    const std::int64_t frames = std::max<std::int64_t>(0, completedFrames);
    const double fps = elapsed > 0.0 ? static_cast<double>(frames) / elapsed : 0.0;

    bool havePercent = false;
    double percent = 0.0;
    if (durationSeconds_ > 0.0 && mediaSeconds >= 0.0) {
        percent = clampPercent(mediaSeconds / durationSeconds_ * 100.0);
        havePercent = true;
    } else if (totalFrames_ > 0) {
        percent = clampPercent(static_cast<double>(frames) /
                               static_cast<double>(totalFrames_) * 100.0);
        havePercent = true;
    }
    if (finalLine) {
        percent = 100.0;
        havePercent = true;
    }

    std::ostringstream line;
    if (havePercent) {
        line << std::fixed << std::setprecision(1) << percent << "% | ";
    }
    line << frames << " frames";
    if (totalFrames_ > 0) {
        line << '/' << totalFrames_;
    }
    line << std::fixed << std::setprecision(1) << " | " << fps << " fps"
         << " | elapsed " << formatDuration(elapsed);

    if (havePercent && percent > 0.0 && percent < 100.0 && elapsed > 0.0) {
        const double remaining = elapsed * (100.0 - percent) / percent;
        line << " | ETA " << formatDuration(remaining);
    } else if (havePercent && percent >= 100.0) {
        line << " | ETA 0:00";
    }

    return line.str();
}

void ProgressReporter::writeLine(const std::string& line, bool finalLine) {
    if (!enabled_) {
        return;
    }

    if (interactive_) {
        std::cerr << '\r' << line;
        if (line.size() < lastLineLength_) {
            std::cerr << std::string(lastLineLength_ - line.size(), ' ');
        }
        lastLineLength_ = line.size();
        if (finalLine) {
            std::cerr << '\n';
        }
        std::cerr.flush();
    } else {
        std::cerr << line << '\n';
    }
}

void ProgressReporter::update(std::int64_t completedFrames,
                              double mediaSeconds) {
    if (!enabled_ || finished_) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto interval = interactive_ ? std::chrono::milliseconds(100)
                                       : std::chrono::seconds(5);
    if (now - lastUpdate_ < interval) {
        return;
    }
    lastUpdate_ = now;
    writeLine(renderLine(completedFrames, mediaSeconds, false), false);
}

void ProgressReporter::finish(std::int64_t completedFrames,
                              double mediaSeconds) {
    if (!enabled_ || finished_) {
        return;
    }
    finished_ = true;
    writeLine(renderLine(completedFrames, mediaSeconds, true), true);
}

}  // namespace upscaler
