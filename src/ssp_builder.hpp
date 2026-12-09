#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>

namespace saturn {

// Inputs for building a .ssp from two Track 1 BINs.
struct SspBuildOptions {
    std::filesystem::path original_bin;
    std::filesystem::path modified_bin;
    std::filesystem::path output;
    std::string version = "1.0.0";
};

struct SspBuildSummary {
    std::size_t changed = 0;
    std::size_t skipped = 0;
};

using SspBuildLog = std::function<void(const std::string&)>;

// Compares the ISO9660 root directories of both BINs and writes a .ssp archive
// containing one bsdiff patch per changed file, plus changes.md5 and
// version.txt, matching the layout Sega Saturn Patcher produces.
SspBuildSummary build_ssp(const SspBuildOptions& options,
                          const SspBuildLog& on_log = {});

}  // namespace saturn
