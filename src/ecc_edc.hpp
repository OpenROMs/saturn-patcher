#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace saturn {

// Mode-1 EDC and ECC P/Q generation, ported from ecmlib (MIT), originally
// Neill Corlett's ECM algorithms.
class EccEdc {
public:
    EccEdc();

    std::uint32_t generate_edc(const std::uint8_t* data, std::size_t len) const;

    // Writes 2 * major_count bytes into `ecc`.
    void generate_ecc_pq(const std::uint8_t address[4], const std::uint8_t* data,
                         std::uint8_t* ecc, int major_count, int minor_count,
                         int major_mult, int minor_inc) const;

private:
    std::array<std::uint8_t, 256> ecc_f_lut_{};
    std::array<std::uint8_t, 256> ecc_b_lut_{};
    std::array<std::uint32_t, 256> edc_lut_{};
};

}  // namespace saturn
