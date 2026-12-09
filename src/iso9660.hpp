#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace saturn {

// Raw (2352 byte) and payload (2048 byte) CD sector geometry, plus the offsets
// used by Mode 1 sectors.
constexpr std::size_t kSectorRaw = 2352;
constexpr std::size_t kSectorData = 2048;
constexpr std::size_t kDataOff = 0x10;
constexpr std::size_t kEdcOff = 0x810;
constexpr std::size_t kEccOff = 0x81C;
constexpr std::size_t kEccPEnd = 0x8C8;

struct DirEntry {
    std::uint64_t lba = 0;
    std::uint64_t size = 0;
};

std::string trim(const std::string& text);
std::string to_uppercase(std::string text);

// Strict UTF-8 validation: rejects overlongs, surrogates and values > U+10FFFF.
bool is_valid_utf8(const std::uint8_t* data, std::size_t len);
std::string utf8_string(const std::uint8_t* data, std::size_t len);

std::uint32_t read_le32(const std::uint8_t* p);

// Parses the records of one ISO9660 directory block. Files keep their ISO name
// without the ";1" version suffix; subdirectories are skipped.
std::map<std::string, DirEntry> parse_dir_records(const std::uint8_t* buffer,
                                                  std::size_t length);

// Read-only view of a Track 1 BIN: extracts the 2048 byte payload of each raw
// sector, which is all the ISO9660 layer needs.
class IsoReader {
public:
    explicit IsoReader(const std::filesystem::path& path);

    IsoReader(const IsoReader&) = delete;
    IsoReader& operator=(const IsoReader&) = delete;

    // Files in the root directory, keyed by name.
    std::map<std::string, DirEntry> root_dir();

    std::vector<std::uint8_t> read_file(std::uint64_t lba, std::size_t size);

private:
    std::vector<std::uint8_t> read_payload(std::uint64_t lba,
                                           std::size_t n_sectors);

    std::filesystem::path path_;
    std::ifstream stream_;
};

}  // namespace saturn
