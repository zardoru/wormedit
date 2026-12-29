#include "sys/project/osu_program.h"

#include "common/file_dialog.h"
#include "common/local_file_location.h"
#include "core/text_util.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>

#include <memory>
#include <string_view>
#include <system_error>
#include <utility>

namespace wormedit::sys {
namespace {
namespace fs = std::filesystem;

constexpr const char* flatpak_id = "sh.ppy.osu";

auto is_program(const fs::path& path) -> bool {
    std::error_code error;
    const auto status = fs::status(path, error);
    constexpr auto executable = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
    return !error && fs::is_regular_file(status) && (status.permissions() & executable) != fs::perms::none;
}

auto find_program(const osu_search_places_t& places, const char* name) -> std::optional<fs::path> {
    for (const auto& folder : places.program_folders)
        if (is_program(folder / name)) return folder / name;
    return std::nullopt;
}

struct environment_closer_t {
    void operator()(SDL_Environment* environment) const noexcept { SDL_DestroyEnvironment(environment); }
};
using environment_t = std::unique_ptr<SDL_Environment, environment_closer_t>;

// Wormedit's AppImage puts its own libraries first (packaging/linux/AppRun). osu! must not load those.
auto environment_for_osu() -> environment_t {
    environment_t environment{SDL_CreateEnvironment(true)};
    if (!environment) return environment;
    const auto value_of = [&](const char* name) {
        const auto* value = SDL_GetEnvironmentVariable(environment.get(), name);
        return std::string{value ? value : ""};
    };
    const auto own = value_of("APPDIR");
    if (own.empty()) return environment;
    SDL_UnsetEnvironmentVariable(environment.get(), "APPDIR");
    const auto libraries = value_of("LD_LIBRARY_PATH");
    const auto own_libraries = own + "/usr/lib";
    if (libraries == own_libraries)
        SDL_UnsetEnvironmentVariable(environment.get(), "LD_LIBRARY_PATH");
    else if (libraries.starts_with(own_libraries + ":"))
        SDL_SetEnvironmentVariable(environment.get(), "LD_LIBRARY_PATH",
                                   libraries.substr(own_libraries.size() + 1).c_str(), true);
    return environment;
}

#if defined(_WIN32) || defined(__APPLE__)
auto open_with_system(const fs::path& archive) -> bool {
#ifdef _WIN32
    // The shell takes the path itself, which spares it from decoding a file URL.
    return SDL_OpenURL(text_util::native_path_utf8(archive).c_str());
#else
    const auto location = local_file_location_t::from(archive, SDL_PATHTYPE_FILE);
    return location && location->open();
#endif
}
#endif
} // namespace

auto osu_search_places_t::from_environment() -> osu_search_places_t {
    osu_search_places_t places;
    const auto* path = SDL_getenv("PATH");
    for (std::string_view rest = path ? path : ""; !rest.empty();) {
        const auto end = rest.find(':');
        if (const auto folder = rest.substr(0, end); !folder.empty())
            places.program_folders.push_back(text_util::path_from_utf8(folder));
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
    }
    if (const auto* home = SDL_getenv("HOME"); home && *home)
        places.flatpak_folders.push_back(text_util::path_from_utf8(home) / ".local/share/flatpak");
    places.flatpak_folders.emplace_back("/var/lib/flatpak");
    return places;
}

auto osu_program_t::from_path(const std::string& path) -> osu_program_t {
#ifdef __APPLE__
    // An application bundle is a folder; `open` starts it, or passes the file to it when it runs already.
    std::error_code error;
    if (fs::is_directory(text_util::path_from_utf8(path), error))
        return {.arguments_before = {"/usr/bin/open", "-a", path}, .arguments_after = {}};
#endif
    return {.arguments_before = {path}, .arguments_after = {}};
}

auto osu_program_t::find_installed(const osu_search_places_t& places) -> std::optional<osu_program_t> {
    // The names that the Arch and Nix packages use.
    for (const auto* name : {"osu-lazer", "osu!"})
        if (const auto program = find_program(places, name)) return from_path(text_util::native_path_utf8(*program));
    const auto flatpak = find_program(places, "flatpak");
    if (!flatpak) return std::nullopt;
    for (const auto& folder : places.flatpak_folders) {
        std::error_code error;
        if (!fs::exists(folder / "exports/bin" / flatpak_id, error)) continue;
        // The sandbox cannot see the temporary folder; Flatpak passes on the files between the @@.
        return osu_program_t{
            .arguments_before = {text_util::native_path_utf8(*flatpak), "run", "--file-forwarding", flatpak_id, "@@"},
            .arguments_after = {"@@"}};
    }
    return std::nullopt;
}

auto osu_program_t::open(const fs::path& file) const -> result_t<void, std::string> {
    const auto name = text_util::native_path_utf8(file);
    std::vector<const char*> arguments;
    for (const auto& argument : arguments_before) arguments.push_back(argument.c_str());
    arguments.push_back(name.c_str());
    for (const auto& argument : arguments_after) arguments.push_back(argument.c_str());
    arguments.push_back(nullptr);
    const auto environment = environment_for_osu();
    const auto properties = SDL_CreateProperties();
    SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, arguments.data());
    SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment.get());
    auto* process = SDL_CreateProcessWithProperties(properties);
    std::string failure = process ? "" : SDL_GetError();
    SDL_DestroyProperties(properties);
    if (!process) return std::unexpected(std::move(failure));
    SDL_DestroyProcess(process);
    return {};
}

auto open_in_osu(const fs::path& archive, const std::string& path) -> result_t<void, std::string> {
#ifdef __EMSCRIPTEN__
    static_cast<void>(path);
    platform::download_browser_file(text_util::path_utf8(archive).c_str());
    return {};
#else
    if (!path.empty()) return osu_program_t::from_path(path).open(archive);
#if defined(_WIN32) || defined(__APPLE__)
    if (open_with_system(archive)) return {};
    return std::unexpected(std::string{SDL_GetError()});
#else
    const auto installed = osu_program_t::find_installed(osu_search_places_t::from_environment());
    if (!installed) return std::unexpected("No installed osu! was found. An AppImage has to be entered by its path.");
    return installed->open(archive);
#endif
#endif
}

} // namespace wormedit::sys
