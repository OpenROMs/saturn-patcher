#include <exception>
#include <filesystem>
#include <iostream>
#include <string>

#include "error.hpp"
#include "saturn_patcher.hpp"

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: " << argv[0] << " <patch.ssp> <track1.bin>\n";
        return 2;
    }

    try {
        const std::filesystem::path ssp_path(argv[1]);
        const std::filesystem::path bin_path(argv[2]);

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
        saturn::apply_ssp(ssp, bin_path, [](const saturn::Progress& event) {
            switch (event.kind) {
                case saturn::ProgressKind::Start:
                    std::cout << ">> " << event.filename << ": LBA " << event.lba
                              << ", " << event.size << " bytes\n";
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
        });
    } catch (const saturn::Error& error) {
        std::cerr << "Error: " << error.debug_string() << "\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
