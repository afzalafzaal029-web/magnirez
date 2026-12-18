#include "resolution_converter/resolution.hpp"

#include "resolution_converter/common.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace upscaler {
namespace {

[[nodiscard]] int evenDown(int value) {
    value = std::max(value, kMinDimension);
    if ((value % 2) != 0) {
        --value;
    }
    return std::max(value, kMinDimension);
}

[[nodiscard]] int checkedDimension(int value, std::string_view label) {
    if (value < kMinDimension || value > kMaxDimension) {
        throw Error(std::string(label) + " must be between " +
                    std::to_string(kMinDimension) + " and " +
                    std::to_string(kMaxDimension) + " pixels, got " +
                    std::to_string(value) + ".");
    }
    return value;
}

[[nodiscard]] double sanitizedSar(AVRational sar) {
    if (sar.num <= 0 || sar.den <= 0) {
        return 1.0;
    }
    return static_cast<double>(sar.num) / static_cast<double>(sar.den);
}

}  // namespace

std::optional<ResolutionSize> presetResolution(std::string_view name) {
    const std::string key = toLower(trim(name));

    if (key == "720p" || key == "hd" || key == "hd720") {
        return ResolutionSize{1280, 720};
    }
    if (key == "1080p" || key == "fhd" || key == "fullhd" || key == "full-hd") {
        return ResolutionSize{1920, 1080};
    }
    if (key == "2k" || key == "qhd" || key == "1440p" || key == "wqhd") {
        return ResolutionSize{2560, 1440};
    }
    if (key == "4k" || key == "uhd" || key == "2160p") {
        return ResolutionSize{3840, 2160};
    }
    if (key == "8k" || key == "uhd8k" || key == "4320p") {
        return ResolutionSize{7680, 4320};
    }
    return std::nullopt;
}

int makeEven(int value) {
    return evenDown(value);
}

ResolutionPlan planResolution(int sourceWidth,
                             int sourceHeight,
                             AVRational sourceSar,
                             std::optional<ResolutionSize> preset,
                             std::optional<int> width,
                             std::optional<int> height,
                             bool keepAspect,
                             bool stretch) {
    if (sourceWidth < kMinDimension || sourceHeight < kMinDimension) {
        throw Error("Invalid source dimensions: " + std::to_string(sourceWidth) +
                    "x" + std::to_string(sourceHeight) + ".");
    }

    if (preset.has_value() && (width.has_value() || height.has_value())) {
        throw Error("Use --preset or --width/--height, not both.");
    }
    if (stretch && !preset.has_value() && !(width.has_value() && height.has_value())) {
        throw Error("--stretch requires both --width and --height (or --preset).");
    }
    if (stretch && keepAspect) {
        throw Error("--stretch and --keep-aspect are mutually exclusive.");
    }

    if (width.has_value()) {
        (void)checkedDimension(*width, "--width");
    }
    if (height.has_value()) {
        (void)checkedDimension(*height, "--height");
    }

    ResolutionPlan plan;
    plan.source = ResolutionSize{sourceWidth, sourceHeight};
    plan.sourceSar = (sourceSar.num > 0 && sourceSar.den > 0)
                         ? sourceSar
                         : AVRational{1, 1};
    plan.sourceAspect = (static_cast<double>(sourceWidth) / sourceHeight) *
                        sanitizedSar(plan.sourceSar);

    int boxWidth = 0;
    int boxHeight = 0;
    bool fit = false;

    if (preset.has_value()) {
        boxWidth = preset->width;
        boxHeight = preset->height;

        if (!stretch && plan.sourceAspect < 1.0 && boxWidth > boxHeight) {
            std::swap(boxWidth, boxHeight);
            plan.portraitPresetBox = true;
        }

        if (stretch) {
            const int targetWidth = evenDown(boxWidth);
            const int targetHeight = evenDown(boxHeight);
            plan.adjustedForEven =
                targetWidth != boxWidth || targetHeight != boxHeight;
            plan.target = ResolutionSize{targetWidth, targetHeight};
        } else {
            fit = true;
        }
    } else if (width.has_value() && height.has_value()) {
        boxWidth = *width;
        boxHeight = *height;
        if (stretch || !keepAspect) {
            const int targetWidth = evenDown(boxWidth);
            const int targetHeight = evenDown(boxHeight);
            plan.adjustedForEven =
                targetWidth != boxWidth || targetHeight != boxHeight;
            plan.target = ResolutionSize{targetWidth, targetHeight};
        } else {
            fit = true;
        }
    } else if (width.has_value()) {
        boxWidth = *width;
        fit = true;
    } else if (height.has_value()) {
        boxHeight = *height;
        fit = true;
    } else {
        throw Error("Specify a resolution with --preset, --width, or --height.");
    }

    if (fit) {
        const double displayWidth =
            static_cast<double>(sourceWidth) * sanitizedSar(plan.sourceSar);
        const double displayHeight = static_cast<double>(sourceHeight);
        if (displayWidth <= 0.0 || displayHeight <= 0.0) {
            throw Error("Invalid source display aspect ratio.");
        }

        double scale = 0.0;
        if (boxWidth > 0 && boxHeight > 0) {
            scale = std::min(static_cast<double>(boxWidth) / displayWidth,
                             static_cast<double>(boxHeight) / displayHeight);
        } else if (boxWidth > 0) {
            scale = static_cast<double>(boxWidth) / displayWidth;
        } else {
            scale = static_cast<double>(boxHeight) / displayHeight;
        }

        if (!std::isfinite(scale) || scale <= 0.0) {
            throw Error("Could not compute a valid target resolution.");
        }

        const int rawWidth = static_cast<int>(std::llround(displayWidth * scale));
        const int rawHeight = static_cast<int>(std::llround(displayHeight * scale));
        if (rawWidth > kMaxDimension || rawHeight > kMaxDimension) {
            throw Error("Target dimensions exceed the supported maximum of " +
                        std::to_string(kMaxDimension) + " pixels.");
        }

        plan.target = ResolutionSize{evenDown(rawWidth), evenDown(rawHeight)};
        plan.preservedAspect = true;
        plan.adjustedForEven =
            plan.target.width != rawWidth || plan.target.height != rawHeight;
    }

    if (plan.target.width < kMinDimension || plan.target.height < kMinDimension) {
        throw Error("Target resolution is too small.");
    }
    if (plan.target.width > kMaxDimension || plan.target.height > kMaxDimension) {
        throw Error("Target dimensions exceed the supported maximum of " +
                    std::to_string(kMaxDimension) + " pixels.");
    }

    plan.scale = std::min(static_cast<double>(plan.target.width) / sourceWidth,
                          static_cast<double>(plan.target.height) / sourceHeight);
    const auto sourceArea = static_cast<std::int64_t>(sourceWidth) * sourceHeight;
    const auto targetArea =
        static_cast<std::int64_t>(plan.target.width) * plan.target.height;
    plan.upscaling = targetArea > sourceArea;

    return plan;
}

}  // namespace upscaler
