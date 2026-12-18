#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace upscaler {

class ProgressReporter {
public:
    ProgressReporter(std::int64_t totalFrames, double durationSeconds,
                     bool enabled);

    ProgressReporter(const ProgressReporter&) = delete;
    ProgressReporter& operator=(const ProgressReporter&) = delete;

    void update(std::int64_t completedFrames, double mediaSeconds);
    void finish(std::int64_t completedFrames, double mediaSeconds);

    [[nodiscard]] bool enabled() const noexcept { return enabled_; }

private:
    [[nodiscard]] std::string renderLine(std::int64_t completedFrames,
                                         double mediaSeconds,
                                         bool finalLine) const;
    void writeLine(const std::string& line, bool finalLine);

    bool enabled_ = false;
    bool interactive_ = false;
    bool finished_ = false;
    std::size_t lastLineLength_ = 0;
    std::int64_t totalFrames_ = 0;
    double durationSeconds_ = 0.0;
    std::chrono::steady_clock::time_point started_;
    std::chrono::steady_clock::time_point lastUpdate_;
};

}  // namespace upscaler
