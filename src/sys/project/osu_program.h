#pragma once

#include <wormedit/core/result.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace wormedit::sys {

// Where Linux systems keep an installed osu!.
struct osu_search_places_t {
    [[nodiscard]] static auto from_environment() -> osu_search_places_t;

    std::vector<std::filesystem::path> program_folders;
    std::vector<std::filesystem::path> flatpak_folders;
};

// A command that opens a file in osu!.
struct osu_program_t {
    // What the user entered: a program, a wrapper, an AppImage, or an application bundle on macOS.
    [[nodiscard]] static auto from_path(const std::string& path) -> osu_program_t;
    // The osu! of a package or Flatpak. An AppImage may lie anywhere, so the user has to name it.
    [[nodiscard]] static auto find_installed(const osu_search_places_t& places) -> std::optional<osu_program_t>;

    [[nodiscard]] auto open(const std::filesystem::path& file) const -> result_t<void, std::string>;

    // The file goes between the two.
    std::vector<std::string> arguments_before;
    std::vector<std::string> arguments_after;
};

// Hands an archive to osu!: to `path`, or without one to the installed osu!. Windows and macOS know that one
// as the program for .osz files. On Linux that may be an archive manager, so it is looked for instead.
[[nodiscard]] auto open_in_osu(const std::filesystem::path& archive, const std::string& path)
    -> result_t<void, std::string>;

} // namespace wormedit::sys
