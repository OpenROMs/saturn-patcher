#pragma once

#include <cstdint>
#include <vector>

namespace saturn {

// Classic BSDIFF40 patch (bsdiff 4.x, as written by Sega Saturn Patcher and by
// OpenROM's Dart encoder): "BSDIFF40" magic, three bzip2 blocks, sign-magnitude
// control values.
std::vector<std::uint8_t> bsdiff40_encode(
    const std::vector<std::uint8_t>& old_data,
    const std::vector<std::uint8_t>& new_data);

}  // namespace saturn
