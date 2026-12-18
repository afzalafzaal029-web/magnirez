#pragma once

#include "ffmpeg.hpp"

#include <optional>
#include <string_view>

namespace upscaler {

struct ResolutionSize {
    int width = 0;
    int height = 0;

    [[nodiscard]] bool operator==(const ResolutionSize&) const = default;
};

struct ResolutionPlan {
    ResolutionSize source;
    ResolutionSize target;
    AVRational sourceSar{1, 1};
    double sourceAspect = 1.0;
    double scale = 1.0;
    bool preservedAspect = false;
    bool upscaling = false;
    bool adjustedForEven = false;
    bool portraitPresetBox = false;
};

inline constexpr int kMinDimension = 2;
inline constexpr int kMaxDimension = 16384;

[[nodiscard]] std::optional<ResolutionSize> presetResolution(std::string_view name);
[[nodiscard]] int makeEven(int value);

[[nodiscard]] ResolutionPlan planResolution(
    int sourceWidth,
    int sourceHeight,
    AVRational sourceSar,
    std::optional<ResolutionSize> preset,
    std::optional<int> width,
    std::optional<int> height,
    bool keepAspect,
    bool stretch);

}  // namespace upscaler
