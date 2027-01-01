#pragma once

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)

#include <wormedit/core/result.h>

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace wormedit {

// Explicit POSIX saves publish beside the real file, even through a relative link.
struct posix_save_destination_t {
    std::filesystem::path path;
    std::optional<std::filesystem::perms> permissions{};

    // Apply the old mode only after validation, immediately before publication.
    [[nodiscard]] static auto apply_permissions(const std::filesystem::path& temporary,
                                                std::filesystem::perms mode)
        -> result_t<void, std::string>;

    [[nodiscard]] static auto from(const std::filesystem::path& destination)
        -> result_t<posix_save_destination_t, std::error_code> {
        namespace fs = std::filesystem;
        if (destination.empty() || !destination.has_filename())
            return std::unexpected(std::make_error_code(std::errc::invalid_argument));

        std::error_code error;
        auto status = fs::symlink_status(destination, error);
        if (status.type() == fs::file_type::not_found) {
            const auto parent = fs::canonical(destination.has_parent_path()
                                                  ? destination.parent_path() : fs::path{"."},
                                              error);
            if (error) return std::unexpected(error);
            return posix_save_destination_t{.path = parent / destination.filename()};
        }
        if (error) return std::unexpected(error);

        // A dangling link reaches this branch and canonical reports its missing target.
        auto path = fs::canonical(destination, error);
        if (error) return std::unexpected(error);
        status = fs::symlink_status(path, error);
        if (error) return std::unexpected(error);
        if (!fs::is_regular_file(status))
            return std::unexpected(std::make_error_code(std::errc::invalid_argument));
        return posix_save_destination_t{
            .path = std::move(path), .permissions = status.permissions() & fs::perms::all};
    }
};

} // namespace wormedit

#endif
