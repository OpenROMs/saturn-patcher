// Round-trip tests for the .ssp builder: a patch built from two synthetic
// Saturn Track 1 BINs must apply cleanly and reproduce the modified image
// byte for byte, and the archive must have the layout Sega Saturn Patcher
// expects (changes.md5, version.txt, <NAME>._DFR).

#include <zip.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "bsdiff40.hpp"
#include "ecc_edc.hpp"
#include "error.hpp"
#include "iso9660.hpp"
#include "md5.hpp"
#include "saturn_patcher.hpp"
#include "ssp_builder.hpp"

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    }
}

// One file of the synthetic image: ISO name and payload.
struct FixtureFile {
    std::string name;
    std::vector<std::uint8_t> data;
};

// Writes a Mode 1 Track 1 BIN holding a PVD at LBA 16, a root directory at
// LBA 17 and the given files from LBA 18 on. Mirrors the mock image used by
// OpenROM's ssp_builder_test.dart so the fixtures stay interchangeable.
void write_fixture_bin(const std::filesystem::path& path,
                       const std::vector<FixtureFile>& files) {
    constexpr std::uint32_t kRootLba = 17;
    constexpr std::uint32_t kFirstFileLba = 18;

    std::uint32_t next_lba = kFirstFileLba;
    std::vector<std::uint32_t> lbas;
    for (const FixtureFile& file : files) {
        lbas.push_back(next_lba);
        const std::uint32_t sectors =
            static_cast<std::uint32_t>((file.data.size() + saturn::kSectorData -
                                        1) /
                                       saturn::kSectorData);
        next_lba += sectors;
    }
    const std::uint32_t total_sectors = next_lba;

    std::vector<std::uint8_t> bin(static_cast<std::size_t>(total_sectors) *
                                  saturn::kSectorRaw, 0);
    const auto payload = [&bin](std::uint32_t lba) {
        return bin.data() + static_cast<std::size_t>(lba) * saturn::kSectorRaw +
               saturn::kDataOff;
    };

    std::uint8_t* pvd = payload(16);
    pvd[0] = 0x01;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 0x01;

    std::uint8_t* root = pvd + 156;
    root[0] = 34;
    root[2] = static_cast<std::uint8_t>(kRootLba & 0xFF);
    root[10] = static_cast<std::uint8_t>(saturn::kSectorData & 0xFF);
    root[11] = static_cast<std::uint8_t>((saturn::kSectorData >> 8) & 0xFF);

    std::uint8_t* dir = payload(kRootLba);
    std::size_t pos = 0;

    dir[pos] = 34;
    dir[pos + 2] = static_cast<std::uint8_t>(kRootLba & 0xFF);
    dir[pos + 10] = static_cast<std::uint8_t>(saturn::kSectorData & 0xFF);
    dir[pos + 32] = 1;
    dir[pos + 33] = 0x00;
    pos += 34;

    dir[pos] = 34;
    dir[pos + 2] = static_cast<std::uint8_t>(kRootLba & 0xFF);
    dir[pos + 10] = static_cast<std::uint8_t>(saturn::kSectorData & 0xFF);
    dir[pos + 32] = 1;
    dir[pos + 33] = 0x01;
    pos += 34;

    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string iso_name = files[i].name + ";1";
        const std::size_t rec_len = 33 + iso_name.size();
        const std::size_t padded = (rec_len % 2 != 0) ? rec_len + 1 : rec_len;
        dir[pos] = static_cast<std::uint8_t>(padded);
        dir[pos + 2] = static_cast<std::uint8_t>(lbas[i] & 0xFF);
        dir[pos + 3] = static_cast<std::uint8_t>((lbas[i] >> 8) & 0xFF);
        const std::uint32_t size = static_cast<std::uint32_t>(files[i].data.size());
        dir[pos + 10] = static_cast<std::uint8_t>(size & 0xFF);
        dir[pos + 11] = static_cast<std::uint8_t>((size >> 8) & 0xFF);
        dir[pos + 12] = static_cast<std::uint8_t>((size >> 16) & 0xFF);
        dir[pos + 13] = static_cast<std::uint8_t>((size >> 24) & 0xFF);
        dir[pos + 25] = 0x00;
        dir[pos + 32] = static_cast<std::uint8_t>(iso_name.size());
        std::memcpy(dir + pos + 33, iso_name.data(), iso_name.size());
        pos += padded;

        std::memcpy(payload(lbas[i]), files[i].data.data(),
                    files[i].data.size());
    }

    const saturn::EccEdc ecc;
    for (std::uint32_t s = 0; s < total_sectors; ++s) {
        std::uint8_t* sector = bin.data() + static_cast<std::size_t>(s) * saturn::kSectorRaw;
        sector[0] = 0x00;
        std::memset(sector + 1, 0xFF, 10);
        sector[11] = 0x00;
        sector[12] = static_cast<std::uint8_t>(s / (60 * 75));
        sector[13] = static_cast<std::uint8_t>((s / 75) % 60 + 2);
        sector[14] = static_cast<std::uint8_t>(s % 75);
        sector[15] = 0x01;

        const std::uint32_t edc = ecc.generate_edc(sector, saturn::kEdcOff);
        sector[saturn::kEdcOff + 0] = static_cast<std::uint8_t>(edc & 0xFF);
        sector[saturn::kEdcOff + 1] = static_cast<std::uint8_t>((edc >> 8) & 0xFF);
        sector[saturn::kEdcOff + 2] = static_cast<std::uint8_t>((edc >> 16) & 0xFF);
        sector[saturn::kEdcOff + 3] = static_cast<std::uint8_t>((edc >> 24) & 0xFF);
        std::memset(sector + saturn::kEdcOff + 4, 0,
                    saturn::kEccOff - (saturn::kEdcOff + 4));

        std::array<std::uint8_t, 4> address{};
        std::memcpy(address.data(), sector + 0x0C, address.size());
        ecc.generate_ecc_pq(address.data(), sector + saturn::kDataOff,
                            sector + saturn::kEccOff, 86, 24, 2, 86);
        ecc.generate_ecc_pq(address.data(), sector + saturn::kDataOff,
                            sector + saturn::kEccPEnd, 52, 43, 86, 88);
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bin.data()),
              static_cast<std::streamsize>(bin.size()));
    if (!out) {
        throw std::runtime_error("cannot write " + path.string());
    }
}

std::vector<std::uint8_t> read_all(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
}

std::map<std::string, std::vector<std::uint8_t>> read_archive(
    const std::filesystem::path& path) {
    int error = 0;
    zip_t* archive = zip_open(path.string().c_str(), ZIP_RDONLY, &error);
    if (archive == nullptr) {
        throw std::runtime_error("cannot open " + path.string());
    }
    std::map<std::string, std::vector<std::uint8_t>> out;
    const zip_int64_t count = zip_get_num_entries(archive, 0);
    for (zip_int64_t i = 0; i < count; ++i) {
        const char* name = zip_get_name(archive, static_cast<zip_uint64_t>(i), 0);
        zip_file_t* file = zip_fopen_index(archive, static_cast<zip_uint64_t>(i), 0);
        std::vector<std::uint8_t> data;
        std::array<std::uint8_t, 1 << 13> buffer{};
        for (;;) {
            const zip_int64_t got = zip_fread(file, buffer.data(), buffer.size());
            if (got <= 0) {
                break;
            }
            data.insert(data.end(), buffer.begin(), buffer.begin() + got);
        }
        zip_fclose(file);
        out[name] = std::move(data);
    }
    zip_close(archive);
    return out;
}

std::string text_of(const std::vector<std::uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

std::vector<std::uint8_t> pattern(std::size_t size, std::uint8_t seed) {
    std::vector<std::uint8_t> out(size);
    for (std::size_t i = 0; i < size; ++i) {
        out[i] = static_cast<std::uint8_t>((i * 31 + seed * 7) & 0xFF);
    }
    return out;
}

struct TempDir {
    std::filesystem::path path;

    TempDir() {
        path = std::filesystem::temp_directory_path() /
               ("saturn-ssp-test-" + std::to_string(::rand()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path operator/(const std::string& name) const {
        return path / name;
    }
};

void test_archive_structure() {
    TempDir dir;
    write_fixture_bin(dir / "orig.bin",
                      {{"TEST.BIN", pattern(4000, 1)}, {"KEEP.BIN", pattern(500, 2)}});
    write_fixture_bin(dir / "mod.bin",
                      {{"TEST.BIN", pattern(4000, 9)}, {"KEEP.BIN", pattern(500, 2)}});

    saturn::SspBuildOptions options;
    options.original_bin = dir / "orig.bin";
    options.modified_bin = dir / "mod.bin";
    options.output = dir / "patch.ssp";
    options.version = "1.2.3";

    const saturn::SspBuildSummary summary = saturn::build_ssp(options);
    check(summary.changed == 1, "one changed file is reported");
    check(summary.skipped == 0, "nothing is skipped");

    const auto entries = read_archive(options.output);
    check(entries.count("changes.md5") == 1, "archive has changes.md5");
    check(entries.count("version.txt") == 1, "archive has version.txt");
    check(entries.count("TEST.BIN._DFR") == 1, "archive has TEST.BIN._DFR");
    check(entries.count("KEEP.BIN._DFR") == 0, "unchanged file has no patch");

    check(text_of(entries.at("version.txt")) == "1.2.3\n",
          "version.txt holds the version");

    saturn::IsoReader reader(options.original_bin);
    const auto root = reader.root_dir();
    const auto test_entry = root.at("TEST.BIN");
    const std::vector<std::uint8_t> original =
        reader.read_file(test_entry.lba, test_entry.size);
    const std::string want = "TEST.BIN: " +
                             saturn::to_uppercase(saturn::md5_hex(
                                 original.data(), original.size())) + "\n";
    check(text_of(entries.at("changes.md5")) == want,
          "changes.md5 holds the uppercase MD5 of the original file");
}

void test_round_trip() {
    TempDir dir;
    const std::vector<std::uint8_t> small_orig = pattern(3000, 3);
    const std::vector<std::uint8_t> small_mod = pattern(3000, 4);
    const std::vector<std::uint8_t> big_orig = pattern(70000, 5);
    std::vector<std::uint8_t> big_mod = big_orig;
    for (std::size_t i = 1000; i < 1200; ++i) {
        big_mod[i] ^= 0x5A;
    }

    write_fixture_bin(dir / "orig.bin",
                      {{"BOOT.BIN", small_orig},
                       {"DATA.BIN", big_orig},
                       {"SAME.BIN", pattern(2048, 6)}});
    write_fixture_bin(dir / "mod.bin",
                      {{"BOOT.BIN", small_mod},
                       {"DATA.BIN", big_mod},
                       {"SAME.BIN", pattern(2048, 6)}});

    saturn::SspBuildOptions options;
    options.original_bin = dir / "orig.bin";
    options.modified_bin = dir / "mod.bin";
    options.output = dir / "patch.ssp";

    const saturn::SspBuildSummary summary = saturn::build_ssp(options);
    check(summary.changed == 2, "two files are patched");

    std::filesystem::copy_file(options.original_bin, dir / "target.bin");
    const saturn::Ssp ssp = saturn::load_ssp(options.output);
    check(ssp.patches.size() == 2, "two patches load from the archive");
    check(ssp.version.has_value() && *ssp.version == "1.0.0",
          "default version is 1.0.0");

    saturn::apply_ssp(ssp, dir / "target.bin", [](const saturn::Progress&) {});

    const std::vector<std::uint8_t> want = read_all(dir / "mod.bin");
    const std::vector<std::uint8_t> got = read_all(dir / "target.bin");
    check(got.size() == want.size(), "patched image keeps its size");
    check(got == want, "patched image is byte-identical to the modified image");
}

void test_apply_rejects_wrong_base() {
    TempDir dir;
    write_fixture_bin(dir / "orig.bin", {{"TEST.BIN", pattern(2048, 7)}});
    write_fixture_bin(dir / "mod.bin", {{"TEST.BIN", pattern(2048, 8)}});
    write_fixture_bin(dir / "other.bin", {{"TEST.BIN", pattern(2048, 9)}});

    saturn::SspBuildOptions options;
    options.original_bin = dir / "orig.bin";
    options.modified_bin = dir / "mod.bin";
    options.output = dir / "patch.ssp";
    saturn::build_ssp(options);

    const saturn::Ssp ssp = saturn::load_ssp(options.output);
    bool threw = false;
    try {
        saturn::apply_ssp(ssp, dir / "other.bin", [](const saturn::Progress&) {});
    } catch (const saturn::Error&) {
        threw = true;
    }
    check(threw, "applying to the wrong base image is rejected");
}

void test_size_mismatch_is_rejected() {
    TempDir dir;
    write_fixture_bin(dir / "orig.bin", {{"TEST.BIN", pattern(2048, 10)}});
    write_fixture_bin(dir / "mod.bin", {{"TEST.BIN", pattern(3000, 11)}});

    saturn::SspBuildOptions options;
    options.original_bin = dir / "orig.bin";
    options.modified_bin = dir / "mod.bin";
    options.output = dir / "patch.ssp";

    bool threw = false;
    try {
        saturn::build_ssp(options);
    } catch (const saturn::Error& error) {
        threw = std::string(error.what()).find("size mismatch") !=
                std::string::npos;
    }
    check(threw, "a size change is rejected");
}

void test_skips_files_missing_from_the_original() {
    TempDir dir;
    write_fixture_bin(dir / "orig.bin", {{"TEST.BIN", pattern(2048, 12)}});
    write_fixture_bin(dir / "mod.bin",
                      {{"TEST.BIN", pattern(2048, 13)}, {"NEW.BIN", pattern(900, 14)}});

    saturn::SspBuildOptions options;
    options.original_bin = dir / "orig.bin";
    options.modified_bin = dir / "mod.bin";
    options.output = dir / "patch.ssp";

    const saturn::SspBuildSummary summary = saturn::build_ssp(options);
    check(summary.changed == 1, "the shared file is patched");
    check(summary.skipped == 1, "the new file is skipped");
    check(read_archive(options.output).count("NEW.BIN._DFR") == 0,
          "no patch is written for the new file");
}

// A BSDIFF40 patch produced by the reference bsdiff (python-bsdiff4) for a
// deterministic 2048 byte file, so the applier is checked against an encoder
// this project did not write.
const std::uint8_t kReferencePatch[] = {
    0x42, 0x53, 0x44, 0x49, 0x46, 0x46, 0x34, 0x30, 0x2a, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x42, 0x5a, 0x68, 0x39,
    0x31, 0x41, 0x59, 0x26, 0x53, 0x59, 0x36, 0x32, 0xcd, 0x45, 0x00, 0x00,
    0x01, 0xe0, 0x00, 0x40, 0x40, 0x10, 0x00, 0x20, 0x00, 0x30, 0xcc, 0x0c,
    0xf5, 0x04, 0xcb, 0xc5, 0xdc, 0x91, 0x4e, 0x14, 0x24, 0x0d, 0x8c, 0xb3,
    0x51, 0x40, 0x42, 0x5a, 0x68, 0x39, 0x31, 0x41, 0x59, 0x26, 0x53, 0x59,
    0x34, 0x02, 0x71, 0x26, 0x00, 0x00, 0x00, 0x41, 0x7f, 0xc0, 0x00, 0x40,
    0x00, 0x10, 0x20, 0xc0, 0x81, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x81,
    0x02, 0x04, 0x08, 0x00, 0x08, 0x20, 0x00, 0x22, 0x35, 0x0d, 0x00, 0x64,
    0x1e, 0xa1, 0x4c, 0x26, 0x9a, 0x03, 0x4c, 0x45, 0x20, 0x2c, 0x91, 0x00,
    0x9d, 0x23, 0x5b, 0x5f, 0x19, 0xd3, 0x3e, 0xf9, 0xdf, 0x12, 0xe0, 0x7c,
    0x5d, 0xc9, 0x14, 0xe1, 0x42, 0x40, 0xd0, 0x09, 0xc4, 0x98, 0x42, 0x5a,
    0x68, 0x39, 0x17, 0x72, 0x45, 0x38, 0x50, 0x90, 0x00, 0x00, 0x00, 0x00,
};

void test_applies_reference_patch() {
    std::vector<std::uint8_t> old_payload(2048);
    for (std::size_t i = 0; i < old_payload.size(); ++i) {
        old_payload[i] = static_cast<std::uint8_t>((i * 7 + 3) & 0xFF);
    }
    std::vector<std::uint8_t> want = old_payload;
    for (std::size_t i = 100; i < 116; ++i) {
        want[i] = 0xAA;
    }

    const std::vector<std::uint8_t> patch(
        kReferencePatch, kReferencePatch + sizeof(kReferencePatch));
    const saturn::Bspatch40 patcher(patch);
    check(patcher.apply(old_payload) == want,
          "a patch from the reference bsdiff applies correctly");

    // The same round trip through a real .ssp archive.
    TempDir dir;
    write_fixture_bin(dir / "orig.bin", {{"TEST.BIN", old_payload}});
    write_fixture_bin(dir / "mod.bin", {{"TEST.BIN", want}});

    saturn::SspBuildOptions options;
    options.original_bin = dir / "orig.bin";
    options.modified_bin = dir / "mod.bin";
    options.output = dir / "patch.ssp";
    saturn::build_ssp(options);

    std::filesystem::copy_file(options.original_bin, dir / "target.bin");
    saturn::apply_ssp(saturn::load_ssp(options.output), dir / "target.bin",
                      [](const saturn::Progress&) {});
    check(read_all(dir / "target.bin") == read_all(dir / "mod.bin"),
          "the archive built from the same inputs round-trips");
}

}  // namespace

int main() {
    try {
        test_archive_structure();
        test_round_trip();
        test_apply_rejects_wrong_base();
        test_size_mismatch_is_rejected();
        test_skips_files_missing_from_the_original();
        test_applies_reference_patch();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: unexpected exception: " << error.what() << "\n";
        return 1;
    }

    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all .ssp builder checks passed\n";
    return 0;
}
