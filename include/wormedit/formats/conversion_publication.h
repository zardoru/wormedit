#pragma once

#include <wormedit/formats/conversion.h>
#include <wormedit/core/resource_file_copy.h>

#include <filesystem>
#include <functional>
#include <stop_token>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace wormedit {

struct conversion_publication_file_t {
    std::size_t output_index{};
    std::filesystem::path project_relative_path;
    auto operator==(const conversion_publication_file_t&) const -> bool = default;
};

struct conversion_publication_asset_t {
    asset_id_t asset;
    std::filesystem::path project_relative_path;
    auto operator==(const conversion_publication_asset_t&) const -> bool = default;
};

// Resolves the complete converted output set against one selected output group.
// This is a read-only preflight: it checks the already-staged asset files and
// destination paths, but it does not reserve names or publish chart bytes.
struct conversion_publication_plan_payload_t {
    [[nodiscard]] static auto from(const std::filesystem::path& project_directory,
        const output_group_t& group, const conversion_request_t& request,
        const conversion_result_t& converted,
        std::span<const project_asset_copy_request_t> pending_assets = {})
        -> result_t<conversion_publication_plan_payload_t, std::string>;
    std::vector<conversion_publication_file_t> files;
    std::vector<conversion_publication_asset_t> assets;
    std::vector<std::filesystem::path> generated_files;
    auto operator==(const conversion_publication_plan_payload_t&) const -> bool = default;
};
using staged_asset_discovery_outcome_t =
    result_t<std::vector<conversion_request_t::staged_asset_t>, std::string>;

// The folder that an export of `group` puts an asset into, relative to the charts.
[[nodiscard]] auto export_asset_folder(const song_document_t& song, const output_group_t& group,
                                       asset_id_t asset) -> std::filesystem::path;

// Rebuilds chart-relative asset mappings from byte-identical copies already
// present beside the output group. Reads resource and selected sound-channel assets; missing
// or changed source files reject rather than silently exporting stale copies.
[[nodiscard]] auto discover_staged_export_assets(const song_document_t& song,
                                                 const output_group_t& group,
                                                 const std::filesystem::path& project_directory,
                                                 std::stop_token stop = {})
    -> staged_asset_discovery_outcome_t;


// Plans copies for the same declared assets as discovery, excluding verified
// destination mappings. Publication performs the copies only in private staging.
[[nodiscard]] auto plan_pending_export_assets(const song_document_t& song,
    const output_group_t& group, const std::filesystem::path& project_directory,
    std::span<const conversion_request_t::staged_asset_t> mappings)
    -> result_t<std::vector<project_asset_copy_request_t>, std::string>;

// Charts of the target's format that an export leaves in its folder without writing them: earlier exports that
// were changed since, charts of targets that `groups` no longer has, and charts from elsewhere. Paths are
// project-relative. An unchanged earlier export of `group` is not listed, since publication removes it, and a
// target that exports only its chart into a song's folder has no leftovers.
[[nodiscard]] auto find_leftover_charts(const std::filesystem::path& project_directory, const output_group_t& group,
    const conversion_publication_plan_payload_t& plan, std::span<const output_group_t> groups)
    -> std::vector<std::filesystem::path>;

// Files that the export would write over although something else changed them since `group` last wrote them, such
// as osu!'s editor. Project-relative.
[[nodiscard]] auto find_changed_files(const std::filesystem::path& project_directory, const output_group_t& group,
    const conversion_publication_plan_payload_t& plan) -> std::vector<std::filesystem::path>;

enum class conversion_publication_stage_t {
    copy_existing,
    write_output,
    validate_staging,
    update_manifest,
    exchange_directory,
};

struct conversion_publication_options_t {
    std::stop_token stop;
    job_progress_t* progress{};
    // Copied only into private staging; source roots retain their original meaning.
    std::vector<project_asset_copy_request_t> pending_assets;
    // Project-relative charts from find_leftover_charts that the user chose to delete.
    std::vector<std::filesystem::path> deleted_charts;
    // Whether the user agreed to replace the files from find_changed_files. Without it they stop the publication.
    bool replaces_changed_files{};
    // The project's targets. An earlier file that may belong to another one with the same destination is kept.
    std::span<const output_group_t> groups;
    std::function<bool(conversion_publication_stage_t)> allow_stage;
    // Called only inside private atomic staging, after all destination preflight.
    std::function<std::optional<std::string>(const std::filesystem::path&)> stage_generated_files;
    // CLI directories may contain dots; default retains app file-path semantics.
    bool destination_is_directory{};
};

enum class conversion_publication_code_t {
    plan_rejected,
    invalid_request,
    cancelled,
    staging_failed,
    staged_output_incomplete,
    publish_failed,
    old_files_not_removed,
    parent_sync_failed,
};

// One publication failure or warning. Callers and tests assert the code; the message is the text
// shown to users.
struct conversion_publication_diagnostic_t {
    conversion_publication_code_t code{conversion_publication_code_t::staging_failed};
    std::string message;
    auto operator==(const conversion_publication_diagnostic_t&) const -> bool = default;
};

struct conversion_publication_diagnostics_t {
    std::vector<conversion_publication_diagnostic_t> errors;
    std::vector<conversion_publication_diagnostic_t> warnings;
    [[nodiscard]] auto has_errors() const -> bool { return !errors.empty(); }
    auto operator==(const conversion_publication_diagnostics_t&) const -> bool = default;
};
struct conversion_publication_payload_t {
    bool published{};
    std::size_t pruned_files{};
    auto operator==(const conversion_publication_payload_t&) const -> bool = default;
};
using conversion_publication_outcome_t = diagnosed_t<conversion_publication_payload_t, conversion_publication_diagnostics_t>;
// Replans at execution time, builds a complete sibling directory, then makes
// it visible in one rename/exchange. A bounded in-directory ownership manifest
// tracks generated chart names for safe stale-file pruning on later exports.
// Existing-directory exchange currently
// requires Linux renameat2 or macOS renameatx_np; unsupported platforms fail
// before changing the destination. The output group must have a non-root
// directory with an existing parent.
[[nodiscard]] auto create_conversion_group(const std::filesystem::path& project_directory,
                                                   const output_group_t& group,
                                                   const conversion_request_t& request,
                                                   const conversion_result_t& converted,
                                                   conversion_publication_options_t options = {})
    -> conversion_publication_outcome_t;

} // namespace wormedit
