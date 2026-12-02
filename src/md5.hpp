#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace saturn {

// Lowercase hex MD5 of the given bytes (OpenSSL EVP).
std::string md5_hex(const std::uint8_t* data, std::size_t len);

}  // namespace saturn
