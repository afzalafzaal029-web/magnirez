#pragma once

#include "cli.hpp"

namespace upscaler {

// Runs the complete conversion. Throws CliError, Error, FfmpegError, or
// InterruptedError on failure; all temporary output is removed on error.
void runPipeline(const Options& options);

}  // namespace upscaler
