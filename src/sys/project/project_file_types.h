#pragma once

#include "core/text_util.h"

#include <filesystem>
#include <string_view>

namespace wormedit::sys {

// A native file link shares the target's asset root, backup and journal family.
// Leave a missing primary intact so startup can still discover recovery artifacts.
[[nodiscard]] inline auto resolve_native_project_link(const std::filesystem::path& path)
    -> std::filesystem::path {
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    std::error_code error;
    if (std::filesystem::is_symlink(path, error)) {
        auto target = std::filesystem::canonical(path, error);
        if (!error) return target;
    }
#endif
    return path;
}

// The importer and startup/drop admission share the extension policy.
[[nodiscard]] inline auto is_native_project_extension(std::string_view extension) -> bool {
    return extension == ".wormedit";
}

[[nodiscard]] inline auto is_importable_chart_extension(std::string_view extension) -> bool {
    return extension == ".bms" || extension == ".bme" || extension == ".bml" ||
           extension == ".pms" || extension == ".bmson" || extension == ".sm" ||
           extension == ".ssc" || extension == ".osu";
}

[[nodiscard]] inline auto is_supported_project_file_extension(const std::filesystem::path& path)
    -> bool {
    const auto extension = text_util::lowercase_extension(path);
    return is_native_project_extension(extension) || is_importable_chart_extension(extension);
}

} // namespace wormedit::sys
