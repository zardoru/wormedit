#include "bmson_sound_channel_editor_internal.h"
#include "chart_object_ids.h"
#include "resource_assignment_internal.h"
#include "sound_event_staging.h"
#include <wormedit/core/sound_groups.h>
#include "text_util.h"
#include <wormedit/core/sound_import.h>
#include <wormedit/core/resource_assignment.h>

#include <algorithm>
#include <charconv>
#include <limits>
#include <string_view>
#include <unordered_set>

namespace wormedit {
namespace {


auto validate_batch(const bulk_sound_import_action_t& action, document_command_result_t& result)
    -> bool {
    if (action.entries.empty() || action.entries.size() > maximum_bulk_sound_import) {
        reject(result, diagnostic_code_t::invalid_id, "sound import needs between 1 and 1295 files");
        return false;
    }
    std::unordered_set<std::string> paths;
    for (const auto& entry : action.entries) {
        if (!paths.insert(entry.asset.source_path.lexically_normal().generic_string()).second) {
            reject(result, diagnostic_code_t::invalid_id, "sound import lists the same source file twice");
            return false;
        }
    }
    return true;
}

auto has_valid_groups(const bulk_sound_import_action_t& action, document_command_result_t& result) -> bool {
    auto grouped = std::vector<bool>(action.entries.size(), false);
    for (const auto& group : action.groups) {
        if (group.entry_indexes.empty()) {
            reject(result, diagnostic_code_t::invalid_id, "sound import group has no members");
            return false;
        }
        for (const auto index : group.entry_indexes) {
            if (index >= action.entries.size() || grouped[index]) {
                reject(result, diagnostic_code_t::invalid_id, "sound group import has an invalid or repeated member");
                return false;
            }
            grouped[index] = true;
        }
    }
    return true;
}

// The BMSON writer pairs a retained channel with its resource through the
// "sound_channel" identity and the "$.sound_channels[N]" event provenance, so a
// new stem takes the next unused N like an imported one.
auto next_channel_source_index(const song_document_t& document, const chart_document_t& chart)
    -> std::size_t {
    std::size_t next = chart.sound_channels.size();
    for (const auto& resource : document.resources) {
        for (const auto& identity : resource.target_identities) {
            if (identity.family != format_family_t::bmson || identity.namespace_name != "sound_channel")
                continue;
            std::size_t value{};
            const auto* end = identity.identifier.data() + identity.identifier.size();
            const auto parsed = std::from_chars(identity.identifier.data(), end, value);
            if (parsed.ec == std::errc{} && parsed.ptr == end) next = std::max(next, value + 1);
        }
    }
    return next;
}

// Adds an empty BMSON channel and its explicitly linked presentation lane.
auto append_stem(chart_document_t& chart, resource_entry_t& resource, std::size_t source_index,
                 id_ceiling_t<object_id_t>& ids, document_command_result_t& result) -> bool {
    if (ids.count > default_maximum_chart_objects - 2 ||
        ids.maximum > std::numeric_limits<std::uint64_t>::max() - 2) {
        reject(result, diagnostic_code_t::invalid_id, "chart cannot hold another stem (object IDs exhausted)");
        return false;
    }
    resource.target_identities.push_back(
        {format_family_t::bmson, std::to_string(source_index), "sound_channel"});
    const object_id_t channel_id{++ids.maximum};
    const object_id_t lane_id{++ids.maximum};
    ids.count += 2;
    std::size_t order = 0;
    for (const auto& lane : chart.bgm_source_lanes) order = std::max(order, lane.source_order + 1);
    chart.bgm_source_lanes.push_back({.id = lane_id, .name = resource.name,
                                      .source_order = order, .stem_channel = channel_id});
    chart.sound_channels.push_back(
        {.id = channel_id,
         .name = resource.name,
         .source_clip = {.id = clip_id_t{channel_id.value}, .source = resource.asset},
         .events = {}});
    return true;
}

auto stage_imported_resource_details(document_command_transaction_t& transaction,
    const bulk_sound_import_entry_t& entry, chart_id_t stem_chart, id_ceiling_t<object_id_t>& ids,
    document_command_result_t& result) -> attempt_t<document_edit_effect_t> {
    return transaction.stage([&](song_document_t& document) -> attempt_t<document_edit_effect_t> {
        auto& resource = document.resources.back();
        if (entry.kind == sound_kind_t::stem) {
            if (std::ranges::find(resource.roles, resource_role_t::bgm) == resource.roles.end()) resource.roles.push_back(resource_role_t::bgm);
            const auto* chart = document.find_chart(stem_chart);
            if (stem_chart && (!chart || !append_stem(*document.find_chart(stem_chart), resource,
                next_channel_source_index(document, *chart), ids, result))) return {.diagnostics = result.diagnostics};
        }
        return {.value = document_edit_effect_t{.changed = true}};
    });
}

auto import_entry(document_command_transaction_t& transaction,
    const bulk_sound_import_entry_t& entry, chart_id_t stem_chart,
    id_ceiling_t<object_id_t>& ids, std::optional<bms_program_target_key_t> selection,
    document_command_result_t& result) -> bool {
    auto asset = entry.asset;
    asset.role = resource_role_t::sample;
    asset.allocate_bms_identifier = false;
    const auto imported = stage_resource_asset_import(transaction, asset, selection);
    if (!imported.value || !imported.ok()) { result.diagnostics = imported.diagnostics; return false; }
    const auto resource_id = transaction.current_document().resources.back().id;
    const auto metadata = stage_resource_sound_metadata(transaction,
        {.resource = resource_id, .kind = entry.kind, .tags = entry.tags});
    if (!metadata.value || !metadata.ok()) { result.diagnostics = metadata.diagnostics; return false; }
    const auto staged = stage_imported_resource_details(transaction, entry, stem_chart, ids, result);
    if (!staged.value || !staged.ok()) { result.diagnostics = staged.diagnostics; return false; }
    return true;
}

auto trim_group_name(std::string text) -> std::string {
    return std::string(text_util::trim(text, text_util::ascii_whitespace));
}

auto validate_import_group_name(const song_document_t& song,
                                const bulk_sound_import_group_t& group,
                                const std::vector<std::string>& prior_names,
                                std::unordered_set<std::uint64_t>& existing_ids,
                                std::string& name, document_command_result_t& result) -> bool {
    name = trim_group_name(group.name);
    if (name.empty() || !text_util::is_valid_bounded_text(name, maximum_sound_group_name_bytes)) {
        reject(result, diagnostic_code_t::invalid_id, "sound group name must contain 1 to 64 bytes");
        return false;
    }
    if (group.existing_group && !existing_ids.insert(group.existing_group->value).second) {
        reject(result, diagnostic_code_t::invalid_id, "sound import refers to the same existing group more than once");
        return false;
    }
    if (group.existing_group && std::ranges::find(song.sound_groups, *group.existing_group,
                                                   &sound_group_t::id) == song.sound_groups.end()) {
        reject(result, diagnostic_code_t::invalid_id, "sound import refers to an unknown existing group");
        return false;
    }
    for (const auto& prior : prior_names) {
        if (text_util::ascii_iequal(prior, name)) {
            reject(result, diagnostic_code_t::invalid_id, "sound group name is already in use");
            return false;
        }
    }
    for (const auto& current : song.sound_groups) {
        if (group.existing_group == current.id) continue;
        if (text_util::ascii_iequal(current.name, name)) {
            reject(result, diagnostic_code_t::invalid_id, "sound group name is already in use");
            return false;
        }
    }
    return true;
}

auto validated_import_group_names(const song_document_t& song,
                                  const bulk_sound_import_action_t& action,
                                  document_command_result_t& result)
    -> std::optional<std::vector<std::string>> {
    auto names = std::vector<std::string>{};
    names.reserve(action.groups.size());
    auto existing_ids = std::unordered_set<std::uint64_t>{};
    for (const auto& group : action.groups) {
        auto name = std::string{};
        if (!validate_import_group_name(song, group, names, existing_ids, name, result))
            return std::nullopt;
        names.push_back(std::move(name));
    }
    return names;
}

auto next_sound_group_id(const song_document_t& song,
                         const bulk_sound_import_action_t& action,
                         document_command_result_t& result) -> std::optional<std::uint64_t> {
    const auto new_group_count = static_cast<std::uint64_t>(std::ranges::count_if(
        action.groups, [](const auto& group) { return !group.existing_group; }));
    if (new_group_count == 0) return std::uint64_t{1};
    const auto next = id_ceiling_t<sound_group_id_t>::from(song).next(
        static_cast<std::size_t>(new_group_count));
    if (!next) {
        reject(result, diagnostic_code_t::invalid_id, "sound group IDs are exhausted");
        return std::nullopt;
    }
    return next->value;
}

void apply_import_group_rows(song_document_t& song, const bulk_sound_import_action_t& action,
                             const std::vector<std::string>& names,
                             std::size_t first_imported_resource, std::uint64_t next_id) {
    for (std::size_t group_index = 0; group_index < action.groups.size(); ++group_index) {
        const auto& group = action.groups[group_index];
        const auto id = group.existing_group ? *group.existing_group : sound_group_id_t{next_id++};
        const auto existing = std::ranges::find(song.sound_groups, id, &sound_group_t::id);
        if (existing == song.sound_groups.end())
            song.sound_groups.push_back({.id = id, .name = names[group_index]});
        else
            existing->name = names[group_index];
        for (const auto entry_index : group.entry_indexes)
            song.resources[first_imported_resource + entry_index].sound_group = id;
    }
}

auto apply_import_groups(song_document_t& song, const bulk_sound_import_action_t& action,
                         std::size_t first_imported_resource,
                         document_command_result_t& result) -> bool {
    if (action.groups.empty()) return true;
    const auto names = validated_import_group_names(song, action, result);
    if (!names) return false;
    const auto next_id = next_sound_group_id(song, action, result);
    if (!next_id) return false;
    apply_import_group_rows(song, action, *names, first_imported_resource, *next_id);
    return true;
}

auto stage_imported_events(document_command_transaction_t& transaction,
    const bulk_sound_import_action_t& action, std::size_t first_resource)
    -> attempt_t<document_edit_effect_t> {
    const auto* chart = transaction.read_chart(action.chart);
    const bool is_bmson = chart && chart->source_family == format_family_t::bmson;
    if (action.bgm_events.empty() && is_bmson && action.sliced_sound) {
        // Draw needs an ordinary column for the slices.
        auto column = stage_bmson_slice_column(transaction, action.chart, *action.sliced_sound);
        return {.value = column.value ? std::optional{document_edit_effect_t{.changed = true}} : std::nullopt,
                .diagnostics = std::move(column.diagnostics)};
    }
    if (action.bgm_events.empty()) return {.value = document_edit_effect_t{}};
    std::vector<sound_event_t> events;
    for (const auto& event : action.bgm_events) {
        if (event.entry >= action.entries.size())
            return {.diagnostics = {error(diagnostic_code_t::invalid_id, "A BGM event plays no imported sound.")}};
        events.push_back({event.row, transaction.current_document().resources[first_resource + event.entry].id});
    }
    auto placed = stage_sound_events(transaction, {.chart = action.chart, .events = events, .preferred_lane = {},
        .replaced_events = action.replaced_events, .sliced_sound = action.sliced_sound, .label = "Import sounds"});
    if (!placed.value || !placed.ok()) return {.diagnostics = std::move(placed.diagnostics)};
    return {.value = document_edit_effect_t{.changed = true}};
}

// The BMSON chart that receives stems as channels; no chart when stems stay in the catalog.
struct stem_target_t {
    chart_id_t chart;
    id_ceiling_t<object_id_t> ids;
};

auto find_stem_target(const song_document_t& document, chart_id_t id) -> std::optional<stem_target_t> {
    if (!id) return stem_target_t{};
    const auto* chart = document.read_chart(id);
    if (!chart) return std::nullopt;
    if (chart->source_family != format_family_t::bmson) return stem_target_t{};
    return stem_target_t{.chart = id, .ids = id_ceiling_t<object_id_t>::from(*chart)};
}

} // namespace

auto apply_bulk_sound_import(document_history_t& history,
                             const bulk_sound_import_action_t& action)
    -> document_command_result_t {
    document_command_transaction_t transaction(history);
    auto staged = transaction.stage([&](song_document_t& document) -> attempt_t<document_edit_effect_t> {
        document_command_result_t result{.revision = document.revision};
        if (!validate_batch(action, result)) return {.diagnostics = std::move(result.diagnostics)};
        if (!has_valid_groups(action, result)) return {.diagnostics = std::move(result.diagnostics)};
        const auto first_resource = document.resources.size();
        auto stems = find_stem_target(document, action.chart);
        if (!stems) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "Sound import chart is unknown.")}};
        for (std::size_t index = 0; index < action.entries.size(); ++index)
            if (!import_entry(transaction, action.entries[index], stems->chart, stems->ids,
                history.bms_edit_target, result)) return {.diagnostics = std::move(result.diagnostics)};
        if (!apply_import_groups(document, action, first_resource, result)) return {.diagnostics = std::move(result.diagnostics)};
        if (auto placed = stage_imported_events(transaction, action, first_resource); !placed.value || !placed.ok())
            return {.diagnostics = std::move(placed.diagnostics)};
        return {.value = document_edit_effect_t{.changed = true,
            .command_label = action.groups.empty() ? "Import sounds" : "Import sounds and groups"}};
    });
    return transaction.finish_execution(std::move(staged));
}

} // namespace wormedit
