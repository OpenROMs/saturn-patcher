#include "saturn_patcher.hpp"

#include <zip.h>

#include <algorithm>
#include <array>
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
#include "iso9660.hpp"
#include "md5.hpp"

namespace saturn {
namespace {

std::string os_error(int err) {
    return std::string(std::strerror(err)) + " (os error " + std::to_string(err) +
           ")";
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
    IsoReader reader(bin_path);
    const std::map<std::string, DirEntry> root_entries = reader.root_dir();
    BinFile bin(bin_path);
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
            reader.read_file(entry.lba, static_cast<std::size_t>(entry.size));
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
