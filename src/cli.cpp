#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "error.hpp"
#include "saturn_patcher.hpp"
#include "ssp_builder.hpp"

namespace {

constexpr const char* kUsage =
    "usage:\n"
    "  saturn-patcher <patch.ssp> <track1.bin>            apply a patch\n"
    "  saturn-patcher apply <patch.ssp> <track1.bin>      apply a patch\n"
    "  saturn-patcher build <original.bin> <modified.bin> <out.ssp>"
    " [--version <v>]\n"
    "                                                    build a patch\n";

void print_apply_progress(const saturn::Progress& event) {
    switch (event.kind) {
        case saturn::ProgressKind::Start:
            std::cout << ">> " << event.filename << ": LBA " << event.lba << ", "
                      << event.size << " bytes\n";
            break;
        case saturn::ProgressKind::SourceVerified:
            std::cout << "   source md5 ok\n";
            break;
        case saturn::ProgressKind::Patched:
            std::cout << "   wrote " << event.bytes_written
                      << " bytes back, EDC/ECC regenerated\n";
            break;
        case saturn::ProgressKind::Done:
            std::cout << ">> done.\n";
            break;
    }
}

int run_apply(const std::filesystem::path& ssp_path,
              const std::filesystem::path& bin_path) {
    std::cout << ">> reading " << ssp_path.string() << "\n";
    const saturn::Ssp ssp = saturn::load_ssp(ssp_path);
    if (ssp.version.has_value()) {
        std::cout << "   ssp version: " << *ssp.version << "\n";
    }
    std::cout << "   " << ssp.patches.size() << " file(s) to patch:\n";
    for (const saturn::SspPatch& patch : ssp.patches) {
        std::cout << "     - " << patch.filename << " (md5 "
                  << patch.expected_source_md5 << ")\n";
    }

    std::cout << ">> applying to " << bin_path.string() << "\n";
    saturn::apply_ssp(ssp, bin_path, print_apply_progress);
    return 0;
}

int run_build(const std::filesystem::path& original,
              const std::filesystem::path& modified,
              const std::filesystem::path& output, const std::string& version) {
    saturn::SspBuildOptions options;
    options.original_bin = original;
    options.modified_bin = modified;
    options.output = output;
    options.version = version;

    std::cout << ">> comparing " << original.string() << " and "
              << modified.string() << "\n";
    const saturn::SspBuildSummary summary = saturn::build_ssp(
        options, [](const std::string& message) {
            std::cout << "   " << message << "\n";
        });
    std::cout << ">> wrote " << output.string() << " (" << summary.changed
              << " changed file(s), " << summary.skipped << " skipped)\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty()) {
        std::cerr << kUsage;
        return 2;
    }

    try {
        if (args[0] == "-h" || args[0] == "--help") {
            std::cout << kUsage;
            return 0;
        }

        if (args[0] == "build") {
            std::vector<std::string> positional;
            std::string version = "1.0.0";
            for (std::size_t i = 1; i < args.size(); ++i) {
                if (args[i] == "--version" && i + 1 < args.size()) {
                    version = args[++i];
                } else if (args[i].rfind("--version=", 0) == 0) {
                    version = args[i].substr(std::string("--version=").size());
                } else {
                    positional.push_back(args[i]);
                }
            }
            if (positional.size() != 3) {
                std::cerr << kUsage;
                return 2;
            }
            return run_build(positional[0], positional[1], positional[2],
                             version);
        }

        if (args[0] == "apply") {
            if (args.size() != 3) {
                std::cerr << kUsage;
                return 2;
            }
            return run_apply(args[1], args[2]);
        }

        // Legacy two-argument form, still used by the OpenROM extension.
        if (args.size() == 2) {
            return run_apply(args[0], args[1]);
        }

        std::cerr << kUsage;
        return 2;
    } catch (const saturn::Error& error) {
        std::cerr << "Error: " << error.debug_string() << "\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n";
        return 1;
    }
}
