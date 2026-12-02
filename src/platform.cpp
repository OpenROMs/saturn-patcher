#include "platform.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#include <commdlg.h>
#elif defined(SATURN_HAVE_GTK3)
#include <gtk/gtk.h>
#endif

#if defined(__APPLE__)
namespace saturn {
std::optional<std::filesystem::path> open_file_dialog_macos(
    const std::string& title, const std::string& filter_name,
    const std::vector<std::string>& extensions);
bool system_prefers_dark_macos();
}  // namespace saturn
#endif

namespace saturn {
namespace {

#if !defined(_WIN32)
std::string run_command(const char* command) {
    std::string out;
    FILE* pipe = popen(command, "r");
    if (pipe == nullptr) {
        return out;
    }
    char buffer[256];
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        out += buffer;
    }
    pclose(pipe);
    return out;
}
#endif

#if defined(SATURN_HAVE_GTK3)
void ensure_gtk() {
    static const bool initialized =
        gtk_init_check(nullptr, nullptr) != FALSE;
    (void)initialized;
}
#endif

}  // namespace

std::optional<std::filesystem::path> open_file_dialog(
    const std::string& title, const std::string& filter_name,
    const std::vector<std::string>& extensions) {
#if defined(_WIN32)
    std::string patterns;
    for (const std::string& extension : extensions) {
        if (!patterns.empty()) {
            patterns += ";";
        }
        patterns += "*." + extension;
    }
    std::string filter;
    filter += filter_name + " (" + patterns + ")";
    filter.push_back('\0');
    filter += patterns;
    filter.push_back('\0');
    filter += "All files (*.*)";
    filter.push_back('\0');
    filter += "*.*";
    filter.push_back('\0');
    filter.push_back('\0');

    char filename[MAX_PATH] = {0};
    OPENFILENAMEA dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter = filter.data();
    dialog.lpstrFile = filename;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrTitle = title.c_str();
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&dialog) == TRUE) {
        return std::filesystem::path(filename);
    }
    return std::nullopt;
#elif defined(SATURN_HAVE_GTK3)
    ensure_gtk();

    GtkWidget* dialog = gtk_file_chooser_dialog_new(
        title.c_str(), nullptr, GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel",
        GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);

    GtkFileFilter* filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, filter_name.c_str());
    for (const std::string& extension : extensions) {
        const std::string pattern = "*." + extension;
        gtk_file_filter_add_pattern(filter, pattern.c_str());
    }
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);

    GtkFileFilter* all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all);

    std::optional<std::filesystem::path> result;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char* filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (filename != nullptr) {
            result = std::filesystem::path(filename);
            g_free(filename);
        }
    }
    gtk_widget_destroy(dialog);
    while (gtk_events_pending()) {
        gtk_main_iteration();
    }
    return result;
#elif defined(__APPLE__)
    return open_file_dialog_macos(title, filter_name, extensions);
#else
    std::string command =
        "zenity --file-selection --title=\"" + title + "\"";
    for (const std::string& extension : extensions) {
        command += " --file-filter=\"" + filter_name + " | *." + extension + "\"";
    }
    command += " 2>/dev/null";
    std::string output = run_command(command.c_str());
    while (!output.empty() &&
           (output.back() == '\n' || output.back() == '\r')) {
        output.pop_back();
    }
    if (output.empty()) {
        return std::nullopt;
    }
    return std::filesystem::path(output);
#endif
}

bool system_prefers_dark() {
#if defined(_WIN32)
    HKEY key = nullptr;
    if (RegOpenKeyExA(
            HKEY_CURRENT_USER,
            "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD value = 1;
        DWORD size = sizeof(value);
        DWORD type = 0;
        const LONG status =
            RegQueryValueExA(key, "AppsUseLightTheme", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&value), &size);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && type == REG_DWORD) {
            return value == 0;
        }
    }
    return true;
#elif defined(__APPLE__)
    return system_prefers_dark_macos();
#else
    const std::string scheme = run_command(
        "gsettings get org.gnome.desktop.interface color-scheme 2>/dev/null");
    if (scheme.find("dark") != std::string::npos) {
        return true;
    }
    if (scheme.find("light") != std::string::npos ||
        scheme.find("default") != std::string::npos) {
        return false;
    }

    const std::string gtk_theme = run_command(
        "gsettings get org.gnome.desktop.interface gtk-theme 2>/dev/null");
    if (gtk_theme.find("dark") != std::string::npos) {
        return true;
    }

    const char* env_theme = std::getenv("GTK_THEME");
    if (env_theme != nullptr && std::string(env_theme).find("dark") !=
                                    std::string::npos) {
        return true;
    }
    // Same fallback as the Rust original: dark unless light is reported.
    return true;
#endif
}

}  // namespace saturn
