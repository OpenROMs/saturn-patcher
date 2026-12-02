#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include "platform.hpp"
#include "saturn_patcher.hpp"

namespace {

enum class Theme { System, Light, Dark };
enum class FileStatus { Pending, SourceOk, Patched, Failed };

struct WorkerEvent {
    enum class Kind { Progress, Finished };
    Kind kind = Kind::Progress;
    saturn::Progress progress;
    std::optional<std::string> error;
};

bool ends_with(const std::string& text, const char* suffix) {
    const std::size_t len = std::strlen(suffix);
    return text.size() >= len &&
           text.compare(text.size() - len, len, suffix) == 0;
}

std::string path_label(const std::optional<std::filesystem::path>& path) {
    if (!path.has_value()) {
        return "(none)";
    }
    if (path->has_filename()) {
        return path->filename().string();
    }
    return path->string();
}

class App {
public:
    ~App() { join_worker(); }

    void handle_drop(const std::filesystem::path& path) {
        std::string lower = path.string();
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                       });
        if (ends_with(lower, ".ssp")) {
            load_ssp_from(path);
        } else if (ends_with(lower, ".bin") || ends_with(lower, ".iso") ||
                   ends_with(lower, ".img")) {
            set_bin(path);
        } else if (ends_with(lower, ".cue")) {
            error_ = "Drop the Track 1 .bin (not the .cue): " + path.string();
        } else {
            error_ = "Unsupported file: " + path.string();
        }
    }

    void draw() {
        apply_theme();
        drain_events();

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::Begin(
            "Saturn Patcher", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoBringToFrontOnFocus);

        draw_header();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextWrapped(
            "Drop the .ssp and the Track 1 .bin onto this window, or use the "
            "buttons below.");
        ImGui::Spacing();

        draw_pickers();
        ImGui::Separator();
        draw_patch_list();
        ImGui::Separator();
        draw_actions();
        ImGui::Separator();
        draw_log();

        ImGui::End();
    }

private:
    void apply_theme() {
        if (last_applied_theme_ == theme_) {
            return;
        }
        bool dark = true;
        switch (theme_) {
            case Theme::Light:
                dark = false;
                break;
            case Theme::Dark:
                dark = true;
                break;
            case Theme::System:
                dark = saturn::system_prefers_dark();
                break;
        }
        if (dark) {
            ImGui::StyleColorsDark();
        } else {
            ImGui::StyleColorsLight();
        }
        last_applied_theme_ = theme_;
    }

    void draw_header() {
        ImGui::SetWindowFontScale(1.35f);
        ImGui::TextUnformatted("Saturn Patcher");
        ImGui::SetWindowFontScale(1.0f);

        const float combo_width = 170.0f;
        const float offset = ImGui::GetWindowWidth() - combo_width -
                             ImGui::GetStyle().WindowPadding.x;
        ImGui::SameLine(offset > 0.0f ? offset : 0.0f);
        ImGui::SetNextItemWidth(combo_width);

        const char* preview = "Theme: System";
        if (theme_ == Theme::Light) {
            preview = "Theme: Light";
        } else if (theme_ == Theme::Dark) {
            preview = "Theme: Dark";
        }
        if (ImGui::BeginCombo("##theme", preview)) {
            if (ImGui::Selectable("System", theme_ == Theme::System)) {
                theme_ = Theme::System;
                last_applied_theme_.reset();
            }
            if (ImGui::Selectable("Light", theme_ == Theme::Light)) {
                theme_ = Theme::Light;
                last_applied_theme_.reset();
            }
            if (ImGui::Selectable("Dark", theme_ == Theme::Dark)) {
                theme_ = Theme::Dark;
                last_applied_theme_.reset();
            }
            ImGui::EndCombo();
        }
    }

    void draw_pickers() {
        if (ImGui::Button("Open .ssp...")) {
            if (auto picked = saturn::open_file_dialog(
                    "Open .ssp", "Sega Saturn Patcher", {"ssp"})) {
                load_ssp_from(*picked);
            }
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(path_label(ssp_path_).c_str());

        if (ImGui::Button("Open Track 1 .bin...")) {
            if (auto picked = saturn::open_file_dialog(
                    "Open Track 1 .bin", "BIN / ISO", {"bin", "iso", "img"})) {
                set_bin(*picked);
            }
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(path_label(bin_path_).c_str());
    }

    void draw_patch_list() {
        if (!ssp_.has_value()) {
            return;
        }
        if (ssp_->version.has_value()) {
            ImGui::Text("SSP version: %s", ssp_->version->c_str());
        }
        ImGui::Text("%zu file(s) to patch:", ssp_->patches.size());

        ImGui::BeginChild("files", ImVec2(0.0f, 200.0f), true);
        for (const saturn::SspPatch& patch : ssp_->patches) {
            FileStatus status = FileStatus::Pending;
            if (const auto found = file_status_.find(patch.filename);
                found != file_status_.end()) {
                status = found->second;
            }

            const char* icon = "o";
            ImVec4 color(0.5f, 0.5f, 0.5f, 1.0f);
            switch (status) {
                case FileStatus::Pending:
                    break;
                case FileStatus::SourceOk:
                    icon = "...";
                    color = ImVec4(1.0f, 1.0f, 0.0f, 1.0f);
                    break;
                case FileStatus::Patched:
                    icon = "\xE2\x9C\x94";
                    color = ImVec4(80.0f / 255.0f, 200.0f / 255.0f,
                                   120.0f / 255.0f, 1.0f);
                    break;
                case FileStatus::Failed:
                    icon = "\xE2\x9C\x98";
                    color = ImVec4(220.0f / 255.0f, 80.0f / 255.0f,
                                   80.0f / 255.0f, 1.0f);
                    break;
            }

            ImGui::TextColored(color, "%s", icon);
            ImGui::SameLine();
            ImGui::TextUnformatted(patch.filename.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("(src md5 %s)",
                                patch.expected_source_md5.substr(0, 8).c_str());
        }
        ImGui::EndChild();
    }

    void draw_actions() {
        const bool can_apply =
            ssp_.has_value() && bin_path_.has_value() && !patching_;
        ImGui::BeginDisabled(!can_apply);
        if (ImGui::Button("Apply Patch", ImVec2(140.0f, 28.0f))) {
            start_patching();
        }
        ImGui::EndDisabled();

        if (patching_) {
            ImGui::SameLine();
            static const char* kSpinner[] = {"|", "/", "-", "\\"};
            const int frame = static_cast<int>(ImGui::GetTime() * 8.0) % 4;
            ImGui::TextUnformatted(kSpinner[frame]);
            ImGui::SameLine();
            ImGui::TextUnformatted("Patching...");
        }

        if (error_.has_value()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(220.0f / 255.0f, 80.0f / 255.0f,
                                      80.0f / 255.0f, 1.0f),
                               "%s", error_->c_str());
        }
    }

    void draw_log() {
        ImGui::TextUnformatted("Log:");
        ImGui::BeginChild("log", ImVec2(0.0f, 0.0f), true);
        for (const std::string& line : log_) {
            ImGui::TextUnformatted(line.c_str());
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }

    void load_ssp_from(const std::filesystem::path& path) {
        try {
            saturn::Ssp loaded = saturn::load_ssp(path);
            file_status_.clear();
            for (const saturn::SspPatch& patch : loaded.patches) {
                file_status_[patch.filename] = FileStatus::Pending;
            }
            log_.push_back("Loaded " + path.string() + " (" +
                           std::to_string(loaded.patches.size()) + " files)");
            ssp_path_ = path;
            ssp_ = std::move(loaded);
            error_.reset();
        } catch (const std::exception& error) {
            error_ = std::string("Failed to load .ssp: ") + error.what();
        }
    }

    void set_bin(const std::filesystem::path& path) {
        log_.push_back("BIN: " + path.string());
        bin_path_ = path;
    }

    void start_patching() {
        if (!ssp_.has_value() || !bin_path_.has_value() || patching_) {
            return;
        }
        patching_ = true;
        error_.reset();
        for (auto& entry : file_status_) {
            entry.second = FileStatus::Pending;
        }
        log_.push_back("Applying patch to " + bin_path_->string());

        saturn::Ssp ssp = *ssp_;
        const std::filesystem::path bin = *bin_path_;
        worker_ = std::thread([this, ssp = std::move(ssp), bin]() {
            std::optional<std::string> failure;
            try {
                saturn::apply_ssp(
                    ssp, bin, [this](const saturn::Progress& progress) {
                        WorkerEvent event;
                        event.kind = WorkerEvent::Kind::Progress;
                        event.progress = progress;
                        std::lock_guard<std::mutex> lock(mutex_);
                        events_.push_back(std::move(event));
                    });
            } catch (const std::exception& error) {
                failure = error.what();
            }
            WorkerEvent event;
            event.kind = WorkerEvent::Kind::Finished;
            event.error = failure;
            std::lock_guard<std::mutex> lock(mutex_);
            events_.push_back(std::move(event));
        });
    }

    void drain_events() {
        std::deque<WorkerEvent> pending;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pending.swap(events_);
        }
        for (const WorkerEvent& event : pending) {
            if (event.kind == WorkerEvent::Kind::Progress) {
                handle_progress(event.progress);
            } else {
                patching_ = false;
                join_worker();
                if (event.error.has_value()) {
                    error_ = *event.error;
                    log_.push_back("ERROR: " + *event.error);
                    for (auto& entry : file_status_) {
                        if (entry.second != FileStatus::Patched) {
                            entry.second = FileStatus::Failed;
                        }
                    }
                } else {
                    log_.push_back("Done.");
                }
            }
        }
    }

    void handle_progress(const saturn::Progress& progress) {
        switch (progress.kind) {
            case saturn::ProgressKind::Start:
                log_.push_back("  " + progress.filename + " (LBA " +
                               std::to_string(progress.lba) + ", " +
                               std::to_string(progress.size) + " bytes)");
                break;
            case saturn::ProgressKind::SourceVerified:
                file_status_[progress.filename] = FileStatus::SourceOk;
                break;
            case saturn::ProgressKind::Patched:
                file_status_[progress.filename] = FileStatus::Patched;
                log_.push_back("  " + progress.filename + " \xE2\x86\x92 wrote " +
                               std::to_string(progress.bytes_written) + " bytes");
                break;
            case saturn::ProgressKind::Done:
                break;
        }
    }

    void join_worker() {
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    std::optional<std::filesystem::path> ssp_path_;
    std::optional<saturn::Ssp> ssp_;
    std::optional<std::filesystem::path> bin_path_;
    std::map<std::string, FileStatus> file_status_;
    std::vector<std::string> log_;
    bool patching_ = false;
    std::optional<std::string> error_;
    Theme theme_ = Theme::System;
    std::optional<Theme> last_applied_theme_;

    std::thread worker_;
    std::mutex mutex_;
    std::deque<WorkerEvent> events_;
};

void load_fonts() {
    ImGuiIO& io = ImGui::GetIO();
    const char* candidates[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
    };
    for (const char* candidate : candidates) {
        std::error_code error;
        if (!std::filesystem::exists(candidate, error)) {
            continue;
        }
        static const ImWchar extra_ranges[] = {
            0x2014, 0x2014,  // em dash
            0x2026, 0x2026,  // ellipsis
            0x2192, 0x2192,  // right arrow
            0x25CB, 0x25CB,  // white circle
            0x2714, 0x2714,  // check mark
            0x2718, 0x2718,  // ballot x
            0,
        };
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
        builder.AddRanges(extra_ranges);
        ImVector<ImWchar> ranges;
        builder.BuildRanges(&ranges);
        if (io.Fonts->AddFontFromFileTTF(candidate, 16.0f, nullptr,
                                         ranges.Data) != nullptr) {
            return;
        }
    }
    io.Fonts->AddFontDefault();
}

}  // namespace

int main(int, char**) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }

    const char* glsl_version = "#version 130";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_Window* window = SDL_CreateWindow(
        "Saturn Patcher", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 760,
        640, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (window == nullptr) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 520, 400);

    SDL_GLContext gl_context = SDL_GL_CreateContext(window);
    if (gl_context == nullptr) {
        SDL_Log("SDL_GL_CreateContext failed: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(window, gl_context);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    load_fonts();
    ImGui::StyleColorsDark();

    ImGui_ImplSDL2_InitForOpenGL(window, gl_context);
    ImGui_ImplOpenGL3_Init(glsl_version);

    App app;
    bool done = false;
    while (!done) {
        SDL_Event event;
        while (SDL_PollEvent(&event) != 0) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                done = true;
            }
            if (event.type == SDL_WINDOWEVENT &&
                event.window.event == SDL_WINDOWEVENT_CLOSE &&
                event.window.windowID == SDL_GetWindowID(window)) {
                done = true;
            }
            if (event.type == SDL_DROPFILE && event.drop.file != nullptr) {
                app.handle_drop(std::filesystem::path(event.drop.file));
                SDL_free(event.drop.file);
            }
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        app.draw();
        ImGui::Render();

        int width = 0;
        int height = 0;
        SDL_GL_GetDrawableSize(window, &width, &height);
        glViewport(0, 0, width, height);
        glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl_context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
