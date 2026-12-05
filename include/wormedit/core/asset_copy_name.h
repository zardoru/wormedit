#pragma once

#include <wormedit/core/id.h>

#include <filesystem>
#include <string>

namespace wormedit {

// The collision fallback name of an imported asset copy, "<asset id>-<source filename>". The
// copy planner (resource_file_copy) writes this name when the source basename is taken, and
// import previews show it, so both read it from here.
[[nodiscard]] inline auto make_asset_copy_fallback_filename(asset_id_t asset,
                                                            const std::filesystem::path& source)
    -> std::filesystem::path {
    return std::filesystem::path{std::to_string(asset.value) + "-" +
                                 source.filename().string()};
}

} // namespace wormedit
