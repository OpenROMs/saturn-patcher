#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace saturn {

// Native "open file" dialog. Extensions are given without the leading dot.
std::optional<std::filesystem::path> open_file_dialog(
    const std::string& title, const std::string& filter_name,
    const std::vector<std::string>& extensions);

// Whether the desktop currently asks for a dark colour scheme.
bool system_prefers_dark();

}  // namespace saturn
