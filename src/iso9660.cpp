#include "iso9660.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstring>

#include "error.hpp"

namespace saturn {
namespace {

std::string os_error(int err) {
    return std::string(std::strerror(err)) + " (os error " + std::to_string(err) +
           ")";
}

}  // namespace

std::string trim(const std::string& text) {
    const auto not_space = [](unsigned char c) { return std::isspace(c) == 0; };
    auto begin = std::find_if(text.begin(), text.end(), not_space);
    auto end = std::find_if(text.rbegin(), text.rend(), not_space).base();
    if (begin >= end) {
        return {};
    }
    return std::string(begin, end);
}

std::string to_uppercase(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return text;
}

bool is_valid_utf8(const std::uint8_t* data, std::size_t len) {
    std::size_t i = 0;
    while (i < len) {
        const std::uint8_t byte = data[i];
        if (byte < 0x80) {
            ++i;
            continue;
        }

        std::size_t extra = 0;
        std::uint32_t codepoint = 0;
        if ((byte & 0xE0) == 0xC0) {
            extra = 1;
            codepoint = byte & 0x1F;
        } else if ((byte & 0xF0) == 0xE0) {
            extra = 2;
            codepoint = byte & 0x0F;
        } else if ((byte & 0xF8) == 0xF0) {
            extra = 3;
            codepoint = byte & 0x07;
        } else {
            return false;
        }
        if (i + extra >= len) {
            return false;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const std::uint8_t next = data[i + k];
            if ((next & 0xC0) != 0x80) {
                return false;
            }
            codepoint = (codepoint << 6) | (next & 0x3F);
        }
        if ((extra == 1 && codepoint < 0x80) ||
            (extra == 2 && codepoint < 0x800) ||
            (extra == 3 && codepoint < 0x10000) || codepoint > 0x10FFFF ||
            (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

std::string utf8_string(const std::uint8_t* data, std::size_t len) {
    if (!is_valid_utf8(data, len)) {
        throw Error("invalid utf-8 sequence");
    }
    return std::string(reinterpret_cast<const char*>(data), len);
}

std::uint32_t read_le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

std::map<std::string, DirEntry> parse_dir_records(const std::uint8_t* buffer,
                                                  std::size_t length) {
    std::map<std::string, DirEntry> out;
    std::size_t pos = 0;
    while (pos < length) {
        const std::size_t record_len = buffer[pos];
        if (record_len == 0) {
            const std::size_t next = (pos / kSectorData + 1) * kSectorData;
            if (next >= length) {
                break;
            }
            pos = next;
            continue;
        }
        if (pos + record_len > length) {
            break;
        }
        const std::uint8_t* record = buffer + pos;
        if (record_len < 34) {
            throw Error("invalid ISO9660 directory record");
        }
        const std::uint64_t lba = read_le32(record + 2);
        const std::uint64_t size = read_le32(record + 10);
        const std::uint8_t flags = record[25];
        const std::size_t name_len = record[32];
        if (33 + name_len > record_len) {
            throw Error("invalid ISO9660 directory record");
        }
        const std::uint8_t* name_bytes = record + 33;
        const bool is_dot = name_len == 1 && (name_bytes[0] == 0x00 ||
                                              name_bytes[0] == 0x01);
        if (!is_dot && (flags & 0x02) == 0) {
            std::string name = utf8_string(name_bytes, name_len);
            const std::size_t semicolon = name.find(';');
            if (semicolon != std::string::npos) {
                name.resize(semicolon);
            }
            out[name] = DirEntry{lba, size};
        }
        pos += record_len;
    }
    return out;
}

IsoReader::IsoReader(const std::filesystem::path& path) : path_(path) {
    errno = 0;
    stream_.open(path, std::ios::in | std::ios::binary);
    if (!stream_.is_open()) {
        const int error = errno == 0 ? ENOENT : errno;
        throw Error("opening " + path.string(), {os_error(error)});
    }
}

std::vector<std::uint8_t> IsoReader::read_payload(std::uint64_t lba,
                                                  std::size_t n_sectors) {
    std::vector<std::uint8_t> out;
    out.reserve(n_sectors * kSectorData);
    std::array<std::uint8_t, kSectorRaw> sector{};
    for (std::size_t i = 0; i < n_sectors; ++i) {
        stream_.clear();
        stream_.seekg(static_cast<std::streamoff>((lba + i) * kSectorRaw));
        stream_.read(reinterpret_cast<char*>(sector.data()),
                     static_cast<std::streamsize>(sector.size()));
        if (static_cast<std::size_t>(stream_.gcount()) != sector.size()) {
            throw Error("failed to fill whole buffer");
        }
        out.insert(out.end(), sector.begin() + kDataOff,
                   sector.begin() + kDataOff + kSectorData);
    }
    return out;
}

std::map<std::string, DirEntry> IsoReader::root_dir() {
    const std::vector<std::uint8_t> pvd = read_payload(16, 1);
    if (std::memcmp(pvd.data() + 1, "CD001", 5) != 0) {
        throw Error("not an ISO9660 image (no CD001 at LBA 16)");
    }
    if (pvd[0] != 0x01) {
        throw Error("LBA 16 is not the PVD (type " +
                    std::to_string(static_cast<unsigned int>(pvd[0])) + ")");
    }

    const std::uint8_t* root_record = pvd.data() + 156;
    const std::uint64_t root_lba = read_le32(root_record + 2);
    const std::uint64_t root_size = read_le32(root_record + 10);

    const std::uint64_t n_sectors =
        (root_size + kSectorData - 1) / kSectorData;
    const std::vector<std::uint8_t> dir_data =
        read_payload(root_lba, static_cast<std::size_t>(n_sectors));
    if (root_size > dir_data.size()) {
        throw Error("invalid ISO9660 root directory");
    }
    return parse_dir_records(dir_data.data(),
                             static_cast<std::size_t>(root_size));
}

std::vector<std::uint8_t> IsoReader::read_file(std::uint64_t lba,
                                               std::size_t size) {
    const std::size_t n_sectors = (size + kSectorData - 1) / kSectorData;
    std::vector<std::uint8_t> payload = read_payload(lba, n_sectors);
    if (payload.size() > size) {
        payload.resize(size);
    }
    return payload;
}

}  // namespace saturn
