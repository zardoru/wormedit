#include <wormedit/core/metadata_inheritance.h>
#include <wormedit/formats/conversion_publication.h>

#include <wormedit/core/resource_file_copy.h>
#include <wormedit/formats/osu_mania.h>
#include <wormedit/core/relative_path.h>

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <utility>

namespace wormedit {
namespace {

auto is_safe_existing_components(const std::filesystem::path& root,
                              const std::filesystem::path& relative, bool final_must_be_regular,
                              std::string& error_message) -> bool {
    namespace fs = std::filesystem;
    auto current = root;
    std::error_code error;
    const auto root_status = fs::symlink_status(current, error);
    if (error || fs::is_symlink(root_status) || !fs::is_directory(root_status)) {
        error_message = "Project directory is unavailable or is a symlink.";
        return false;
    }
    for (auto it = relative.begin(); it != relative.end(); ++it) {
        current /= *it;
        const auto status = fs::symlink_status(current, error);
        if (error == std::errc::no_such_file_or_directory) {
            error.clear();
            if (final_must_be_regular) {
                error_message = "Staged asset file is missing.";
                return false;
            }
            return true;
        }
        if (error || fs::is_symlink(status)) {
            error_message = "Output path contains an unreadable or symlink component.";
            return false;
        }
        if (std::next(it) == relative.end()) {
            if (!fs::is_regular_file(status)) {
                error_message = "Output path has an incompatible existing entry.";
                return false;
            }
        } else if (!fs::is_directory(status)) {
            error_message = "Output path contains a non-directory component.";
            return false;
        }
    }
    return true;
}

auto append_conversion_files(const std::filesystem::path& project_directory,
                            const output_group_t& group, const conversion_request_t& request,
                            const conversion_result_t& converted,
                            conversion_publication_plan_payload_t& plan,
                            std::set<std::filesystem::path>& destinations)
    -> std::optional<std::string> {
    namespace fs = std::filesystem;
    const bool file_path = group.destination_kind == output_destination_kind_t::file;
    const auto output_directory =
        file_path ? group.relative_output_path.parent_path() : group.relative_output_path;
    for (std::size_t index = 0; index < converted.outputs.size(); ++index) {
        const auto& output = converted.outputs[index];
        const fs::path suggested{output.suggested_filename};
        if (output.target != request.target || !output.reimport_validated ||
            !is_safe_relative_path(suggested) || suggested.has_parent_path() ||
            (output.chart && !group.charts.empty() &&
             std::ranges::find(group.charts, *output.chart) == group.charts.end())) {
            return "Converted output has an invalid target, chart, or filename.";
        }
        const auto relative = file_path ? group.relative_output_path : output_directory / suggested;
        std::string error;
        if (!is_safe_relative_path(relative) || !destinations.insert(relative).second ||
            !is_safe_existing_components(project_directory, relative, false, error)) {
            return error.empty() ? "Output filenames collide or are invalid." : error;
        }
        std::error_code fs_error;
        if (fs::exists(project_directory / relative, fs_error) && !request.overwrite) {
            return "Output file already exists and overwrite is disabled.";
        }
        if (fs_error) {
            return "Could not inspect output destination.";
        }
        plan.files.push_back({index, relative});
    }
    return std::nullopt;
}

auto append_generated_file(const std::filesystem::path& name,
    const std::filesystem::path& project_directory, const std::filesystem::path& directory,
    bool overwrite, conversion_publication_plan_payload_t& plan,
    std::set<std::filesystem::path>& destinations) -> std::optional<std::string> {
    const auto relative = directory / name;
    std::string error;
    if (!is_safe_relative_path(name) || name.has_parent_path() ||
        !destinations.insert(relative).second ||
        !is_safe_existing_components(project_directory, relative, false, error))
        return error.empty() ? "Generated asset filenames collide or are invalid." : error;
    std::error_code fs_error;
    if (std::filesystem::exists(project_directory / relative, fs_error) && !overwrite)
        return "Generated asset exists and overwrite is disabled.";
    if (fs_error) return "Could not inspect generated asset destination.";
    plan.generated_files.push_back(relative);
    return std::nullopt;
}

auto append_generated_files(const std::filesystem::path& project_directory,
    const output_group_t& group, const conversion_request_t& request,
    const conversion_result_t& converted, conversion_publication_plan_payload_t& plan,
    std::set<std::filesystem::path>& destinations) -> std::optional<std::string> {
    const auto directory = group.destination_kind == output_destination_kind_t::file
        ? group.relative_output_path.parent_path() : group.relative_output_path;
    for (const auto& slice_plan : converted.slice_plans)
        for (const auto& span : slice_plan.value.spans)
            if (auto failure = append_generated_file(span.filename, project_directory, directory,
                    request.overwrite, plan, destinations)) return failure;
    for (const auto& cut : converted.cut_audio_plans)
        if (auto failure = append_generated_file(cut.filename, project_directory, directory,
                request.overwrite, plan, destinations)) return failure;
    for (const auto& name : converted.silent_files)
        if (auto failure = append_generated_file(name, project_directory, directory,
                request.overwrite, plan, destinations)) return failure;
    for (const auto& copy : converted.asset_copies)
        if (auto failure = append_generated_file(copy.relative_path, project_directory, directory,
                request.overwrite, plan, destinations)) return failure;
    return std::nullopt;
}

auto is_export_folder(const std::filesystem::path& folder, format_family_t family) -> bool {
    return folder == default_project_asset_directory || folder == export_song_folder(family);
}

using pending_copies_t = result_t<std::vector<project_asset_copy_request_t>, std::string>;

// Names the copies, each in the folder that `folder_of` gives for it.
template <typename folder_of_t>
auto plan_copies_by_folder(std::span<const project_asset_copy_request_t> pending, const output_group_t& group,
                           const folder_of_t& folder_of, std::stop_token stop = {}) -> pending_copies_t {
    std::map<std::filesystem::path, std::vector<project_asset_copy_request_t>> folders;
    for (const auto& copy : pending) folders[folder_of(copy)].push_back(copy);
    std::vector<project_asset_copy_request_t> result;
    for (const auto& [folder, copies] : folders) {
        const auto directory = export_asset_directory(group.relative_output_path, group.destination_kind, folder);
        if (!directory) return std::unexpected("Export asset directory is invalid.");
        auto planned = plan_project_asset_copies(copies, *directory, stop);
        if (!planned) return std::unexpected(planned.error().message);
        result.insert(result.end(), std::make_move_iterator(planned->begin()), std::make_move_iterator(planned->end()));
    }
    return result;
}

// The copies with their names, checked against the paths that the converted charts use for them.
auto plan_staged_copies(const conversion_request_t& request, const output_group_t& group,
                        std::span<const project_asset_copy_request_t> pending) -> pending_copies_t {
    static constexpr auto mismatch = "Pending asset must have one matching staged mapping.";
    std::map<asset_id_t, std::filesystem::path> paths;
    for (const auto& staged : request.staged_assets)
        if (!paths.emplace(staged.asset, staged.relative_path).second) return std::unexpected(mismatch);
    std::set<asset_id_t> seen;
    for (const auto& copy : pending)
        if (!seen.insert(copy.asset).second || !paths.contains(copy.asset)) return std::unexpected(mismatch);
    const auto folder_of = [&](const auto& copy) { return paths.at(copy.asset).parent_path(); };
    auto planned = plan_copies_by_folder(pending, group, folder_of);
    if (!planned) return planned;
    for (const auto& copy : *planned)
        if (paths.at(copy.asset).filename() != copy.destination_filename()) return std::unexpected(mismatch);
    return planned;
}

auto append_staged_assets(const std::filesystem::path& project_directory,
                          const output_group_t& group, const conversion_request_t& request,
                          conversion_publication_plan_payload_t& plan,
                          std::set<std::filesystem::path>& destinations,
                          std::span<const project_asset_copy_request_t> pending_assets)
    -> std::optional<std::string> {
    namespace fs = std::filesystem;
    std::set<asset_id_t> asset_ids;
    std::set<fs::path> asset_destinations;
    const auto output_directory = group.destination_kind == output_destination_kind_t::file
                                      ? group.relative_output_path.parent_path()
                                      : group.relative_output_path;
    for (const auto& staged : request.staged_assets) {
        const bool pending = std::ranges::any_of(pending_assets, [&](const auto& copy) {
            return copy.asset == staged.asset;
        });
        const auto relative = output_directory / staged.relative_path;
        std::string error;
        if (!staged.asset || !asset_ids.insert(staged.asset).second ||
            !is_safe_relative_path(staged.relative_path) ||
            !is_export_folder(staged.relative_path.parent_path(), group.family) || !is_safe_relative_path(relative) ||
            destinations.contains(relative) ||
            !asset_destinations.insert(relative).second ||
            !is_safe_existing_components(project_directory, relative, !pending, error)) {
            return error.empty() ? "Staged asset path is invalid or missing." : error;
        }
        plan.assets.push_back({staged.asset, relative});
    }
    return std::nullopt;
}

// Conversion copies these beside the osu! chart, where osu! looks them up by name.
auto osu_skin_sample_asset_ids(const song_document_t& song, const output_group_t& group) -> std::set<asset_id_t> {
    std::set<asset_id_t> result;
    if (group.family != format_family_t::osu_mania) return result;
    for (const auto& found : build_osu_skin_sample_assets(song)) result.insert(found.asset);
    return result;
}

auto referenced_export_assets(const song_document_t& song, const output_group_t& group)
    -> result_t<std::set<asset_id_t>, std::string> {
    std::set<asset_id_t> referenced;
    const auto skin_samples = osu_skin_sample_asset_ids(song, group);
    for (const auto& resource : song.resources) {
        if (resource.asset && !skin_samples.contains(resource.asset)) referenced.insert(resource.asset);
    }
    for (const auto chart_id : group.charts) {
        const auto chart = song.read_chart(chart_id);
        if (chart == nullptr)
            return std::unexpected(std::string{"Output group refers to a missing chart."});
        const auto audio = metadata_audio_references_t::from(song, chart->metadata.overrides);
        if (!audio.ok()) return std::unexpected(audio.diagnostics.front().message);
        referenced.insert(audio.value.assets.begin(), audio.value.assets.end());
        for (const auto& channel : chart->sound_channels) {
            if (channel.source_clip.source) referenced.insert(channel.source_clip.source);
        }
    }
    return referenced;
}

// What the charts of `group` name as their song.
auto song_audio_assets(const song_document_t& song, const output_group_t& group) -> std::set<asset_id_t> {
    std::set<asset_id_t> result;
    for (const auto& resource : song.resources)
        if (resource.asset && resource.has_role(resource_role_t::music)) result.insert(resource.asset);
    for (const auto chart_id : group.charts) {
        const auto chart = song.read_chart(chart_id);
        if (chart == nullptr) continue;
        metadata_overrides_t music;
        music.value(inherited_metadata_field_t::music) = chart->metadata.overrides.value(inherited_metadata_field_t::music);
        const auto audio = metadata_audio_references_t::from(song, music);
        result.insert(audio.value.assets.begin(), audio.value.assets.end());
    }
    return result;
}

auto append_discovered_asset(const song_document_t& song, const output_group_t& group,
    const std::filesystem::path& project_directory, asset_id_t asset, const std::filesystem::path& folder,
    std::stop_token stop, std::vector<conversion_request_t::staged_asset_t>& mappings) -> result_t<void, std::string> {
    const auto audio = song.find_audio_asset(asset);
    const auto visual = std::ranges::find(song.visual_assets, asset, &visual_asset_t::id);
    if ((audio == nullptr) == (visual == song.visual_assets.end()))
        return std::unexpected(std::string{"A resource has no unique source asset."});
    const auto& source = audio != nullptr ? audio->source_path : visual->source_path;
    const auto inspected = inspect_export_asset_file({.project_directory = project_directory,
        .source_path = source, .relative_output_path = group.relative_output_path,
        .destination_kind = group.destination_kind, .asset = asset, .folder = folder}, stop);
    if (!inspected && inspected.error().code == failure_code_t::not_found) return {};
    if (!inspected)
        return std::unexpected(std::string{"Export asset #" + std::to_string(asset.value) + " (" + source.string() + "): " + inspected.error().message});
    const auto relative = export_asset_reference_path(
        group.relative_output_path, inspected->relative_path, group.destination_kind, folder);
    if (!relative)
        return std::unexpected(std::string{"Verified export asset has an invalid chart-relative path."});
    mappings.push_back({asset, *relative});
    return {};
}

auto folder_beside_charts(const std::set<asset_id_t>& song_audio, const output_group_t& group, asset_id_t asset)
    -> std::filesystem::path {
    return song_audio.contains(asset) ? export_song_folder(group.family)
                                      : std::filesystem::path{default_project_asset_directory};
}

} // namespace

auto export_asset_folder(const song_document_t& song, const output_group_t& group, asset_id_t asset)
    -> std::filesystem::path {
    return folder_beside_charts(song_audio_assets(song, group), group, asset);
}

auto discover_staged_export_assets(const song_document_t& song, const output_group_t& group,
    const std::filesystem::path& project_directory, std::stop_token stop) -> staged_asset_discovery_outcome_t {
    std::vector<conversion_request_t::staged_asset_t> mappings;
    if (group.family != format_family_t::bms && group.family != format_family_t::bmson &&
        group.family != format_family_t::osu_mania && group.family != format_family_t::stepmania)
        return mappings;
    if (!project_directory.is_absolute() ||
        !export_asset_directory(group.relative_output_path, group.destination_kind))
        return std::unexpected("Export asset directory is invalid.");
    auto referenced = referenced_export_assets(song, group);
    if (!referenced) return std::unexpected(std::move(referenced.error()));
    const auto song_audio = song_audio_assets(song, group);
    for (const auto asset : *referenced) {
        if (stop.stop_requested())
            return std::unexpected("Export asset discovery was cancelled.");
        auto appended = append_discovered_asset(song, group, project_directory, asset,
                                                folder_beside_charts(song_audio, group, asset), stop, mappings);
        if (!appended) return std::unexpected(std::move(appended.error()));
    }
    return mappings;
}

auto plan_pending_export_assets(const song_document_t& song, const output_group_t& group,
    const std::filesystem::path& project_directory,
    std::span<const conversion_request_t::staged_asset_t> mappings)
    -> result_t<std::vector<project_asset_copy_request_t>, std::string> {
    const auto referenced = referenced_export_assets(song, group);
    if (!referenced) return std::unexpected(referenced.error());
    std::vector<project_asset_copy_request_t> pending;
    for (const auto id : *referenced) {
        if (std::ranges::any_of(mappings, [id](const auto& mapping) { return mapping.asset == id; }))
            continue;
        const auto* audio = song.find_audio_asset(id);
        const auto visual = std::ranges::find(song.visual_assets, id, &visual_asset_t::id);
        if ((audio == nullptr) == (visual == song.visual_assets.end()))
            return std::unexpected("Export asset #" + std::to_string(id.value) + " has no unique source.");
        pending.push_back({.project_directory = project_directory,
            .source_path = audio ? audio->source_path : visual->source_path, .asset = id});
    }
    const auto song_audio = song_audio_assets(song, group);
    return plan_copies_by_folder(pending, group,
        [&](const auto& copy) { return folder_beside_charts(song_audio, group, copy.asset); });
}

auto conversion_publication_plan_payload_t::from(const std::filesystem::path& project_directory,
                                 const output_group_t& group, const conversion_request_t& request,
                                 const conversion_result_t& converted,
                                 std::span<const project_asset_copy_request_t> pending_assets)
    -> result_t<conversion_publication_plan_payload_t, std::string> {
    namespace fs = std::filesystem;
    conversion_publication_plan_payload_t plan{};
    if (!project_directory.is_absolute() || !is_safe_relative_path(group.relative_output_path) ||
        group.family != request.target || !converted || converted.outputs.empty()) {
        return std::unexpected("Project, output group, or conversion result is invalid.");
    }
    if (group.destination_kind == output_destination_kind_t::file && converted.outputs.size() != 1) {
        return std::unexpected("A single chart filename cannot hold multiple outputs.");
    }
    const auto planned_assets = plan_staged_copies(request, group, pending_assets);
    if (!planned_assets) return std::unexpected(planned_assets.error());
    std::set<fs::path> destinations;
    if (auto error = append_conversion_files(project_directory, group, request, converted, plan,
                                             destinations);
        error.has_value()) {
        return std::unexpected(std::move(*error));
    }
    if (auto error = append_generated_files(project_directory, group, request, converted, plan, destinations);
        error.has_value()) {
        return std::unexpected(std::move(*error));
    }
    if (auto error = append_staged_assets(project_directory, group, request, plan, destinations, *planned_assets);
        error.has_value()) {
        return std::unexpected(std::move(*error));
    }
    return plan;
}

} // namespace wormedit
