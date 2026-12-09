#include "ssp_builder.hpp"

#include <zip.h>

#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "bsdiff_encode.hpp"
#include "error.hpp"
#include "iso9660.hpp"
#include "md5.hpp"

namespace saturn {
namespace {

struct ZipCloser {
    void operator()(zip_t* archive) const { zip_close(archive); }
};
using ZipPtr = std::unique_ptr<zip_t, ZipCloser>;

std::string zip_error_message(zip_t* archive) {
    return zip_strerror(archive);
}

// libzip keeps the pointer it is given (freep = 0), so the buffers are owned by
// the caller until the archive is closed.
void add_entry(zip_t* archive, const std::string& name,
               const std::vector<std::uint8_t>& data) {
    zip_source_t* source =
        zip_source_buffer(archive, data.data(), data.size(), 0);
    if (source == nullptr) {
        throw Error("adding " + name + " to the archive: " +
                    zip_error_message(archive));
    }
    if (zip_file_add(archive, name.c_str(), source,
                     ZIP_FL_OVERWRITE | ZIP_FL_ENC_UTF_8) < 0) {
        zip_source_free(source);
        throw Error("adding " + name + " to the archive: " +
                    zip_error_message(archive));
    }
}

std::vector<std::uint8_t> to_bytes(const std::string& text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

}  // namespace

SspBuildSummary build_ssp(const SspBuildOptions& options,
                          const SspBuildLog& on_log) {
    const auto log = [&on_log](const std::string& message) {
        if (on_log) {
            on_log(message);
        }
    };

    IsoReader original(options.original_bin);
    const std::map<std::string, DirEntry> original_entries = original.root_dir();
    IsoReader modified(options.modified_bin);
    const std::map<std::string, DirEntry> modified_entries = modified.root_dir();

    if (modified_entries.empty()) {
        throw Error("no files found in the ISO9660 root directory of " +
                    options.modified_bin.string());
    }

    SspBuildSummary summary;
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> patches;
    std::vector<std::string> md5_lines;

    for (const auto& [name, mod_entry] : modified_entries) {
        const auto original_it = original_entries.find(name);
        if (original_it == original_entries.end()) {
            log("warning: " + name +
                " is present in the modified BIN but missing in the "
                "original; skipping");
            ++summary.skipped;
            continue;
        }
        const DirEntry& orig_entry = original_it->second;

        const std::vector<std::uint8_t> orig_bytes =
            original.read_file(orig_entry.lba,
                               static_cast<std::size_t>(orig_entry.size));
        const std::vector<std::uint8_t> mod_bytes =
            modified.read_file(mod_entry.lba,
                               static_cast<std::size_t>(mod_entry.size));

        if (orig_bytes == mod_bytes) {
            continue;
        }
        if (orig_bytes.size() != mod_bytes.size()) {
            throw Error("file " + name + " size mismatch (original " +
                        std::to_string(orig_bytes.size()) + " != modified " +
                        std::to_string(mod_bytes.size()) +
                        "); .ssp only supports same-size file replacements");
        }

        log("encoding bsdiff diff for " + name + " (" +
            std::to_string(orig_bytes.size()) + " bytes)");
        md5_lines.push_back(name + ": " +
                            to_uppercase(md5_hex(orig_bytes.data(),
                                                 orig_bytes.size())));
        patches.emplace_back(name,
                             bsdiff40_encode(orig_bytes, mod_bytes));
        ++summary.changed;
    }

    log("packaging .ssp archive with " + std::to_string(summary.changed) +
        " patch entries");

    const std::filesystem::path parent = options.output.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            throw Error("creating " + parent.string(), {ec.message()});
        }
    }

    std::string changes;
    for (std::size_t i = 0; i < md5_lines.size(); ++i) {
        if (i != 0) {
            changes += '\n';
        }
        changes += md5_lines[i];
    }
    changes += '\n';

    // libzip holds these buffers until zip_close(), so they outlive add_entry.
    std::vector<std::unique_ptr<std::vector<std::uint8_t>>> owned;
    owned.reserve(patches.size() + 2);
    for (const auto& [name, patch] : patches) {
        owned.push_back(
            std::make_unique<std::vector<std::uint8_t>>(std::move(patch)));
    }
    owned.push_back(std::make_unique<std::vector<std::uint8_t>>(to_bytes(changes)));
    owned.push_back(std::make_unique<std::vector<std::uint8_t>>(
        to_bytes(options.version + "\n")));

    int error = 0;
    ZipPtr archive(zip_open(options.output.string().c_str(),
                            ZIP_CREATE | ZIP_TRUNCATE, &error));
    if (!archive) {
        zip_error_t zip_error;
        zip_error_init_with_code(&zip_error, error);
        const std::string cause = zip_error_strerror(&zip_error);
        zip_error_fini(&zip_error);
        throw Error("creating " + options.output.string(), {cause});
    }

    std::size_t next = 0;
    for (const auto& [name, patch] : patches) {
        add_entry(archive.get(), name + "._DFR", *owned[next]);
        ++next;
    }
    add_entry(archive.get(), "changes.md5", *owned[next]);
    ++next;
    add_entry(archive.get(), "version.txt", *owned[next]);

    if (zip_close(archive.release()) != 0) {
        throw Error("writing " + options.output.string());
    }

    log("done: " + std::to_string(summary.changed) + " file(s) patched, " +
        std::to_string(summary.skipped) + " skipped");
    return summary;
}

}  // namespace saturn
