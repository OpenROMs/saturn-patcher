#pragma once

#include <cstdint>
#include <vector>

namespace saturn {

// A parsed BSDIFF40 patch (bsdiff 4.x, as produced by the official Sega Saturn
// Patcher). Parsing mirrors the Rust original: only the header is validated up
// front, the bzip2 blocks are inflated when the patch is applied.
class Bspatch40 {
public:
    explicit Bspatch40(const std::vector<std::uint8_t>& patch);

    std::vector<std::uint8_t> apply(const std::vector<std::uint8_t>& source) const;

private:
    const std::vector<std::uint8_t>& patch_;
    std::uint64_t ctrl_size_ = 0;
    std::uint64_t delta_size_ = 0;
    std::uint64_t target_size_ = 0;
};

}  // namespace saturn
