#include "ecc_edc.hpp"

namespace saturn {

EccEdc::EccEdc() {
    for (int i = 0; i < 256; ++i) {
        std::uint32_t edc = static_cast<std::uint32_t>(i);
        const auto j = static_cast<std::uint8_t>(
            ((i << 1) ^ ((i & 0x80) != 0 ? 0x11D : 0)) & 0xFF);
        ecc_f_lut_[static_cast<std::size_t>(i)] = j;
        ecc_b_lut_[static_cast<std::size_t>(i ^ j)] = static_cast<std::uint8_t>(i);
        for (int bit = 0; bit < 8; ++bit) {
            edc = (edc >> 1) ^ ((edc & 1) != 0 ? 0xD8018001u : 0u);
        }
        edc_lut_[static_cast<std::size_t>(i)] = edc;
    }
}

std::uint32_t EccEdc::generate_edc(const std::uint8_t* data, std::size_t len) const {
    std::uint32_t edc = 0;
    for (std::size_t i = 0; i < len; ++i) {
        edc = (edc >> 8) ^ edc_lut_[(edc ^ data[i]) & 0xFF];
    }
    return edc;
}

void EccEdc::generate_ecc_pq(const std::uint8_t address[4], const std::uint8_t* data,
                             std::uint8_t* ecc, int major_count, int minor_count,
                             int major_mult, int minor_inc) const {
    const int size = major_count * minor_count;
    for (int major = 0; major < major_count; ++major) {
        int index = (major >> 1) * major_mult + (major & 1);
        std::uint8_t ecc_a = 0;
        std::uint8_t ecc_b = 0;
        for (int minor = 0; minor < minor_count; ++minor) {
            const std::uint8_t temp =
                index < 4 ? address[index] : data[index - 4];
            index += minor_inc;
            if (index >= size) {
                index -= size;
            }
            ecc_b ^= temp;
            ecc_a = ecc_f_lut_[static_cast<std::size_t>(ecc_a ^ temp)];
        }
        ecc_a = ecc_b_lut_[static_cast<std::size_t>(ecc_f_lut_[ecc_a] ^ ecc_b)];
        ecc[major] = ecc_a;
        ecc[major + major_count] = static_cast<std::uint8_t>(ecc_a ^ ecc_b);
    }
}

}  // namespace saturn
