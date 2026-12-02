#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace saturn {

// One file entry inside a .ssp.
struct SspPatch {
    std::string filename;
    std::vector<std::uint8_t> patch;
    // Uppercase hex MD5 of the expected source file, i.e. bsdiff's input.
    std::string expected_source_md5;
};

// Parsed .ssp.
struct Ssp {
    std::vector<SspPatch> patches;
    std::optional<std::string> version;
};

enum class ProgressKind { Start, SourceVerified, Patched, Done };

// Progress events emitted during apply_ssp().
struct Progress {
    ProgressKind kind = ProgressKind::Done;
    std::string filename;         // Start, SourceVerified, Patched
    std::uint64_t lba = 0;        // Start
    std::uint64_t size = 0;       // Start
    std::size_t bytes_written = 0;  // Patched
};

// Reads the patch set from a .ssp archive.
Ssp load_ssp(const std::filesystem::path& path);

// Applies every patch to the Track 1 BIN in place.
void apply_ssp(const Ssp& ssp, const std::filesystem::path& bin_path,
               const std::function<void(const Progress&)>& on_progress);

}  // namespace saturn
