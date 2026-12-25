#include "sys/resources/bms_catalog_bindings.h"
#include <wormedit/core/bms_native_content.h>
#include <wormedit/core/bms_slot.h>
#include "core/text_util.h"
#include <wormedit/core/document_index.h>
#include "sys/resources/sound_list_view.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <unordered_map>
#include <utility>
#include <wormedit/core/natural_order.h>
#include <wormedit/core/resource_assignment.h>

namespace wormedit::sys {
namespace {
using wormedit::text_util::ascii_lowercase;

struct sound_resource_metadata_t {
    resource_reference_counts_t counts;
    std::unordered_map<std::uint64_t, std::string> paths;
    auto uses(resource_id_t id) const -> std::uint64_t {
        const auto found = counts.find(id.value);
        return found == counts.end() ? 0 : found->second;
    }
    auto path(asset_id_t id) const -> std::string_view {
        const auto found = paths.find(id.value);
        return found == paths.end() ? std::string_view{} : found->second;
    }
};
auto sound_resource_metadata(const song_document_t& document) -> sound_resource_metadata_t {
    sound_resource_metadata_t result{.counts = count_resource_references(document)};
    for (const auto& asset : document.audio_assets)
        result.paths.emplace(asset.id.value, describe_audio_source(asset));
    return result;
}
void append_keysound_metadata(keysound_list_view_t& list, const song_document_t& document,
                               const sound_resource_metadata_t& metadata) {
    std::unordered_map<std::uint64_t, asset_id_t> assets;
    for (const auto& resource : document.resources) assets.emplace(resource.id.value, resource.asset);
    const auto append = [&](keysound_row_t& row) {
        row.use_count = metadata.uses(row.resource);
        const auto asset = assets.find(row.resource.value);
        if (asset != assets.end()) row.source_path = metadata.path(asset->second);
    };
    for (auto& row : list.rows) append(row);
    for (auto& row : list.selected_rows) append(row);
}

// How often the charts play each resource. References that only protect a resource from deletion,
// such as a WAV declaration or the channel behind a BMSON event, are not plays.
auto count_plays(const song_document_t& document) -> resource_reference_counts_t {
    resource_reference_counts_t plays;
    for (const auto* chart : document.read_charts())
        for (const auto& [resource, count] : count_chart_resource_references(*chart)) plays[resource] += count;
    return plays;
}

auto joined(const std::vector<std::string>& tags) -> std::string {
    std::string text;
    for (const auto& tag : tags) {
        if (!text.empty()) text += ", ";
        text += tag;
    }
    return text;
}

auto has_matching_tag(const resource_entry_t& resource, std::string_view folded_search) -> bool {
    return std::ranges::any_of(resource.tags, [&](const auto& tag) {
        return ascii_lowercase(tag).find(folded_search) != std::string::npos;
    });
}

auto matches(const resource_entry_t& resource, const std::string& search, const std::string& tag)
    -> bool {
    if (!tag.empty() && std::ranges::none_of(resource.tags, [&](const auto& candidate) {
            return text_util::ascii_iequal(candidate, tag);
        }))
        return false;
    if (search.empty()) return true;
    return ascii_lowercase(resource.name).find(search) != std::string::npos ||
           has_matching_tag(resource, search);
}

} // namespace

auto effective_sound_kind(const resource_entry_t& resource) -> sound_kind_t {
    if (resource.sound_kind != sound_kind_t::unspecified) return resource.sound_kind;
    const auto has = [&](resource_role_t role) {
        return std::ranges::find(resource.roles, role) != resource.roles.end();
    };
    const bool long_form = has(resource_role_t::music) || has(resource_role_t::bgm);
    return long_form && !has(resource_role_t::sample) ? sound_kind_t::stem
                                                      : sound_kind_t::keysound;
}

auto sound_list_view_t::from(const song_document_t& document, const sound_list_request_t& request)
    -> sound_list_view_t {
    sound_list_view_t list;
    const auto search = ascii_lowercase(request.search);
    const auto tag = ascii_lowercase(request.tag);
    const auto counts = count_plays(document);
    std::vector<const resource_entry_t*> matched;
    for (const auto& resource : document.resources) {
        const auto* asset = document.find_audio_asset(resource.asset);
        if (!asset) continue;
        for (const auto& candidate : resource.tags) {
            const auto key = ascii_lowercase(candidate);
            if (std::ranges::none_of(list.all_tags,
                                     [&](const auto& known) { return text_util::ascii_iequal(known, key); }))
                list.all_tags.push_back(candidate);
        }
        if (matches(resource, search, tag)) matched.push_back(&resource);
    }
    std::ranges::sort(list.all_tags, [](const auto& left, const auto& right) {
        return text_util::ascii_iless(left, right);
    });
    list.total_matching = matched.size();
    list.first_row = std::min(request.first_row, matched.size());
    const auto last = std::min(matched.size(), list.first_row + request.row_limit);
    for (auto index = list.first_row; index < last; ++index) {
        const auto& resource = *matched[index];
        const auto* asset = document.find_audio_asset(resource.asset);
        const auto count = counts.find(resource.id.value);
        list.rows.push_back({.resource = resource.id,
                             .name = resource.name,
                             .source_path = describe_audio_source(*asset),
                             .kind = effective_sound_kind(resource),
                             .tag_count = static_cast<std::uint32_t>(resource.tags.size()),
                             .tags_text = joined(resource.tags),
                             .duration_frames = asset->stream.frame_count.value_or(0),
                             .sample_rate = asset->stream.sample_rate,
                             .use_count = count == counts.end() ? 0U : count->second,
                             .missing = resource.missing});
    }
    return list;
}

auto describe_audio_source(const audio_asset_t& asset) -> std::string {
    if (!asset.part) return asset.source_path.generic_string();
    return "Part of " + asset.part->file.generic_string() + ", exports as " + asset.source_path.filename().generic_string();
}

auto sound_list_cache_t::view_for(const song_document_t& document,
                                  const sound_list_request_t& request, std::uint64_t session_generation) -> const sound_list_view_t& {
    return projection_.get_or_build(key_t{document_stamp_t::from(document), request, session_generation}, [&] {
        return sound_list_view_t::from(document, request);
    });
}

auto sound_properties_view_t::from(const song_document_t& document, resource_id_t resource_id)
    -> sound_properties_view_t {
    const auto resource = std::ranges::find(document.resources, resource_id, &resource_entry_t::id);
    if (!resource_id || resource == document.resources.end()) return {};
    const auto* asset = document.find_audio_asset(resource->asset);
    if (!asset) return {};
    const auto counts = count_plays(document);
    const auto count = counts.find(resource->id.value);
    return {.valid = true,
            .resource = resource->id,
            .asset = asset->id,
            .name = resource->name,
            .source_path = describe_audio_source(*asset),
            .kind = effective_sound_kind(*resource),
            .tags = resource->tags,
            .duration_frames = asset->stream.frame_count.value_or(0),
            .sample_rate = asset->stream.sample_rate,
            .channels = asset->stream.channels,
            .use_count = count == counts.end() ? 0U : count->second,
            .missing = resource->missing};
}

namespace {

auto keysound_resource_less(const resource_entry_t& left, const resource_entry_t& right,
                            dock_sort_t sort, const bms_catalog_bindings_t& bindings) -> bool {
    if (sort == dock_sort_t::bms_id) {
        const auto left_slot = ascii_lowercase(bindings.wav_identifier(left));
        const auto right_slot = ascii_lowercase(bindings.wav_identifier(right));
        if (left_slot != right_slot) {
            if (left_slot.empty()) return false;
            if (right_slot.empty()) return true;
            return left_slot < right_slot;
        }
    } else if (left.name != right.name) {
        if (natural_name_less(left.name, right.name)) return true;
        if (natural_name_less(right.name, left.name)) return false;
    }
    return left.id.value < right.id.value;
}

auto is_placeable_keysound(const song_document_t& document, const resource_entry_t& resource,
                           const std::unordered_set<std::uint64_t>* audio_asset_ids = nullptr)
    -> bool {
    return std::ranges::find(resource.roles, resource_role_t::sample) != resource.roles.end() &&
           (audio_asset_ids ? audio_asset_ids->contains(resource.asset.value)
                            : document.find_audio_asset(resource.asset) != nullptr) &&
           effective_sound_kind(resource) != sound_kind_t::stem;
}

auto is_listed_sound(const song_document_t& document, const chart_document_t* chart,
                     const resource_entry_t& resource,
                     const std::unordered_set<std::uint64_t>* audio_asset_ids) -> bool {
    if (is_placeable_keysound(document, resource, audio_asset_ids)) return true;
    if (!chart || chart->source_family != format_family_t::bmson ||
        effective_sound_kind(resource) != sound_kind_t::stem) return false;
    return std::ranges::find(resource.roles, resource_role_t::bgm) != resource.roles.end() &&
           (audio_asset_ids ? audio_asset_ids->contains(resource.asset.value)
                            : document.find_audio_asset(resource.asset) != nullptr);
}

auto keysound_layer_mask(const chart_document_t& chart, const keysound_list_view_t& list,
                         resource_id_t resource) -> std::uint64_t {
    const auto entry = std::ranges::find(chart.sound_layer_defaults, resource,
                                         &sound_layer_default_t::resource);
    if (entry == chart.sound_layer_defaults.end()) return 0;
    std::uint64_t mask{};
    for (const auto id : entry->layers) {
        const auto layer = std::ranges::find(list.layers, id, &keysound_layer_t::id);
        if (layer != list.layers.end())
            mask |= std::uint64_t{1} << static_cast<unsigned>(layer - list.layers.begin());
    }
    return mask;
}

auto keysound_matches_request(const resource_entry_t& resource,
                              const chart_document_t* chart,
                              const keysound_list_request_t& request,
                              std::string_view folded_search, const bms_catalog_bindings_t& bindings) -> bool {
    if (!folded_search.empty() &&
        ascii_lowercase(resource.name).find(folded_search) == std::string::npos &&
        ascii_lowercase(bindings.wav_identifier(resource)).find(folded_search) == std::string::npos &&
        !has_matching_tag(resource, folded_search))
        return false;
    const auto group_id = resource.sound_group ? resource.sound_group->value : 0;
    if (request.group_filter_active) {
        const auto chosen = std::ranges::find(request.group_ids, sound_group_id_t{group_id});
        if ((group_id == 0 && !request.include_ungrouped) ||
            (group_id != 0 && chosen == request.group_ids.end()))
            return false;
    }
    if (request.layer_filter == keysound_layer_filter_kind_t::any) return true;
    if (!chart) return request.layer_filter == keysound_layer_filter_kind_t::no_layer;
    const auto defaults = std::ranges::find(chart->sound_layer_defaults, resource.id,
        &sound_layer_default_t::resource);
    const bool has_layers = defaults != chart->sound_layer_defaults.end() &&
                            !defaults->layers.empty();
    if (request.layer_filter == keysound_layer_filter_kind_t::no_layer) return !has_layers;
    return defaults != chart->sound_layer_defaults.end() &&
           std::ranges::find(defaults->layers, layer_id_t{request.layer_id}) !=
                              defaults->layers.end();
}

auto group_is_collapsed(const keysound_list_request_t& request, std::uint64_t group_id) -> bool {
    return group_id == 0 ? request.ungrouped_collapsed
                         : std::ranges::find(request.collapsed_group_ids, sound_group_id_t{group_id}) !=
                               request.collapsed_group_ids.end();
}

auto keysound_row_from_resource(const chart_document_t* chart,
                                const keysound_list_view_t& list,
                                const resource_entry_t& resource, const bms_catalog_bindings_t& bindings) -> keysound_row_t {
    return {.resource = resource.id,
            .slot = bindings.wav_identifier(resource),
            .name = resource.name.empty() ? "Resource " + std::to_string(resource.id.value)
                                          : resource.name,
            .missing = resource.missing,
            .layer_mask = chart ? keysound_layer_mask(*chart, list, resource.id) : 0,
            .sound_group_id = resource.sound_group ? resource.sound_group->value : 0,
            .is_exported = resource.is_exported};
}

auto note_conflicts(const note_t& note, const std::vector<layer_id_t>& defaults,
                   const keysound_list_view_t& list) -> std::uint64_t {
    const auto all = list.layers.size() == 64 ? ~std::uint64_t{0}
        : (std::uint64_t{1} << list.layers.size()) - 1;
    const auto contains_defaults = std::ranges::all_of(defaults, [&](auto id) {
        return std::ranges::find(note.semantic_layers, id) != note.semantic_layers.end();
    });
    if (!contains_defaults || note.semantic_layers.size() > defaults.size() + 1) return all;
    const auto same = note.semantic_layers.size() == defaults.size();
    std::uint64_t matching{};
    for (const auto id : note.semantic_layers) {
        if (!same && std::ranges::find(defaults, id) != defaults.end()) continue;
        const auto layer = std::ranges::find(list.layers, id, &keysound_layer_t::id);
        if (layer != list.layers.end())
            matching |= std::uint64_t{1} << (layer - list.layers.begin());
    }
    return all & ~matching;
}

void populate_note_conflicts(const chart_document_t& chart, keysound_list_view_t& list) {
    std::unordered_map<std::uint64_t, keysound_row_t*> rows;
    for (auto& row : list.rows) rows.emplace(row.resource.value, &row);
    for (auto& row : list.selected_rows) rows.emplace(row.resource.value, &row);
    std::unordered_map<std::uint64_t, keysound_selection_row_t*> selection_rows;
    for (auto& row : list.selection_rows)
        selection_rows.emplace(row.resource.value, &row);
    std::unordered_map<std::uint64_t, const std::vector<layer_id_t>*> defaults;
    for (const auto& entry : chart.sound_layer_defaults)
        defaults.emplace(entry.resource.value, &entry.layers);
    const std::vector<layer_id_t> empty;
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            if (!note.sound || note.semantic_layers.empty()) continue;
            const auto layers = defaults.find(note.sound->value);
            const auto conflicts = note_conflicts(
                note, layers == defaults.end() ? empty : *layers->second, list);
            if (const auto row = rows.find(note.sound->value); row != rows.end())
                row->second->note_layer_conflict_mask |= conflicts;
            if (const auto row = selection_rows.find(note.sound->value);
                row != selection_rows.end())
                row->second->note_layer_conflict_mask |= conflicts;
        }
    }
}

} // namespace

namespace {
auto assemble_legacy_keysounds(const song_document_t& document,
    const chart_document_t* chart, std::size_t maximum_rows, dock_sort_t sort,
    bool ids_available, const std::unordered_set<std::uint64_t>* audio_asset_ids)
    -> keysound_list_view_t {
    const auto bindings = bms_catalog_bindings_t(document, chart);
    keysound_list_view_t list;
    list.bms_capacity = bms_identifier_capacity(document, bms_resource_namespace_t::wav);
    if (chart) {
        for (const auto& layer : chart->semantic_layers) {
            if (list.layers.size() == keysound_layer_limit) break;
            list.layers.push_back(
                {.id = layer.id, .name = layer.name, .color = layer.color, .locked = layer.locked});
        }
    }
    std::vector<const resource_entry_t*> matching;
    for (const auto& resource : document.resources)
        if (is_listed_sound(document, chart, resource, audio_asset_ids)) matching.push_back(&resource);
    const auto effective_sort = ids_available ? sort : dock_sort_t::natural_name;
    std::ranges::sort(matching, [effective_sort, &bindings](const auto* left, const auto* right) {
        return keysound_resource_less(*left, *right, effective_sort, bindings);
    });
    list.total = matching.size();
    const auto count = std::min(maximum_rows, matching.size());
    list.truncated = count < matching.size();
    for (std::size_t index = 0; index < count; ++index) {
        const auto& resource = *matching[index];
        list.rows.push_back(
            {.resource = resource.id,
             .slot = bindings.wav_identifier(resource),
             .name = resource.name.empty() ? "Resource " + std::to_string(resource.id.value)
                                           : resource.name,
             .missing = resource.missing,
             .layer_mask = chart ? keysound_layer_mask(*chart, list, resource.id) : 0,
             .sound_group_id = resource.sound_group ? resource.sound_group->value : 0});
    }
    if (chart) populate_note_conflicts(*chart, list);
    append_keysound_metadata(list, document, sound_resource_metadata(document));
    return list;
}
} // namespace

auto keysound_list_view_t::from(const song_document_t& document, const chart_document_t* chart,
                           std::size_t maximum_rows, dock_sort_t sort,
                           bool ids_available) -> keysound_list_view_t {
    return assemble_legacy_keysounds(document, chart, maximum_rows, sort,
                                              ids_available, nullptr);
}

namespace {
struct keysound_section_projection_t {
    std::uint64_t id{};
    std::string name;
    std::vector<const resource_entry_t*> members;
    bool collapsed{};
};

auto section_requested(const keysound_list_request_t& request, std::uint64_t id) -> bool {
    return !request.group_filter_active ||
           std::ranges::find(request.group_ids, sound_group_id_t{id}) != request.group_ids.end();
}

void append_section_projection(keysound_list_view_t& list,
                               const keysound_section_projection_t& section,
                               std::size_t first, std::size_t last,
                               std::uint64_t primary_resource_id,
                               const chart_document_t* chart, const bms_catalog_bindings_t& bindings) {
    if (section.members.empty()) return;
    auto display_index = list.display_total++;
    if (display_index >= first && display_index < last)
        list.display_rows.push_back({.kind = keysound_list_view_t::display_row_t::kind_t::group_header,
            .group_id = section.id, .group_name = section.name,
            .group_sound_count = section.members.size(), .expanded = !section.collapsed});
    for (const auto* member : section.members) {
        list.advance_rows.push_back({.resource = member->id, .missing = member->missing, .group_id = section.id});
        if (section.collapsed) continue;
        if (member->id.value == primary_resource_id)
            list.primary_display_index = list.display_total;
        list.listed_resources.push_back(member->id);
        display_index = list.display_total++;
        if (display_index >= first && display_index < last) {
            // Sound rows carry their section's header so the list can pin it above them.
            list.display_rows.push_back({.kind = keysound_list_view_t::display_row_t::kind_t::sound,
                .group_id = section.id, .group_name = section.name,
                .group_sound_count = section.members.size(), .resource = member->id});
            list.rows.push_back(keysound_row_from_resource(chart, list, *member, bindings));
        }
    }
}

auto make_keysound_sections(const song_document_t& document,
                           const keysound_list_request_t& request,
                           std::unordered_map<std::uint64_t, std::size_t>& indices,
                           std::size_t& ungrouped_index)
    -> std::vector<keysound_section_projection_t> {
    std::vector<keysound_section_projection_t> sections;
    sections.reserve(document.sound_groups.size() + 1);
    for (const auto& group : document.sound_groups) {
        if (!section_requested(request, group.id.value)) continue;
        indices.emplace(group.id.value, sections.size());
        sections.push_back({.id = group.id.value, .name = group.name,
                            .collapsed = group_is_collapsed(request, group.id.value)});
    }
    ungrouped_index = sections.size();
    if (!request.group_filter_active || request.include_ungrouped)
        sections.push_back({.id = 0, .name = "Ungrouped",
                            .collapsed = request.ungrouped_collapsed});
    return sections;
}

auto collect_keysound_resources(const song_document_t& document,
                                const chart_document_t* chart,
                                const keysound_list_request_t& request,
                                std::string_view search, keysound_list_view_t& list,
                                std::vector<keysound_section_projection_t>& sections,
                                const std::unordered_map<std::uint64_t, std::size_t>& indices,
                                std::size_t ungrouped_index,
                                const std::unordered_set<std::uint64_t>* audio_asset_ids,
                                const sound_resource_metadata_t& metadata, const bms_catalog_bindings_t& bindings)
    -> document_id_index_t<resource_entry_t> {
    auto resources = document_id_index_t<resource_entry_t>::from({});
    for (const auto& resource : document.resources) {
        if (!is_listed_sound(document, chart, resource, audio_asset_ids)) continue;
        list.all_resources.push_back(resource.id);
        resources.add(resource);
        if (!matches_resource_use(request.use_filter, metadata.uses(resource.id), resource.missing)) continue;
        const auto row_search = ascii_lowercase(std::string{metadata.path(resource.asset)}).find(search) !=
            std::string::npos ? std::string_view{} : search;
        if (!keysound_matches_request(resource, chart, request, row_search, bindings)) continue;
        const auto group_id = resource.sound_group ? resource.sound_group->value : 0;
        const auto found = indices.find(group_id);
        if (group_id == 0) {
            if (ungrouped_index < sections.size())
                sections[ungrouped_index].members.push_back(&resource);
        } else if (found != indices.end()) {
            sections[found->second].members.push_back(&resource);
        }
    }
    return resources;
}

void sort_keysound_sections(std::vector<keysound_section_projection_t>& sections,
                            dock_sort_t sort, const bms_catalog_bindings_t& bindings) {
    for (auto& section : sections)
        std::ranges::sort(section.members, [&](const auto* left, const auto* right) {
            return keysound_resource_less(*left, *right, sort, bindings);
        });
    std::ranges::sort(sections, [](const auto& left, const auto& right) {
        if (left.id == 0) return false;
        if (right.id == 0) return true;
        if (natural_name_less(left.name, right.name)) return true;
        if (natural_name_less(right.name, left.name)) return false;
        return left.id < right.id;
    });
}

void append_selected_keysounds(keysound_list_view_t& list, const chart_document_t* chart,
                               const keysound_list_request_t& request,
                               const document_id_index_t<resource_entry_t>& resources, const bms_catalog_bindings_t& bindings) {
    for (const auto id : request.selected_resource_ids) {
        const auto* found = resources.find(resource_id_t{id});
        if (!found) continue;
        const auto row = keysound_row_from_resource(chart, list, *found, bindings);
        list.selection_rows.push_back({.resource = row.resource,
            .group_id = row.sound_group_id, .layer_mask = row.layer_mask,
            .slot = row.slot, .missing = row.missing});
        const auto visible = std::ranges::find(list.rows, row.resource,
                                                &keysound_row_t::resource) != list.rows.end();
        if (request.include_selected_metadata && !visible) list.selected_rows.push_back(row);
    }
}
} // namespace

namespace {
auto assemble_requested_keysounds(const song_document_t& document,
    const chart_document_t* chart, const keysound_list_request_t& request,
    const std::unordered_set<std::uint64_t>* audio_asset_ids) -> keysound_list_view_t {
    const auto bindings = bms_catalog_bindings_t(document, chart);
    keysound_list_view_t list;
    list.bms_capacity = bms_identifier_capacity(document, bms_resource_namespace_t::wav);
    if (chart) {
        for (const auto& layer : chart->semantic_layers) {
            if (list.layers.size() == keysound_layer_limit) break;
            list.layers.push_back(
                {.id = layer.id, .name = layer.name, .color = layer.color, .locked = layer.locked});
        }
        list.filter_layer_total = chart->semantic_layers.size();
        list.filter_layer_first = std::min(request.filter_layer_first,
                                           list.filter_layer_total);
        const auto choice_count = std::min(request.filter_layer_limit,
                                           list.filter_layer_total - list.filter_layer_first);
        list.filter_layers.reserve(choice_count);
        for (std::size_t index = 0; index < choice_count; ++index) {
            const auto& layer = chart->semantic_layers[list.filter_layer_first + index];
            list.filter_layers.push_back({.id = layer.id, .name = layer.name,
                .color = layer.color, .locked = layer.locked});
        }
        const auto selected = std::ranges::find(chart->semantic_layers,
            layer_id_t{request.layer_id}, &semantic_layer_t::id);
        if (request.layer_id != 0 && selected != chart->semantic_layers.end()) {
            list.selected_filter_layer_valid = true;
            list.selected_filter_layer_name = selected->name;
        }
    }
    std::unordered_map<std::uint64_t, std::size_t> section_indices;
    std::size_t ungrouped_index{};
    auto sections = make_keysound_sections(document, request, section_indices, ungrouped_index);
    const auto metadata = sound_resource_metadata(document);
    const auto resources_by_id = collect_keysound_resources(document, chart, request,
        ascii_lowercase(request.search), list, sections, section_indices, ungrouped_index, audio_asset_ids, metadata, bindings);
    list.total = list.all_resources.size();
    sort_keysound_sections(sections, request.ids_available ? request.sort
                                                          : dock_sort_t::natural_name, bindings);
    const auto first = request.first_row;
    const auto last = request.row_limit > std::numeric_limits<std::size_t>::max() - first
        ? std::numeric_limits<std::size_t>::max() : first + request.row_limit;
    for (const auto& section : sections)
        append_section_projection(list, section, first, last,
                                  request.primary_resource_id, chart, bindings);
    append_selected_keysounds(list, chart, request, resources_by_id, bindings);
    append_keysound_metadata(list, document, metadata);
    list.display_first_row = std::min(first, list.display_total);
    list.display_truncated = list.display_first_row != 0 ||
                             list.display_rows.size() < list.display_total;
    list.truncated = list.display_truncated;
    if (chart) populate_note_conflicts(*chart, list);
    return list;
}
} // namespace

auto keysound_list_view_t::from(const song_document_t& document, const chart_document_t* chart,
                           const keysound_list_request_t& request) -> keysound_list_view_t {
    return assemble_requested_keysounds(document, chart, request, nullptr);
}

void keysound_list_cache_t::bind_session(std::uint64_t generation) {
    if (session_generation_ == generation) return;
    session_generation_ = generation;
    asset_index_.invalidate();
    legacy_.invalidate();
    requested_.invalidate();
    sound_picker.reset();
}

auto keysound_list_cache_t::identity_t::from(const song_document_t& document,
                                            const chart_document_t* chart) -> identity_t {
    return {.project_id = document.id.value,
            .project_address = reinterpret_cast<std::uintptr_t>(&document),
            .revision = document.revision,
            .chart_id = chart ? chart->id.value : 0,
            .chart_address = reinterpret_cast<std::uintptr_t>(chart)};
}

auto keysound_list_cache_t::request_key_t::operator==(const request_query_t& query) const -> bool {
    const auto& request = query.request;
    return identity == query.identity && search == request.search && use_filter == request.use_filter &&
        std::ranges::equal(selected_resource_ids, request.selected_resource_ids) &&
        include_selected_metadata == request.include_selected_metadata &&
        std::ranges::equal(group_ids, request.group_ids) &&
        group_filter_active == request.group_filter_active &&
        include_ungrouped == request.include_ungrouped &&
        layer_filter == request.layer_filter && layer_id == request.layer_id &&
        std::ranges::equal(collapsed_group_ids, request.collapsed_group_ids) &&
        ungrouped_collapsed == request.ungrouped_collapsed &&
        first_row == request.first_row && row_limit == request.row_limit &&
        primary_resource_id == request.primary_resource_id &&
        filter_layer_first == request.filter_layer_first &&
        filter_layer_limit == request.filter_layer_limit && sort == request.sort &&
        ids_available == request.ids_available;
}

auto keysound_list_cache_t::request_key_t::from(const request_query_t& query) -> request_key_t {
    request_key_t key;
    key.assign(query);
    return key;
}

void keysound_list_cache_t::request_key_t::assign(const request_query_t& query) {
    const auto& request = query.request;
    identity = query.identity;
    search = request.search;
    use_filter = request.use_filter;
    selected_resource_ids.assign(request.selected_resource_ids.begin(), request.selected_resource_ids.end());
    include_selected_metadata = request.include_selected_metadata;
    group_ids.assign(request.group_ids.begin(), request.group_ids.end());
    group_filter_active = request.group_filter_active;
    include_ungrouped = request.include_ungrouped;
    layer_filter = request.layer_filter;
    layer_id = request.layer_id;
    collapsed_group_ids.assign(request.collapsed_group_ids.begin(), request.collapsed_group_ids.end());
    ungrouped_collapsed = request.ungrouped_collapsed;
    first_row = request.first_row;
    row_limit = request.row_limit;
    primary_resource_id = request.primary_resource_id;
    filter_layer_first = request.filter_layer_first;
    filter_layer_limit = request.filter_layer_limit;
    sort = request.sort;
    ids_available = request.ids_available;
}

void keysound_list_cache_t::build_asset_ids(const song_document_t& document,
    std::unordered_set<std::uint64_t>& ids) {
    ids.clear();
    ids.reserve(document.audio_assets.size());
    for (const auto& asset : document.audio_assets) ids.insert(asset.id.value);
}

auto keysound_list_cache_t::asset_ids_for(const song_document_t& document)
    -> const std::unordered_set<std::uint64_t>& {
    return asset_index_.get_or_build(identity_t::from(document, nullptr),
        std::bind_front(&keysound_list_cache_t::build_asset_ids, std::cref(document)));
}

auto keysound_list_view_t::from(keysound_list_cache_t& cache,
    const song_document_t& document, const chart_document_t* chart, std::size_t maximum_rows,
    dock_sort_t sort, bool ids_available) -> const keysound_list_view_t& {
    const keysound_list_cache_t::legacy_key_t key{
        .identity = keysound_list_cache_t::identity_t::from(document, chart),
        .maximum_rows = maximum_rows, .sort = sort, .ids_available = ids_available};
    return cache.legacy_.get_or_build(key,
        [&cache, &document, chart, maximum_rows, sort, ids_available] {
            const auto& asset_ids = cache.asset_ids_for(document);
            return assemble_legacy_keysounds(document, chart, maximum_rows, sort, ids_available,
                                             &asset_ids);
        });
}

auto keysound_list_view_t::from(keysound_list_cache_t& cache,
    const song_document_t& document, const chart_document_t* chart,
    const keysound_list_request_t& request) -> const keysound_list_view_t& {
    const keysound_list_cache_t::request_query_t query{
        keysound_list_cache_t::identity_t::from(document, chart), request};
    return cache.requested_.get_or_build(query, [&cache, &document, chart, &request] {
        const auto& asset_ids = cache.asset_ids_for(document);
        return assemble_requested_keysounds(document, chart, request, &asset_ids);
    });
}

namespace {
auto sound_slot_matches(const resource_entry_t* resource, bms_slot_t slot,
                        const sound_resource_metadata_t& metadata,
                        resource_use_filter_t filter, std::string_view query) -> bool {
    const auto uses = resource ? metadata.uses(resource->id) : 0;
    if (!matches_resource_use(filter, uses, resource && resource->missing)) return false;
    const auto path = resource ? metadata.path(resource->asset) : std::string_view{};
    const auto name = resource ? resource->name : "(empty)";
    return ascii_lowercase(slot.to_text()).find(query) != std::string::npos ||
        ascii_lowercase(name).find(query) != std::string::npos ||
        ascii_lowercase(path).find(query) != std::string::npos;
}
} // namespace

auto sound_slots_view_t::from(const song_document_t& document, const sound_slot_request_t& request,
                              const chart_document_t* chart) -> sound_slots_view_t {
    const auto bindings = bms_catalog_bindings_t(document, chart);
    std::array<const resource_entry_t*, bms_slot_count> owners{};
    for (const auto& resource : document.resources)
        for (const auto& identity : bindings.identities(resource))
            if (const auto number = bms_wav_slot_value(identity)) owners[*number] = &resource;
    const auto metadata = sound_resource_metadata(document);
    const auto query = ascii_lowercase(request.search);
    std::vector<bms_slot_t> matching;
    for (std::size_t number = 1; number < owners.size(); ++number) {
        const auto slot = *bms_slot_t::from(number);
        if (sound_slot_matches(owners[number], slot, metadata, request.use_filter, query))
            matching.push_back(slot);
    }
    sound_slots_view_t list;
    list.total_matching = matching.size();
    const auto selected = std::ranges::find(matching, request.selected_slot, &bms_slot_t::value);
    if (selected != matching.end())
        list.selected_row = static_cast<std::size_t>(selected - matching.begin());
    list.first_row = std::min(request.first_row, matching.size());
    const auto count = std::min({request.row_limit, std::size_t{128},
                                 matching.size() - list.first_row});
    for (std::size_t index = 0; index < count; ++index) {
        const auto slot = matching[list.first_row + index];
        const auto* resource = owners[slot.value()];
        const auto uses = resource ? metadata.uses(resource->id) : 0;
        list.rows.push_back({.number = static_cast<std::uint16_t>(slot.value()),
            .identifier = slot.to_text(), .resource = resource ? resource->id : resource_id_t{},
            .name = resource ? resource->name : "(empty)",
            .use_count = uses,
            .missing = resource && resource->missing,
            .placeable = resource && is_placeable_keysound(document, *resource),
            .source_path = resource ? std::string{metadata.path(resource->asset)} : std::string{}});
    }
    return list;
}

} // namespace wormedit::sys

namespace wormedit::sys {

namespace {
struct fallback_query_t {
    const song_document_t& document;
    const std::filesystem::path& base;
    std::uint64_t session_generation{};
};
struct fallback_key_t {
    const song_document_t* document_identity{};
    document_stamp_t stamp;
    std::filesystem::path base;
    std::uint64_t session_generation{};
    std::vector<resource_id_t> missing_resources;
    auto operator==(const fallback_key_t&) const -> bool = default;
    auto operator==(const fallback_query_t& query) const -> bool {
        auto missing = query.document.resources |
            std::views::filter([](const resource_entry_t& resource) { return resource.missing; }) |
            std::views::transform(&resource_entry_t::id);
        return document_identity == &query.document && stamp.is_current(query.document) &&
               base == query.base && session_generation == query.session_generation &&
               std::ranges::equal(missing_resources, missing);
    }
    static auto from(const fallback_query_t& query) -> fallback_key_t {
        fallback_key_t key;
        key.assign(query);
        return key;
    }
    void assign(const fallback_query_t& query) {
        document_identity = &query.document;
        stamp = document_stamp_t::from(query.document);
        base = query.base;
        session_generation = query.session_generation;
        missing_resources.clear();
        for (const auto& resource : query.document.resources)
            if (resource.missing) missing_resources.push_back(resource.id);
    }
};

void build_fallback_entries(const song_document_t& document, const std::filesystem::path& asset_base,
                            std::vector<keysound_fallback_t>& entries) {
    entries = std::vector<keysound_fallback_t>{};
    audio_directory_cache_t listings;
    for (const auto& resource : document.resources) {
        const auto* asset = document.find_audio_asset(resource.asset);
        if (!asset || !resource.missing) continue;
        auto result = resolve_audio_fallback(asset->file_path(), asset_base, &listings);
        if (result.outcome == audio_fallback_outcome_t::fallback ||
            result.outcome == audio_fallback_outcome_t::ambiguous) {
            keysound_fallback_t entry{.resource = resource.id, .result = std::move(result)};
            for (const auto& candidate : entry.result.candidates)
                entry.candidate_paths.push_back(candidate.generic_string());
            entries.push_back(std::move(entry));
        }
    }
}

} // namespace

auto build_keysound_fallbacks_view(const song_document_t& document,
                                const std::filesystem::path& asset_base, std::size_t limit,
                                std::uint64_t session_generation)
    -> std::span<const keysound_fallback_t> {
    static thread_local keyed_cache_t<fallback_key_t, std::vector<keysound_fallback_t>> cache;
    const auto& cached = cache.get_or_build(
        fallback_query_t{document, asset_base, session_generation},
        std::bind_front(build_fallback_entries, std::cref(document), std::cref(asset_base)));
    return std::span<const keysound_fallback_t>{cached}.first(std::min(limit, cached.size()));
}

} // namespace wormedit::sys
