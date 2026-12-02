#include "saturn_patcher.hpp"

#include <zip.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <utility>

#include "bsdiff40.hpp"
#include "ecc_edc.hpp"
#include "error.hpp"
#include "md5.hpp"

namespace saturn {
namespace {

constexpr std::size_t kSectorRaw = 2352;
constexpr std::size_t kSectorData = 2048;
constexpr std::size_t kDataOff = 0x10;
constexpr std::size_t kEdcOff = 0x810;
constexpr std::size_t kEccOff = 0x81C;
constexpr std::size_t kEccPEnd = 0x8C8;

std::string os_error(int err) {
    return std::string(std::strerror(err)) + " (os error " + std::to_string(err) +
           ")";
}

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

// Strict UTF-8 validation: rejects overlongs, surrogates and values > U+10FFFF.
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

struct ZipCloser {
    void operator()(zip_t* archive) const { zip_close(archive); }
};
using ZipPtr = std::unique_ptr<zip_t, ZipCloser>;

struct ZipFileCloser {
    void operator()(zip_file_t* file) const { zip_fclose(file); }
};
using ZipFilePtr = std::unique_ptr<zip_file_t, ZipFileCloser>;

ZipPtr open_zip(const std::filesystem::path& path) {
    int error = 0;
    errno = 0;
    zip_t* archive = zip_open(path.string().c_str(), ZIP_RDONLY, &error);
    const int saved_errno = errno;
    if (archive == nullptr) {
        if (error == ZIP_ER_NOZIP) {
            throw Error("invalid Zip archive: Could not find EOCD");
        }
        // The Rust original surfaces the io::Error for a failed open, e.g.
        // "No such file or directory (os error 2)", so prefer errno when the
        // underlying open failed.
        if (saved_errno != 0) {
            throw Error("opening " + path.string(), {os_error(saved_errno)});
        }
        zip_error_t zip_error;
        zip_error_init_with_code(&zip_error, error);
        std::string cause = zip_error_strerror(&zip_error);
        zip_error_fini(&zip_error);
        throw Error("opening " + path.string(), {std::move(cause)});
    }
    return ZipPtr(archive);
}

// Returns nullopt when the archive has no such entry.
std::optional<std::vector<std::uint8_t>> read_entry(zip_t* archive,
                                                    const char* name) {
    const zip_int64_t index = zip_name_locate(archive, name, 0);
    if (index < 0) {
        return std::nullopt;
    }
    zip_file_t* raw =
        zip_fopen_index(archive, static_cast<zip_uint64_t>(index), 0);
    if (raw == nullptr) {
        throw Error("specified file not found in archive");
    }
    ZipFilePtr file(raw);

    std::vector<std::uint8_t> out;
    std::array<std::uint8_t, 1 << 15> buffer{};
    for (;;) {
        const zip_int64_t count =
            zip_fread(file.get(), buffer.data(), buffer.size());
        if (count < 0) {
            throw Error("failed to read zip entry");
        }
        if (count == 0) {
            break;
        }
        out.insert(out.end(), buffer.begin(),
                   buffer.begin() + static_cast<std::size_t>(count));
    }
    return out;
}

class BinFile {
public:
    explicit BinFile(const std::filesystem::path& path) {
        errno = 0;
        stream_.open(path, std::ios::in | std::ios::out | std::ios::binary);
        if (!stream_.is_open()) {
            const int error = errno == 0 ? ENOENT : errno;
            throw Error("opening " + path.string(), {os_error(error)});
        }
    }

    void read_at(std::uint64_t offset, std::uint8_t* buffer, std::size_t length) {
        stream_.clear();
        stream_.seekg(static_cast<std::streamoff>(offset));
        stream_.read(reinterpret_cast<char*>(buffer),
                     static_cast<std::streamsize>(length));
        if (static_cast<std::size_t>(stream_.gcount()) != length) {
            throw Error("failed to fill whole buffer");
        }
    }

    void write_at(std::uint64_t offset, const std::uint8_t* buffer,
                  std::size_t length) {
        stream_.clear();
        stream_.seekp(static_cast<std::streamoff>(offset));
        stream_.write(reinterpret_cast<const char*>(buffer),
                      static_cast<std::streamsize>(length));
        if (!stream_) {
            throw Error("failed to write");
        }
    }

    void sync() {
        stream_.flush();
        if (!stream_) {
            throw Error("failed to sync");
        }
    }

private:
    std::fstream stream_;
};

struct DirEntry {
    std::uint64_t lba = 0;
    std::uint64_t size = 0;
};

std::vector<std::uint8_t> read_payload(BinFile& bin, std::uint64_t lba,
                                       std::size_t n_sectors) {
    std::vector<std::uint8_t> out;
    out.reserve(n_sectors * kSectorData);
    std::array<std::uint8_t, kSectorRaw> sector{};
    for (std::size_t i = 0; i < n_sectors; ++i) {
        bin.read_at((lba + i) * kSectorRaw, sector.data(), sector.size());
        out.insert(out.end(), sector.begin() + kDataOff,
                   sector.begin() + kDataOff + kSectorData);
    }
    return out;
}

std::vector<std::uint8_t> read_iso_file(BinFile& bin, std::uint64_t lba,
                                        std::size_t size) {
    const std::size_t n_sectors = (size + kSectorData - 1) / kSectorData;
    std::vector<std::uint8_t> payload = read_payload(bin, lba, n_sectors);
    if (payload.size() > size) {
        payload.resize(size);
    }
    return payload;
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

std::map<std::string, DirEntry> read_root_dir(BinFile& bin) {
    const std::vector<std::uint8_t> pvd = read_payload(bin, 16, 1);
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
        read_payload(bin, root_lba, static_cast<std::size_t>(n_sectors));
    if (root_size > dir_data.size()) {
        throw Error("invalid ISO9660 root directory");
    }
    return parse_dir_records(dir_data.data(),
                             static_cast<std::size_t>(root_size));
}

void write_iso_file(BinFile& bin, std::uint64_t lba,
                    const std::vector<std::uint8_t>& data, const EccEdc& ecc) {
    const std::size_t n_sectors = (data.size() + kSectorData - 1) / kSectorData;
    std::array<std::uint8_t, kSectorRaw> sector{};
    for (std::size_t i = 0; i < n_sectors; ++i) {
        const std::uint64_t offset = (lba + i) * kSectorRaw;
        bin.read_at(offset, sector.data(), sector.size());

        const std::size_t start = i * kSectorData;
        const std::size_t end = std::min(start + kSectorData, data.size());
        const std::size_t chunk = end - start;
        std::memcpy(sector.data() + kDataOff, data.data() + start, chunk);
        if (chunk < kSectorData) {
            std::memset(sector.data() + kDataOff + chunk, 0, kSectorData - chunk);
        }

        const std::uint32_t edc = ecc.generate_edc(sector.data(), kEdcOff);
        sector[kEdcOff + 0] = static_cast<std::uint8_t>(edc & 0xFF);
        sector[kEdcOff + 1] = static_cast<std::uint8_t>((edc >> 8) & 0xFF);
        sector[kEdcOff + 2] = static_cast<std::uint8_t>((edc >> 16) & 0xFF);
        sector[kEdcOff + 3] = static_cast<std::uint8_t>((edc >> 24) & 0xFF);
        std::memset(sector.data() + kEdcOff + 4, 0, kEccOff - (kEdcOff + 4));

        std::array<std::uint8_t, 4> address{};
        std::memcpy(address.data(), sector.data() + 0x0C, address.size());

        ecc.generate_ecc_pq(address.data(), sector.data() + kDataOff,
                            sector.data() + kEccOff, 86, 24, 2, 86);
        ecc.generate_ecc_pq(address.data(), sector.data() + kDataOff,
                            sector.data() + kEccPEnd, 52, 43, 86, 88);

        bin.write_at(offset, sector.data(), sector.size());
    }
}

}  // namespace

Ssp load_ssp(const std::filesystem::path& path) {
    ZipPtr archive = open_zip(path);

    const std::optional<std::vector<std::uint8_t>> md5_raw =
        read_entry(archive.get(), "changes.md5");
    if (!md5_raw.has_value()) {
        throw Error("specified file not found in archive");
    }
    if (!is_valid_utf8(md5_raw->data(), md5_raw->size())) {
        throw Error("stream did not contain valid UTF-8");
    }
    const std::string md5_text(reinterpret_cast<const char*>(md5_raw->data()),
                               md5_raw->size());

    std::map<std::string, std::string> expected;
    std::istringstream lines(md5_text);
    std::string raw_line;
    while (std::getline(lines, raw_line)) {
        const std::string line = trim(raw_line);
        if (line.empty()) {
            continue;
        }
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos) {
            throw Error("bad changes.md5 line: " + line);
        }
        expected[trim(line.substr(0, colon))] =
            to_uppercase(trim(line.substr(colon + 1)));
    }

    std::vector<std::string> names;
    const zip_uint64_t entry_count = zip_get_num_entries(archive.get(), 0);
    names.reserve(static_cast<std::size_t>(entry_count));
    for (zip_uint64_t i = 0; i < entry_count; ++i) {
        const char* name = zip_get_name(archive.get(), i, 0);
        if (name != nullptr) {
            names.emplace_back(name);
        }
    }

    std::vector<SspPatch> patches;
    for (const std::string& name : names) {
        constexpr const char kSuffix[] = "._DFR";
        constexpr std::size_t kSuffixLen = sizeof(kSuffix) - 1;
        if (name.size() <= kSuffixLen ||
            name.compare(name.size() - kSuffixLen, kSuffixLen, kSuffix) != 0) {
            continue;
        }
        const std::string stripped = name.substr(0, name.size() - kSuffixLen);

        const std::optional<std::vector<std::uint8_t>> patch =
            read_entry(archive.get(), name.c_str());
        if (!patch.has_value()) {
            throw Error("specified file not found in archive");
        }
        const auto found = expected.find(stripped);
        if (found == expected.end()) {
            throw Error("no MD5 in changes.md5 for " + stripped);
        }
        patches.push_back(SspPatch{stripped, *patch, found->second});
    }
    std::sort(patches.begin(), patches.end(),
              [](const SspPatch& a, const SspPatch& b) {
                  return a.filename < b.filename;
              });

    std::optional<std::string> version;
    if (const auto raw = read_entry(archive.get(), "version.txt");
        raw.has_value() && is_valid_utf8(raw->data(), raw->size())) {
        version = trim(std::string(reinterpret_cast<const char*>(raw->data()),
                                   raw->size()));
    }

    return Ssp{std::move(patches), std::move(version)};
}

void apply_ssp(const Ssp& ssp, const std::filesystem::path& bin_path,
               const std::function<void(const Progress&)>& on_progress) {
    BinFile bin(bin_path);
    const std::map<std::string, DirEntry> root_entries = read_root_dir(bin);
    const EccEdc ecc;

    for (const SspPatch& patch : ssp.patches) {
        const auto found = root_entries.find(patch.filename);
        if (found == root_entries.end()) {
            throw Error("'" + patch.filename + "' not found in ISO root");
        }
        const DirEntry& entry = found->second;

        on_progress(Progress{ProgressKind::Start, patch.filename, entry.lba,
                             entry.size, 0});

        const std::vector<std::uint8_t> original =
            read_iso_file(bin, entry.lba, static_cast<std::size_t>(entry.size));
        const std::string got =
            to_uppercase(md5_hex(original.data(), original.size()));
        if (got != patch.expected_source_md5) {
            throw Error(patch.filename + ": source MD5 mismatch (got " + got +
                        ", want " + patch.expected_source_md5 +
                        ") \u2014 wrong base or already patched");
        }
        on_progress(Progress{ProgressKind::SourceVerified, patch.filename, 0, 0, 0});

        std::unique_ptr<Bspatch40> patcher;
        try {
            patcher = std::make_unique<Bspatch40>(patch.patch);
        } catch (const Error& error) {
            throw Error("bsdiff parse for " + patch.filename + ": " +
                        error.what());
        }

        std::vector<std::uint8_t> patched;
        try {
            patched = patcher->apply(original);
        } catch (const Error& error) {
            throw Error("bsdiff apply for " + patch.filename + ": " +
                        error.what());
        }

        if (patched.size() != original.size()) {
            throw Error(patch.filename + ": patched size " +
                        std::to_string(patched.size()) + " != original " +
                        std::to_string(original.size()) +
                        ", in-place rewrite not supported");
        }

        write_iso_file(bin, entry.lba, patched, ecc);
        on_progress(Progress{ProgressKind::Patched, patch.filename, 0, 0,
                             patched.size()});
    }

    bin.sync();
    on_progress(Progress{ProgressKind::Done, {}, 0, 0, 0});
}

}  // namespace saturn
