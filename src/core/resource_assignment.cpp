#include <wormedit/core/bms_native_content.h>
#include <wormedit/core/bms_slot.h>
#include <wormedit/core/bms_program_edit.h>
#include "chart_object_ids.h"
#include "bms_native_content_internal.h"
#include "bms_program_sounds.h"
#include "resource_assignment_internal.h"
#include "resource_asset_relinks.h"
#include "text_util.h"
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/natural_order.h>
#include <wormedit/core/relative_path.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/semantic_layer_editor.h>
#include <wormedit/core/snap.h>
#include <wormedit/core/virtual_canvas.h>

#include <algorithm>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace wormedit {
namespace {

auto has_role(const resource_entry_t& resource, resource_role_t role) -> bool;

// Shared by the BGA and BGM strokes. `stroke` is "BGA" or "BGM" and prefixes each diagnostic.
constexpr std::size_t max_stroke_targets = 50'000;

auto reject_over_stroke_cap(std::string_view stroke, std::size_t target_count,
                            document_command_result_t& result) -> bool {
    if (target_count <= max_stroke_targets) return false;
    reject(result, diagnostic_code_t::invalid_resolution,
           std::string{stroke} + " stroke exceeds the per-gesture target cap");
    return true;
}

// Admits a stroke's chart: the per-gesture cap first, then the chart the stroke names.
auto admit_stroke_chart(const song_document_t& source, chart_id_t chart_id, std::size_t target_count,
                        std::string_view stroke, document_command_result_t& result)
    -> const chart_document_t* {
    if (reject_over_stroke_cap(stroke, target_count, result)) return nullptr;
    const auto* chart = source.read_chart(chart_id);
    if (!chart_id || chart == nullptr) {
        reject(result, diagnostic_code_t::invalid_id, std::string{stroke} + " stroke chart is missing");
        return nullptr;
    }
    return chart;
}

// The projection a scoped BMS program resolves its resources through; empty for a plain chart.
auto read_owner_projection(const bms_program_document_t* owner, std::optional<branch_id_t> authoring_chart = {})
    -> std::shared_ptr<const bms_program_projection_attempt_t> {
    return owner ? owner->read_current_projection(authoring_chart) : std::make_shared<const bms_program_projection_attempt_t>();
}

// The first of `count` consecutive object IDs a stroke adds to `chart`, or a rejection when the chart
// has no room for them.
auto reserve_stroke_object_ids(const chart_document_t& chart, std::size_t count, std::string_view stroke,
                               document_command_result_t& result) -> std::optional<std::uint64_t> {
    const auto first_id = next_chart_object_id(chart, default_maximum_chart_objects).id;
    if (!first_id || count - 1 > std::numeric_limits<std::uint64_t>::max() - first_id->value) {
        reject(result, diagnostic_code_t::invalid_id,
               std::string{stroke} + " stroke chart object limit or ID space is exhausted");
        return std::nullopt;
    }
    return first_id->value;
}

// Stages a scoped BMS stroke's native removals and additions and commits them as one undo step.
auto commit_native_stroke(document_command_transaction_t& transaction, chart_id_t difficulty,
                          std::span<const object_id_t> removals,
                          std::span<const bms_native_event_t> additions, std::string label)
    -> document_command_result_t {
    if (removals.empty() && additions.empty()) return transaction.finish_without_commit();
    auto staged = transaction.stage_bms_native_events(difficulty, removals, additions, label);
    if (!staged.value || !staged.ok()) return transaction.finish_without_commit();
    return transaction.commit(std::move(label));
}

// Runs one staged edit in a fresh transaction on `history`.
template<class Action, class Stage>
auto apply_in_history(document_history_t& history, const Action& action, Stage stage)
    -> document_command_result_t {
    document_command_transaction_t transaction(history);
    return transaction.finish_execution(stage(transaction, action));
}

// Snaps a moved event's destination, or rejects a row outside the chart. `kind` is "BGA" or "BGM".
auto snap_move_destination(const chart_document_t& chart, const measure_index_t& index,
                           local_position_t position, snap_grid_t snap, std::string_view kind)
    -> attempt_t<local_position_t> {
    const auto snapped = snap_position_or_exact(chart, index, position, snap);
    if (!snapped)
        return {.diagnostics = {error(diagnostic_code_t::row_out_of_range,
                    std::string{kind} + " move row is outside the chart")}};
    return {.value = *snapped};
}

auto resolve_bga_resource_kind(const song_document_t& document, resource_id_t id,
                               visual_event_kind_t requested, document_command_result_t& result)
    -> std::optional<visual_event_kind_t> {
    const auto lane = editor_bga_lane_index(requested);
    if (!lane) {
        reject(result, diagnostic_code_t::unsupported_feature, "Unsupported BGA lane kind");
        return std::nullopt;
    }
    const auto resource = std::ranges::find(document.resources, id, &resource_entry_t::id);
    if (resource == document.resources.end()) {
        reject(result, diagnostic_code_t::invalid_id, "BGA resource is missing");
        return std::nullopt;
    }
    const auto asset = std::ranges::find(document.visual_assets, resource->asset, &visual_asset_t::id);
    if (asset == document.visual_assets.end() ||
        (asset->kind != asset_kind_t::image && asset->kind != asset_kind_t::video)) {
        reject(result, diagnostic_code_t::unsupported_feature, "BGA requires an image or video resource");
        return std::nullopt;
    }
    if (asset->kind == asset_kind_t::video && *lane != 0) {
        reject(result, diagnostic_code_t::unsupported_feature, "Video can only be placed in the BGA base lane");
        return std::nullopt;
    }
    return *lane == 0 ? (asset->kind == asset_kind_t::video
        ? visual_event_kind_t::video : visual_event_kind_t::background) : requested;
}

struct resolved_bga_stroke_target_t {
    local_position_t position;
    std::uint64_t row{};
    std::size_t lane{};
    visual_event_kind_t kind{visual_event_kind_t::background};
};

auto resolve_bga_stroke_kind(asset_kind_t asset_kind, visual_event_kind_t requested,
                            document_command_result_t& result)
    -> std::optional<visual_event_kind_t> {
    const auto lane = editor_bga_lane_index(requested);
    if (!lane) {
        reject(result, diagnostic_code_t::unsupported_feature, "Unsupported BGA lane kind");
        return std::nullopt;
    }
    if (asset_kind != asset_kind_t::image && asset_kind != asset_kind_t::video) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "BGA requires an image or video resource");
        return std::nullopt;
    }
    if (asset_kind == asset_kind_t::video && *lane != 0) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "Video can only be placed in the BGA base lane");
        return std::nullopt;
    }
    return *lane == 0 ? (asset_kind == asset_kind_t::video
        ? visual_event_kind_t::video : visual_event_kind_t::background) : requested;
}

auto resolve_bga_stroke_targets(const measure_index_t& index,
                                std::span<const bga_stroke_target_t> targets,
                                std::optional<asset_kind_t> asset_kind, bool erase,
                                document_command_result_t& result)
    -> std::optional<std::vector<resolved_bga_stroke_target_t>> {
    std::vector<resolved_bga_stroke_target_t> resolved;
    resolved.reserve(targets.size());
    std::set<std::pair<std::uint64_t, std::size_t>> seen;
    for (const auto& target : targets) {
        const auto row = index.row_of(target.position);
        const auto kind = erase ? std::optional{target.kind}
                                : resolve_bga_stroke_kind(*asset_kind, target.kind, result);
        const auto lane = kind ? editor_bga_lane_index(*kind) : std::nullopt;
        if (!kind || !lane) {
            if (kind) reject(result, diagnostic_code_t::unsupported_feature,
                             "Unsupported BGA lane kind");
            return std::nullopt;
        }
        if (!row) {
            reject(result, diagnostic_code_t::row_out_of_range,
                   "BGA stroke row is outside the chart");
            return std::nullopt;
        }
        if (seen.emplace(*row, *lane).second)
            resolved.push_back({target.position, *row, *lane, *kind});
    }
    return resolved;
}

auto resolve_bga_stroke_resource(const song_document_t& document,
                                 std::optional<resource_id_t> resource,
                                 document_command_result_t& result)
    -> std::optional<asset_kind_t> {
    if (!resource) {
        reject(result, diagnostic_code_t::invalid_id, "BGA draw requires a resource");
        return std::nullopt;
    }
    const auto entry = std::ranges::find(document.resources, *resource, &resource_entry_t::id);
    if (entry == document.resources.end()) {
        reject(result, diagnostic_code_t::invalid_id, "resource placement refers to an unknown catalog resource");
        return std::nullopt;
    }
    if (entry->missing) {
        reject(result, diagnostic_code_t::dangling_resource,
               "cannot place a resource with a missing source");
        return std::nullopt;
    }
    if (!has_role(*entry, resource_role_t::bga)) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "resource is incompatible with the requested placement");
        return std::nullopt;
    }
    const auto asset = std::ranges::find(document.visual_assets, entry->asset, &visual_asset_t::id);
    if (asset == document.visual_assets.end() ||
        (asset->kind != asset_kind_t::image && asset->kind != asset_kind_t::video)) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "BGA requires an image or video resource");
        return std::nullopt;
    }
    return asset->kind;
}

auto commit_bga_stroke_targets(document_command_transaction_t& transaction, std::size_t chart_offset,
                               const measure_index_t& index,
                               std::span<const resolved_bga_stroke_target_t> targets,
                               std::optional<resource_id_t> resource, bool erase)
    -> document_command_result_t {
    const auto& source = transaction.source_document();
    document_command_result_t unchanged{.revision = source.revision, .diagnostics = {}};
    auto& proposed = transaction.document();
    auto& chart = proposed.charts[chart_offset];
    std::set<std::pair<std::uint64_t, std::size_t>> cells;
    for (const auto& target : targets) cells.emplace(target.row, target.lane);
    if (erase) {
        std::erase_if(chart.bga_events, [&](const auto& event) {
            const auto row = index.row_of(event.position);
            const auto lane = editor_bga_lane_index(event.kind);
            return row && lane && cells.contains({*row, *lane});
        });
        if (chart.bga_events.size() == source.charts[chart_offset].bga_events.size())
            return unchanged;
        return transaction.commit("Erase BGA events");
    }
    std::set<std::pair<std::uint64_t, std::size_t>> occupied;
    for (const auto& event : chart.bga_events) {
        const auto row = index.row_of(event.position);
        const auto lane = editor_bga_lane_index(event.kind);
        if (row && lane) occupied.emplace(*row, *lane);
    }
    std::vector<resolved_bga_stroke_target_t> additions;
    for (const auto& target : targets)
        if (occupied.emplace(target.row, target.lane).second) additions.push_back(target);
    if (additions.empty()) return unchanged;
    const auto first_id = reserve_stroke_object_ids(source.charts[chart_offset], additions.size(),
                                                    "BGA", unchanged);
    if (!first_id) return unchanged;
    auto next_id = *first_id;
    for (const auto& target : additions)
        chart.bga_events.push_back({.id = object_id_t{next_id++}, .position = target.position,
                                    .resource = *resource, .kind = target.kind});
    return transaction.commit("Draw BGA events");
}

void occupy_scoped_bms_identifiers(std::vector<bool>& occupied, const bms_program_t& program,
    bms_resource_namespace_t name_space) {
    for (const auto& node : program.nodes()) {
        const auto* chart = std::get_if<bms_chart_content_t>(&node.value);
        if (!chart) continue;
        for (const auto& item : chart->items) {
            const auto binding = item.resource_identifier();
            if (!binding || binding->name_space != name_space) continue;
            if (const auto slot = bms_slot_t::from(binding->identifier)) occupied[slot->value()] = true;
        }
    }
}

auto has_role(const resource_entry_t& resource, resource_role_t role) -> bool;

auto is_bms_resource_in_namespace(const resource_entry_t& resource, std::string_view name_space)
    -> bool {
    if (name_space == "BMP") return has_role(resource, resource_role_t::bga);
    return has_role(resource, resource_role_t::sample) || has_role(resource, resource_role_t::bgm) ||
           has_role(resource, resource_role_t::music) ||
           std::ranges::any_of(resource.target_identities, [name_space](const auto& identity) {
               return identity.family == format_family_t::bms &&
                      identity.namespace_name == name_space;
           });
}

auto renumber_resources(const song_document_t& document,
                        const renumber_bms_identifiers_action_t& action,
                        document_command_result_t& result)
    -> std::optional<std::vector<const resource_entry_t*>> {
    auto ids = action.resources;
    if (ids.empty())
        for (const auto& resource : document.resources)
            if (is_bms_resource_in_namespace(resource, action.name_space))
                ids.push_back(resource.id);
    std::ranges::sort(ids, {}, &resource_id_t::value);
    if (std::ranges::adjacent_find(ids) != ids.end()) {
        reject(result, diagnostic_code_t::invalid_id, "BMS identifier selection contains duplicates");
        return std::nullopt;
    }
    std::vector<const resource_entry_t*> resources;
    for (const auto id : ids) {
        const auto item = std::ranges::find(document.resources, id, &resource_entry_t::id);
        if (item == document.resources.end() || !is_bms_resource_in_namespace(*item, action.name_space)) {
            reject(result, diagnostic_code_t::invalid_id,
                   "BMS identifier selection has an unknown or incompatible resource");
            return std::nullopt;
        }
        resources.push_back(&*item);
    }
    std::ranges::sort(resources, [](const auto* left, const auto* right) {
        if (natural_name_less(left->name, right->name)) return true;
        if (natural_name_less(right->name, left->name)) return false;
        return left->id.value < right->id.value;
    });
    return resources;
}

auto has_role(const resource_entry_t& resource, resource_role_t role) -> bool {
    return resource.has_role(role);
}

// Who uses a resource: chart objects, and BMSON channel events, which name only the resource's file.
struct reference_tally_t {
    resource_reference_counts_t uses;                  // of a resource, by chart objects
    resource_reference_counts_t shown_channel_events;  // of a resource, those among its uses
    resource_reference_counts_t channel_events;        // of a file

    void add(const chart_document_t& chart) {
        std::unordered_set<std::uint64_t> shown;
        const auto add_object = [&](const auto& object) {
            if (!object.sound) return;
            ++uses[object.sound->value];
            if (object.sound_channel_event && shown.insert(object.sound_channel_event->value).second)
                ++shown_channel_events[object.sound->value];
        };
        for (const auto& measure : chart.measures) {
            std::ranges::for_each(measure.notes, add_object);
            std::ranges::for_each(measure.bgm_events, add_object);
        }
        for (const auto& event : chart.bga_events) ++uses[event.resource.value];
        for (const auto& channel : chart.sound_channels)
            channel_events[channel.source_clip.source.value] += channel.events.size();
    }
    // The events of the resource's file that the resource's own notes and BGM do not already stand for.
    [[nodiscard]] auto other_channel_events(const resource_entry_t& resource) const -> std::uint64_t {
        const auto all = channel_events.find(resource.asset.value);
        if (all == channel_events.end()) return 0;
        const auto own = shown_channel_events.find(resource.id.value);
        return own == shown_channel_events.end() ? all->second : all->second - std::min(own->second, all->second);
    }
};

auto branch_source_orders(const chart_document_t& chart)
    -> std::unordered_set<std::size_t> {
    std::unordered_set<std::size_t> orders;
    if (!chart.bms_control_tree)
        return orders;
    const auto visit = [&](const auto& self, const bms_control_node_t& node,
                           bool inside_branch) -> void {
        if (inside_branch)
            orders.insert(node.source_order);
        const auto boundary = node.kind == bms_control_kind_t::random ||
                              node.kind == bms_control_kind_t::switch_block ||
                              node.kind == bms_control_kind_t::if_group ||
                              node.kind == bms_control_kind_t::if_branch ||
                              node.kind == bms_control_kind_t::else_if_branch ||
                              node.kind == bms_control_kind_t::else_branch ||
                              node.kind == bms_control_kind_t::case_branch ||
                              node.kind == bms_control_kind_t::default_branch;
        for (const auto& child : node.children)
            self(self, child, inside_branch || boundary);
    };
    visit(visit, *chart.bms_control_tree, false);
    return orders;
}

} // namespace

auto catalog_of_sound(resource_id_t sound, const song_document_t& chart_catalog, const song_document_t& project)
    -> const song_document_t& {
    return std::ranges::contains(chart_catalog.resources, sound, &resource_entry_t::id) ? chart_catalog : project;
}

auto validate_resource_role(const song_document_t& document, resource_id_t id,
    resource_role_t role, document_command_result_t& result) -> bool {
    const auto resource = std::ranges::find(document.resources, id, &resource_entry_t::id);
    if (!id || resource == document.resources.end()) {
        reject(result, diagnostic_code_t::invalid_id, "Resource is no longer in the catalog");
        return false;
    }
    if (resource->missing) {
        reject(result, diagnostic_code_t::dangling_resource, "Cannot use a resource with a missing source");
        return false;
    }
    const auto audio_role = role == resource_role_t::sample || role == resource_role_t::bgm;
    const auto asset_present = audio_role
        ? document.find_audio_asset(resource->asset) != nullptr
        : role == resource_role_t::bga &&
          std::ranges::find(document.visual_assets, resource->asset, &visual_asset_t::id) != document.visual_assets.end();
    // Background events may play ordinary keysounds as well as BGM-only sources.
    // This matches BGM strokes and keeps assignment/placement eligible in the same way.
    const auto role_present = has_role(*resource, role) ||
        (role == resource_role_t::bgm && has_role(*resource, resource_role_t::sample));
    if (!role_present || !asset_present) {
        reject(result, diagnostic_code_t::unsupported_feature, "Resource cannot be used in this catalog lane");
        return false;
    }
    return true;
}

auto find_free_bms_run(const std::vector<bool>& occupied, std::size_t count) -> std::optional<std::size_t> {
    if (count == 0) return std::nullopt;
    for (std::size_t start = 1; count <= occupied.size() - start; ++start) {
        auto free = true;
        for (std::size_t offset = 0; offset < count; ++offset)
            if (occupied[start + offset]) { free = false; break; }
        if (free) return start;
    }
    return std::nullopt;
}

auto find_bms_identifier_run(const song_document_t& document, std::string_view name_space,
                             std::size_t count) -> std::optional<std::vector<std::string>> {
    if ((name_space != "WAV" && name_space != "BMP") || count > bms_max_slot) return std::nullopt;
    const auto start = find_free_bms_run(bms_occupied(document,
        name_space == "WAV" ? bms_resource_namespace_t::wav : bms_resource_namespace_t::bmp), count);
    if (!start) return std::nullopt;
    std::vector<std::string> result;
    result.reserve(count);
    for (std::size_t offset = 0; offset < count; ++offset)
        result.push_back(bms_slot_t::from(*start + offset)->to_text());
    return result;
}

auto find_next_free_bms_slot(const song_document_t& document, const chart_document_t* chart,
    bms_resource_namespace_t name_space, std::optional<bms_slot_t> from) -> std::optional<bms_slot_t> {
    const auto occupied = chart && name_space == bms_resource_namespace_t::wav
        ? wav_slots_of_chart(document, chart->id) : bms_occupied(document, name_space);
    const auto last = occupied.size() - 1;
    const auto start = from ? from->value() : 0;
    for (std::size_t step = 1; step <= last; ++step) {
        const auto slot = (start + step - 1) % last + 1;
        if (!occupied[slot]) return bms_slot_t::from(slot);
    }
    return std::nullopt;
}

namespace {
auto capacity_of(const std::vector<bool>& occupied) -> bms_identifier_capacity_t {
    bms_identifier_capacity_t result{.used = 0, .total = bms_max_slot, .largest_free_run = 0};
    auto run = std::size_t{};
    for (std::size_t value = 1; value < occupied.size(); ++value) {
        if (occupied[value]) {
            ++result.used;
            run = 0;
        } else {
            result.largest_free_run = std::max(result.largest_free_run, ++run);
        }
    }
    return result;
}
} // namespace

auto bms_identifier_capacity(const song_document_t& document, bms_resource_namespace_t name_space)
    -> bms_identifier_capacity_t {
    return capacity_of(bms_occupied(document, name_space));
}

auto bms_wav_capacity(const song_document_t& document, const chart_document_t* chart) -> bms_identifier_capacity_t {
    return capacity_of(chart ? wav_slots_of_chart(document, chart->id)
                             : bms_occupied(document, bms_resource_namespace_t::wav));
}

namespace {
auto renumbered_content(const bms_content_item_t& item, const std::string& identifier)
    -> bms_content_value_t {
    return std::visit([&](auto value) -> bms_content_value_t {
        using value_t = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::same_as<value_t, bms_resource_declaration_t>) value.identifier = identifier;
        else if constexpr (std::same_as<value_t, bms_bga_content_t>) value.bmp = identifier;
        else if constexpr (requires { value.wav; }) value.wav = identifier;
        else if constexpr (std::same_as<value_t, bms_native_content_t>) {
            auto reference = *value.resource_reference();
            reference.identifier = identifier;
            return *bms_native_content_t::from(value.payload(),
                {value.positions().begin(), value.positions().end()}, std::move(reference));
        }
        return value;
    }, item.value);
}

auto declares(const bms_program_document_t& program, branch_id_t chart_node, bms_resource_namespace_t ns,
              resource_id_t resource) -> bool {
    const auto& chart = std::get<bms_chart_content_t>(program.prepared().program.find(chart_node)->value);
    return std::ranges::any_of(chart.items, [&](const auto& item) {
        const auto* declaration = std::get_if<bms_resource_declaration_t>(&item.value);
        return declaration && declaration->name_space == ns && declaration->resource == resource;
    });
}

auto scoped_renumber_map(const bms_program_document_t& owner, const bms_program_edit_target_t& target,
    std::span<const resource_entry_t* const> resources, std::size_t first, bms_resource_namespace_t ns)
    -> result_t<std::map<std::string, std::string>, error_t<failure_code_t>> {
    std::map<std::string, std::string> result;
    const auto& chart = std::get<bms_chart_content_t>(owner.prepared().program.find(target.chart)->value);
    std::set<resource_id_t> declared;
    for (const auto& item : chart.items) {
        const auto* declaration = std::get_if<bms_resource_declaration_t>(&item.value);
        if (!declaration || declaration->name_space != ns) continue;
        const auto found = std::ranges::find(resources, declaration->resource, &resource_entry_t::id);
        if (found == resources.end()) continue;
        if (!declared.insert(declaration->resource).second)
            return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data,
                "Renumbering requires one local declaration per selected resource."});
        const auto offset = static_cast<std::size_t>(found - resources.begin());
        const auto slot = bms_slot_t::from(first + offset);
        if (!slot)
            return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data,
                "BMS identifier namespace has no contiguous run for renumbering"});
        result[declaration->identifier] = slot->to_text();
    }
    if (declared.size() != resources.size()) return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data,
        "Select the Chart owning every selected resource declaration before renumbering."});
    return result;
}

void reclaim_scoped_renumber_slots(std::vector<bool>& occupied, document_command_transaction_t& transaction,
    std::optional<bms_program_target_key_t> selection, std::span<const resource_entry_t* const> resources,
    bms_resource_namespace_t ns) {
    const auto& document = transaction.current_document();
    if (document.prepared_bms_programs.empty()) return;
    const auto id = selection ? selection->difficulty : document.prepared_bms_programs.front()->difficulty();
    const auto target = transaction.bms_target(id);
    if (!target) return;
    const auto names = scoped_renumber_map(*document.find_bms_program(id), *target, resources, 1, ns);
    if (!names) return;
    for (const auto& [name, replacement] : *names)
        if (const auto slot = bms_slot_t::from(name)) occupied[slot->value()] = false;
}

auto stage_scoped_renumber(document_command_transaction_t& transaction,
    std::optional<bms_program_target_key_t> selection, std::span<const resource_entry_t* const> resources,
    std::size_t first, bms_resource_namespace_t ns) -> attempt_t<document_edit_effect_t> {
    const auto& document = transaction.current_document();
    const auto difficulty = selection ? selection->difficulty : document.prepared_bms_programs.front()->difficulty();
    const auto target = transaction.bms_target(difficulty);
    if (!target) return {.diagnostics = {error(diagnostic_code_t::invalid_id, target.error().message)}};
    const auto& owner = *document.find_bms_program(difficulty);
    const auto names = scoped_renumber_map(owner, *target, resources, first, ns);
    if (!names) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature, names.error().message)}};
    bms_program_content_edit_batch_t batch{.target = *target, .label = "Renumber BMS identifiers"};
    // Other difficulties have lists of their own.
    for (const auto& node : owner.prepared().program.nodes()) {
        const auto* chart = std::get_if<bms_chart_content_t>(&node.value);
        if (!chart) continue;
        for (const auto& item : chart->items) {
            const auto binding = item.resource_identifier();
            if (!binding || binding->name_space != ns || !names->contains(binding->identifier)) continue;
            if (node.id != target->chart)
                return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
                    "Renumbering would affect another semantic Chart; select resources used only by the target Chart.")}};
            batch.edits.push_back(bms_program_content_update_t{.owner = {
                .scope = target->scope, .chart = target->chart, .item = item.id},
                .value = renumbered_content(item, names->at(binding->identifier))});
        }
    }
    return transaction.stage(batch);
}

// Leaves the resources that the difficulty's selected chart declares; false without any.
auto keep_declared_resources(document_history_t& history, chart_id_t difficulty, bms_resource_namespace_t ns,
                             std::vector<const resource_entry_t*>& resources) -> bool {
    document_command_transaction_t transaction(history);
    const auto target = transaction.bms_target(difficulty);
    const auto* program = history.document.find_bms_program(difficulty);
    if (!target || !program) return false;
    std::erase_if(resources, [&](const auto* resource) { return !declares(*program, target->chart, ns, resource->id); });
    return !resources.empty();
}
} // namespace

auto apply_bms_identifier_renumber(document_history_t& history,
                                   const renumber_bms_identifiers_action_t& action)
    -> document_command_result_t {
    document_command_result_t result{.revision = history.document.revision, .diagnostics = {}};
    const auto& ns = action.name_space;
    if (ns != "WAV" && ns != "BMP") {
        reject(result, diagnostic_code_t::invalid_id, "BMS identifier namespace must be WAV or BMP");
        return result;
    }
    const auto name_space = ns == "WAV" ? bms_resource_namespace_t::wav : bms_resource_namespace_t::bmp;
    auto resources = renumber_resources(history.document, action, result);
    if (!resources) return result;
    // Such a chart has a WAV list of its own, with only the sounds that it names.
    const bool has_own_list = name_space == bms_resource_namespace_t::wav && !history.document.prepared_bms_programs.empty();
    const auto difficulty = !has_own_list ? chart_id_t{} : history.bms_edit_target ? history.bms_edit_target->difficulty
                                                     : history.document.prepared_bms_programs.front()->difficulty();
    if (has_own_list && !keep_declared_resources(history, difficulty, name_space, *resources) && !action.resources.empty()) {
        reject(result, diagnostic_code_t::invalid_id, "The chart does not use these sounds yet, so they have no WAV ID.");
        return result;
    }
    if (resources->empty()) return result;
    std::vector<resource_id_t> selected;
    selected.reserve(resources->size());
    for (const auto* resource : *resources) selected.push_back(resource->id);
    auto transaction = document_command_transaction_t(history);
    auto occupied = has_own_list ? wav_slots_of_chart(history.document, difficulty)
                                 : bms_occupied(history.document, name_space, selected);
    reclaim_scoped_renumber_slots(occupied, transaction, history.bms_edit_target, *resources, name_space);
    const auto start = find_free_bms_run(occupied, resources->size());
    if (!start) {
        reject(result, diagnostic_code_t::invalid_resolution, "BMS identifier namespace has no contiguous run for renumbering");
        return result;
    }
    if (!history.document.prepared_bms_programs.empty()) {
        const auto staged = stage_scoped_renumber(transaction, history.bms_edit_target, *resources,
                                                 *start, name_space);
        if (has_own_list || !staged.value || !staged.ok()) return transaction.finish_execution(staged);
    }
    auto& proposed = transaction.document();
    for (std::size_t index = 0; index < resources->size(); ++index) {
        auto item = std::ranges::find(proposed.resources, (*resources)[index]->id, &resource_entry_t::id);
        std::erase_if(item->target_identities, [&ns](const auto& identity) {
            return identity.family == format_family_t::bms && identity.namespace_name == ns;
        });
        item->target_identities.push_back({format_family_t::bms,
            bms_slot_t::from(*start + index)->to_text(), ns});
    }
    return transaction.commit("Renumber BMS identifiers");
}

auto bms_occupied(const song_document_t& document, bms_resource_namespace_t name_space,
                  std::span<const resource_id_t> ignored)
    -> std::vector<bool> {
    auto occupied = std::vector<bool>(bms_slot_count, false);
    const auto legacy_namespace = name_space == bms_resource_namespace_t::wav ? "WAV" : "BMP";
    for (const auto& resource : document.resources) {
        if (std::ranges::find(ignored, resource.id) != ignored.end()) continue;
        for (const auto& identity : resource.target_identities) {
            if (identity.family != format_family_t::bms || identity.namespace_name != legacy_namespace) continue;
            if (const auto slot = bms_slot_t::from(identity.identifier)) occupied[slot->value()] = true;
        }
    }
    for (const auto& owner : document.prepared_bms_programs)
        occupy_scoped_bms_identifiers(occupied, owner->prepared().program, name_space);
    return occupied;
}

auto wav_slots_of_chart(const song_document_t& document, chart_id_t chart) -> std::vector<bool> {
    const auto* program = document.find_bms_program(chart);
    if (!program) return bms_occupied(document, bms_resource_namespace_t::wav);
    auto occupied = std::vector<bool>(bms_slot_count, false);
    occupy_scoped_bms_identifiers(occupied, program->prepared().program, bms_resource_namespace_t::wav);
    return occupied;
}

auto resolve_resource_placement_position(const chart_document_t& chart,
                                         local_position_t position,
                                         snap_grid_t snap)
    -> std::optional<local_position_t> {
    const auto built = measure_index_t::from(chart);
    if (!built) {
        return std::nullopt;
    }
    return snap_position_or_exact(chart, *built, position, snap);
}

auto translate_bgm_end(const measure_index_t& index, local_position_t old_head,
                       local_position_t new_head, local_position_t old_end)
    -> std::optional<local_position_t> {
    const auto old_start = index.row_of(old_head);
    const auto new_start = index.row_of(new_head);
    const auto tail = index.row_of(old_end);
    if (!old_start || !new_start || !tail || *tail <= *old_start) return std::nullopt;
    std::uint64_t translated{};
    if (*new_start >= *old_start) {
        const auto delta = *new_start - *old_start;
        if (*tail > std::numeric_limits<std::uint64_t>::max() - delta) return std::nullopt;
        translated = *tail + delta;
    } else {
        const auto delta = *old_start - *new_start;
        if (*tail < delta) return std::nullopt;
        translated = *tail - delta;
    }
    for (const auto& entry : index.entries) {
        if (translated >= entry.absolute_begin_row &&
            translated - entry.absolute_begin_row < entry.row_capacity)
            return local_position_t{entry.id, translated - entry.absolute_begin_row};
    }
    return std::nullopt;
}

auto next_bms_resource_identity(const song_document_t& document, bool visual_role)
    -> std::optional<target_resource_identity_t> {
    const std::string_view name_space = visual_role ? "BMP" : "WAV";
    const auto run = find_bms_identifier_run(document, name_space, 1);
    if (!run) return std::nullopt;
    return target_resource_identity_t{format_family_t::bms, run->front(), std::string{name_space}};
}

auto validate_placement_resource(const song_document_t& document,
                                 const place_resource_action_t& action,
                                 document_command_result_t& result)
    -> std::optional<resource_role_t> {
    if (action.kind != resource_placement_kind_t::sample_note &&
        action.kind != resource_placement_kind_t::bgm_event &&
        action.kind != resource_placement_kind_t::bga_background) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "resource placement kind is unsupported");
        return std::nullopt;
    }
    const auto role = action.kind == resource_placement_kind_t::sample_note
        ? resource_role_t::sample : action.kind == resource_placement_kind_t::bgm_event
        ? resource_role_t::bgm : resource_role_t::bga;
    if (!validate_resource_role(document, action.resource, role, result)) return std::nullopt;
    return role;
}

struct resource_placement_target_t {
    std::size_t chart_offset{};
    measure_index_t index;
    local_position_t position;
    std::uint64_t row{};
    object_id_t first_id;
};

auto resolve_placement_target(const song_document_t& document,
                              const place_resource_action_t& action,
                              document_command_result_t& result)
    -> std::optional<resource_placement_target_t> {
    const auto chart = document.find_chart(action.chart);
    if (!action.chart || chart == nullptr) {
        reject(result, diagnostic_code_t::invalid_id, "resource placement refers to an unknown chart");
        return std::nullopt;
    }
    const auto built = measure_index_t::from(*chart);
    if (!built) {
        reject(result, diagnostic_code_t::invalid_measure,
               "resource placement chart has no valid measure index");
        return std::nullopt;
    }
    const auto position = snap_position_or_exact(*chart, *built, action.position,
                                                  action.snap);
    const auto row = position ? built->row_of(*position) : std::nullopt;
    if (!row) {
        reject(result, diagnostic_code_t::row_out_of_range,
               "resource placement row is outside the chart");
        return std::nullopt;
    }
    const auto first_id = next_chart_object_id(*chart, default_maximum_chart_objects).id;
    if (!first_id) {
        reject(result, diagnostic_code_t::invalid_id,
               "resource placement chart object limit or ID space is exhausted");
        return std::nullopt;
    }
    return resource_placement_target_t{
        static_cast<std::size_t>(chart - document.charts.data()), *built, *position, *row, *first_id};
}

struct resource_placement_context_t {
    document_command_result_t& result;
    chart_document_t& chart;
    measure_chunk_t& measure;
    const measure_index_t& index;
    const place_resource_action_t& action;
    local_position_t position;
    std::uint64_t row;
    object_id_t first_id;
};

auto place_sample_note(resource_placement_context_t& context) -> bool {
    const auto& action = context.action;
    if (!action.lane) {
        reject(context.result, diagnostic_code_t::unknown_lane,
               "Sample placement requires an active playable lane");
        return false;
    }
    const lane_layout_segment_t* active{};
    std::uint64_t active_row{};
    for (const auto& segment : context.chart.lane_layouts) {
        const auto begin = context.index.row_of(segment.position);
        if (begin && *begin <= context.row && (!active || *begin >= active_row)) {
            active = &segment;
            active_row = *begin;
        }
    }
    if (!active || active->layout.find(action.lane) == nullptr) {
        reject(context.result, diagnostic_code_t::unknown_lane,
               "Sample placement lane is absent at the cursor row");
        return false;
    }
    for (const auto& chunk : context.chart.measures)
        for (const auto& note : chunk.notes) {
            if (note.lane != action.lane) continue;
            const auto begin = context.index.row_of(note.position);
            const auto end = note.end ? context.index.row_of(*note.end) : begin;
            if (begin && end && *begin <= context.row && context.row <= *end) {
                reject(context.result, diagnostic_code_t::collision,
                       "Sample placement overlaps a playable note or hold");
                return false;
            }
        }
    context.measure.notes.push_back({.id = context.first_id, .position = context.position,
        .lane = action.lane, .kind = note_kind_t::tap, .end = std::nullopt,
        .sound = action.resource, .sound_channel_event = std::nullopt,
        .semantic_layers = resolve_placement_layers(context.chart, action.semantic_layers,
                                                    action.resource),
        .label = std::nullopt, .branch = std::nullopt, .provenance = {}});
    return true;
}

auto choose_bgm_placement_lane(resource_placement_context_t& context,
    const std::unordered_set<std::uint64_t>& occupied) -> object_id_t {
    const auto& chart = context.chart;
    if (context.action.source_lane) {
        const auto requested = std::ranges::find(chart.bgm_source_lanes,
            context.action.source_lane, &bgm_source_lane_t::id);
        if (requested == chart.bgm_source_lanes.end()) {
            reject(context.result, diagnostic_code_t::invalid_id,
                   "BGM placement refers to an unknown source lane");
            return {};
        }
        if (occupied.contains(context.action.source_lane.value)) {
            reject(context.result, diagnostic_code_t::collision,
                   "BGM source lane is occupied at the requested row");
            return {};
        }
        return context.action.source_lane;
    }
    const bgm_source_lane_t* available{};
    for (const auto& lane : chart.bgm_source_lanes)
        if (!occupied.contains(lane.id.value) &&
            (!available || std::tie(lane.source_order, lane.id.value) <
                           std::tie(available->source_order, available->id.value)))
            available = &lane;
    if (available) return available->id;
    if (chart.bgm_source_lanes.size() >= 1000000 ||
        context.first_id.value == std::numeric_limits<std::uint64_t>::max()) {
        reject(context.result, diagnostic_code_t::invalid_id,
               "BGM source lane or chart object ID space is exhausted");
        return {};
    }
    std::size_t next_order{};
    for (const auto& lane : chart.bgm_source_lanes) {
        if (lane.source_order == std::numeric_limits<std::size_t>::max()) {
            reject(context.result, diagnostic_code_t::invalid_id,
                   "BGM source-lane order space is exhausted");
            return {};
        }
        next_order = std::max(next_order, lane.source_order + 1);
    }
    const auto id = context.first_id;
    context.chart.bgm_source_lanes.push_back({.id = id,
        .name = "BGM " + std::to_string(context.chart.bgm_source_lanes.size() + 1),
        .source_order = next_order});
    return id;
}

auto place_bgm_event(resource_placement_context_t& context) -> bool {
    std::unordered_set<std::uint64_t> occupied;
    for (const auto& chunk : context.chart.measures)
        for (const auto& event : chunk.bgm_events)
            if (event.position == context.position) occupied.insert(event.source_lane.value);
    const auto lane = choose_bgm_placement_lane(context, occupied);
    if (!lane) return false;
    const auto event_id = lane == context.first_id
        ? object_id_t{context.first_id.value + 1} : context.first_id;
    context.measure.bgm_events.push_back({.id = event_id, .position = context.position,
        .source_lane = lane, .sound = context.action.resource,
        .sound_channel_event = std::nullopt, .structural_slot = 0,
        .branch = std::nullopt, .provenance = {},
        .semantic_layers = resolve_placement_layers(context.chart, context.action.semantic_layers,
                                                    context.action.resource)});
    return true;
}

auto place_bga_background(resource_placement_context_t& context) -> bool {
    const auto kind = context.action.bga_kind.value_or(visual_event_kind_t::background);
    if (std::ranges::any_of(context.chart.bga_events, [&](const auto& event) {
            return editor_bga_lane_index(event.kind) == editor_bga_lane_index(kind) &&
                   event.position == context.position;
        })) {
        reject(context.result, diagnostic_code_t::collision,
               "a BGA event already occupies this lane and row");
        return false;
    }
    context.chart.bga_events.push_back({.id = context.first_id, .position = context.position,
        .resource = context.action.resource, .kind = kind,
        .provenance = {}});
    return true;
}

namespace {
auto prepare_scoped_bgm_column(document_command_transaction_t& transaction,
    const place_resource_action_t& action, const chart_document_t& chart,
    local_position_t position) -> bool {
    if (action.kind != resource_placement_kind_t::bgm_event || action.source_lane) return true;
    const auto is_occupied = [&](object_id_t lane) {
        for (const auto& measure : chart.measures)
            for (const auto& event : measure.bgm_events)
                if (event.position == position && event.source_lane == lane) return true;
        return false;
    };
    if (std::ranges::any_of(chart.bgm_source_lanes,
        [&](const auto& lane) { return !is_occupied(lane.id); })) return true;
    return transaction.stage_bms_bgm_column(action.chart).value.has_value();
}

auto stage_scoped_resource_placement(document_command_transaction_t& transaction,
    const place_resource_action_t& request) -> attempt_t<document_edit_effect_t> {
    const auto* owner = transaction.current_document().find_bms_program(request.chart);
    auto projection = owner->read_current_projection();
    if (!projection->value) return {.diagnostics = {error(diagnostic_code_t::invalid_id,
        "Scoped resource placement cannot evaluate its source.")}};
    auto action = request;
    const auto& catalog = action.kind == resource_placement_kind_t::bga_background ? projection->value->song()
        : catalog_of_sound(action.resource, projection->value->song(), transaction.current_document());
    if (!validate_placement_resource(catalog, action, transaction.outcome())) return {};
    if (action.kind == resource_placement_kind_t::bga_background) {
        action.bga_kind = resolve_bga_resource_kind(catalog, action.resource,
            action.bga_kind.value_or(visual_event_kind_t::background), transaction.outcome());
        if (!action.bga_kind) return {};
    }
    const auto& source = projection->value->song().charts.front();
    const auto index = measure_index_t::from(source);
    const auto position = index ? snap_position_or_exact(source, *index, action.position, action.snap) : std::nullopt;
    if (!position) return {.diagnostics = {error(diagnostic_code_t::invalid_measure,
        "Scoped placement position is unavailable.")}};
    if (!prepare_scoped_bgm_column(transaction, action, source, *position)) return {};
    return transaction.stage_bms_native_edit(action.chart, {},
        [&](chart_document_t& chart) -> attempt_t<bms_native_edit_effect_t> {
            const auto first = transaction.next_bms_program_item_id();
            auto* measure = chart.find_measure(position->measure);
            if (!first || !measure) return {};
            resource_placement_context_t placement{transaction.outcome(), chart, *measure, *index,
                action, *position, *index->row_of(*position), *first};
            std::optional<bms_native_event_t> event;
            switch (action.kind) {
            case resource_placement_kind_t::sample_note:
                if (place_sample_note(placement)) event = measure->notes.back();
                break;
            case resource_placement_kind_t::bgm_event:
                if (place_bgm_event(placement)) event = measure->bgm_events.back();
                break;
            case resource_placement_kind_t::bga_background:
                if (place_bga_background(placement)) event = chart.bga_events.back();
                break;
            }
            if (!event) return {};
            return {.value = bms_native_edit_effect_t{.effect = {.changed = true,
                .command_label = "Place resource"}, .event = std::move(event)}};
        });
}
} // namespace

namespace {
auto stage_resource_placement(document_command_transaction_t& transaction, const place_resource_action_t& action)
    -> attempt_t<document_edit_effect_t> {
    if (transaction.has_bms_program(action.chart)) return stage_scoped_resource_placement(transaction, action);
    document_command_result_t result{.revision = transaction.current_document().revision, .diagnostics = {}};
    if (!validate_placement_resource(transaction.current_document(), action, result)) return {.diagnostics = std::move(result.diagnostics)};
    auto resolved_action = action;
    if (action.kind == resource_placement_kind_t::bga_background) {
        resolved_action.bga_kind = resolve_bga_resource_kind(transaction.current_document(), action.resource,
            action.bga_kind.value_or(visual_event_kind_t::background), result);
        if (!resolved_action.bga_kind) return {.diagnostics = std::move(result.diagnostics)};
    }
    auto target = resolve_placement_target(transaction.current_document(), action, result);
    if (!target) return {.diagnostics = std::move(result.diagnostics)};
    return transaction.stage(action.chart, "Resource placement chart is missing", [&](chart_document_t& chart, song_document_t&) -> attempt_t<document_edit_effect_t> {
    auto measure = chart.find_measure(target->position.measure);
    if (measure == nullptr) {
        reject(result, diagnostic_code_t::invalid_measure, "resource placement measure is missing");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    resource_placement_context_t placement{result, chart, *measure, target->index, resolved_action,
                                            target->position, target->row, target->first_id};
    bool placed{};
    switch (action.kind) {
    case resource_placement_kind_t::sample_note: placed = place_sample_note(placement); break;
    case resource_placement_kind_t::bgm_event: placed = place_bgm_event(placement); break;
    case resource_placement_kind_t::bga_background: placed = place_bga_background(placement); break;
    }
    if (!placed) return {.diagnostics = std::move(result.diagnostics)};
    return {.value = document_edit_effect_t{.changed = true, .command_label = "Place resource"}};
    });
}
}
auto apply_resource_placement(document_history_t& history, const place_resource_action_t& action) -> document_command_result_t {
    return apply_in_history(history, action, stage_resource_placement);
}

namespace {
auto commit_scoped_bga_stroke(document_command_transaction_t& transaction, chart_id_t difficulty,
    const chart_document_t& chart, const measure_index_t& index,
    std::span<const resolved_bga_stroke_target_t> targets, std::optional<resource_id_t> resource,
    bool erase) -> document_command_result_t {
    std::map<std::pair<std::uint64_t, std::size_t>, object_id_t> occupied;
    for (const auto& event : chart.bga_events) {
        const auto row = index.row_of(event.position);
        const auto lane = editor_bga_lane_index(event.kind);
        if (row && lane) occupied.emplace(std::pair{*row, *lane}, event.id);
    }
    std::vector<object_id_t> removals;
    std::vector<bms_native_event_t> additions;
    for (const auto& target : targets) {
        const auto found = occupied.find({target.row, target.lane});
        if (erase && found != occupied.end()) removals.push_back(found->second);
        if (!erase && found == occupied.end())
            additions.push_back(bga_event_t{.position = target.position,
                .resource = *resource, .kind = target.kind});
    }
    return commit_native_stroke(transaction, difficulty, removals, additions, "Paint BGA events");
}

auto run_apply_bga_stroke(document_command_transaction_t& transaction,
                      chart_id_t chart_id, std::optional<resource_id_t> resource,
                      std::span<const bga_stroke_target_t> targets, bool erase)
    -> document_command_result_t {
    const auto& source = transaction.source_document();
    document_command_result_t result{.revision = source.revision, .diagnostics = {}};
    const auto* source_chart = admit_stroke_chart(source, chart_id, targets.size(), "BGA", result);
    if (!source_chart) return result;
    const auto* scoped_owner = source.find_bms_program(chart_id);
    const auto projection = read_owner_projection(scoped_owner);
    const auto& catalog = projection->value ? projection->value->song() : source;
    const auto asset_kind = erase ? std::optional<asset_kind_t>{}
                                  : resolve_bga_stroke_resource(catalog, resource, result);
    if (!erase && !asset_kind) return result;
    const auto built = measure_index_t::from(*source_chart);
    if (!built) {
        reject(result, diagnostic_code_t::invalid_measure, "BGA stroke chart index is invalid");
        return result;
    }
    auto resolved = resolve_bga_stroke_targets(*built, targets, asset_kind, erase, result);
    if (!resolved) return result;
    if (resolved->empty()) return result;
    if (scoped_owner)
        return commit_scoped_bga_stroke(transaction, chart_id, *source_chart, *built, *resolved, resource, erase);
    const auto chart_offset = static_cast<std::size_t>(source_chart - source.charts.data());
    return commit_bga_stroke_targets(transaction, chart_offset, *built, *resolved, resource, erase);
}

} // namespace

auto apply_bga_stroke(document_command_transaction_t& transaction,
                      chart_id_t chart_id, std::optional<resource_id_t> resource,
                      std::span<const bga_stroke_target_t> targets, bool erase)
    -> document_command_result_t {
    if (!transaction.is_ready()) return transaction.finish_without_commit();
    return transaction.finish_with(run_apply_bga_stroke(transaction, chart_id, resource, targets, erase));
}

auto apply_bga_stroke(document_history_t& history,
                      chart_id_t chart_id, std::optional<resource_id_t> resource,
                      std::span<const bga_stroke_target_t> targets, bool erase)
    -> document_command_result_t {
    auto transaction = document_command_transaction_t(history);
    return apply_bga_stroke(transaction, chart_id, resource, targets, erase);
}

namespace {

struct bgm_stroke_cell_t {
    local_position_t position;
    std::uint64_t row{};
};

auto validate_bgm_stroke_lane(const chart_document_t& chart, object_id_t lane,
                              document_command_result_t& result) -> bool {
    if (std::ranges::find(chart.bgm_source_lanes, lane, &bgm_source_lane_t::id) ==
        chart.bgm_source_lanes.end()) {
        reject(result, diagnostic_code_t::invalid_id, "BGM stroke refers to an unknown source lane");
        return false;
    }
    return true;
}

auto has_bms_wav_identity(const resource_entry_t& resource) -> bool {
    return std::ranges::any_of(resource.target_identities, [](const auto& identity) {
        return identity.family == format_family_t::bms && identity.namespace_name == "WAV";
    });
}

auto validate_bgm_stroke_resource(const song_document_t& document, const chart_document_t& chart,
                                  std::optional<resource_id_t> id,
                                  document_command_result_t& result) -> bool {
    const auto entry = id ? std::ranges::find(document.resources, *id, &resource_entry_t::id)
                          : document.resources.end();
    if (entry == document.resources.end()) {
        reject(result, diagnostic_code_t::invalid_id,
               "BGM draw requires a sound from the catalog");
        return false;
    }
    if (entry->missing) {
        reject(result, diagnostic_code_t::dangling_resource,
               "cannot place a resource with a missing source");
        return false;
    }
    const auto audio = document.find_audio_asset(entry->asset);
    if ((!has_role(*entry, resource_role_t::bgm) && !has_role(*entry, resource_role_t::sample)) ||
        audio == nullptr) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "resource is incompatible with the requested placement");
        return false;
    }
    if (chart.source_family == format_family_t::bms && !has_bms_wav_identity(*entry) &&
        bms_wav_capacity(document, &chart).largest_free_run == 0) {
        reject(result, diagnostic_code_t::invalid_id,
               "BMS sound IDs are exhausted; this sound cannot be given an ID");
        return false;
    }
    return true;
}

auto resolve_bgm_stroke_cells(const measure_index_t& index,
                              std::span<const local_position_t> targets,
                              document_command_result_t& result)
    -> std::optional<std::vector<bgm_stroke_cell_t>> {
    std::vector<bgm_stroke_cell_t> cells;
    cells.reserve(targets.size());
    std::set<std::uint64_t> seen;
    for (const auto& position : targets) {
        const auto row = index.row_of(position);
        if (!row) {
            reject(result, diagnostic_code_t::row_out_of_range,
                   "BGM stroke row is outside the chart");
            return std::nullopt;
        }
        if (seen.insert(*row).second) cells.push_back({position, *row});
    }
    return cells;
}

auto bgm_stroke_lane_events(const chart_document_t& chart, const measure_index_t& index,
                            object_id_t lane) -> std::map<std::uint64_t, const bgm_event_t*> {
    std::map<std::uint64_t, const bgm_event_t*> occupied;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events) {
            const auto row = event.source_lane == lane ? index.row_of(event.position)
                                                       : std::nullopt;
            if (row) occupied.emplace(*row, &event);
        }
    return occupied;
}

auto commit_bgm_stroke_erase(document_command_transaction_t& transaction, std::size_t chart_offset,
                             const measure_index_t& index, object_id_t lane,
                             std::span<const bgm_stroke_cell_t> cells)
    -> document_command_result_t {
    const auto& source = transaction.source_document();
    document_command_result_t unchanged{.revision = source.revision, .diagnostics = {}};
    std::set<std::uint64_t> rows;
    for (const auto& cell : cells) rows.insert(cell.row);
    auto& proposed = transaction.document();
    std::size_t removed{};
    for (auto& measure : proposed.charts[chart_offset].measures)
        removed += measure.bgm_events.erase_if([&](const auto& event) {
            const auto row = event.source_lane == lane && !event.sound_channel_event
                                 ? index.row_of(event.position) : std::nullopt;
            return row && rows.contains(*row);
        });
    if (!removed) return unchanged;
    return transaction.commit("Erase BGM events");
}

auto commit_bgm_stroke_draw(document_command_transaction_t& transaction, std::size_t chart_offset,
                            const measure_index_t& index, object_id_t lane, resource_id_t sound,
                            std::span<const bgm_stroke_cell_t> cells)
    -> document_command_result_t {
    const auto& source = transaction.source_document();
    document_command_result_t unchanged{.revision = source.revision, .diagnostics = {}};
    const auto& chart_source = source.charts[chart_offset];
    const auto occupied = bgm_stroke_lane_events(chart_source, index, lane);
    std::vector<bgm_stroke_cell_t> additions;
    for (const auto& cell : cells) {
        const auto found = occupied.find(cell.row);
        if (found == occupied.end()) additions.push_back(cell);
        else if (found->second->sound != std::optional{sound}) {
            reject(unchanged, diagnostic_code_t::collision,
                   "a different sound already occupies this BGM lane and row");
            return unchanged;
        }
    }
    if (additions.empty()) return unchanged;
    const auto first_id = reserve_stroke_object_ids(chart_source, additions.size(), "BGM", unchanged);
    if (!first_id) return unchanged;
    auto& proposed = transaction.document();
    auto& chart = proposed.charts[chart_offset];
    const auto layers = resolve_placement_layers(chart, std::nullopt, sound);
    auto next_id = *first_id;
    for (const auto& cell : additions) {
        const auto measure = chart.find_measure(cell.position.measure);
        if (measure == nullptr) {
            reject(unchanged, diagnostic_code_t::invalid_measure,
                   "BGM stroke measure is missing");
            return unchanged;
        }
        measure->bgm_events.push_back({.id = object_id_t{next_id++}, .position = cell.position,
            .source_lane = lane, .sound = sound, .sound_channel_event = std::nullopt,
            .structural_slot = 0, .branch = std::nullopt, .provenance = {},
            .semantic_layers = layers});
    }
    return transaction.commit("Draw BGM events");
}

} // namespace

namespace {
auto commit_scoped_bgm_stroke(document_command_transaction_t& transaction, chart_id_t difficulty,
    const chart_document_t& chart, const measure_index_t& index, object_id_t lane,
    std::span<const bgm_stroke_cell_t> cells, std::optional<resource_id_t> resource,
    bool erase) -> document_command_result_t {
    const auto occupied = bgm_stroke_lane_events(chart, index, lane);
    std::vector<object_id_t> removals;
    std::vector<bms_native_event_t> additions;
    for (const auto& cell : cells) {
        const auto found = occupied.find(cell.row);
        if (erase && found != occupied.end()) removals.push_back(found->second->id);
        if (erase) continue;
        if (found != occupied.end()) {
            if (found->second->sound != resource)
                return transaction.reject(diagnostic_code_t::collision,
                    "A different sound occupies this scoped BGM lane and row.");
        } else additions.push_back(bgm_event_t{.position = cell.position, .source_lane = lane, .sound = resource});
    }
    return commit_native_stroke(transaction, difficulty, removals, additions, "Paint BGM events");
}

auto run_apply_bgm_stroke(document_command_transaction_t& transaction,
                      chart_id_t chart_id, object_id_t source_lane,
                      std::optional<resource_id_t> resource,
                      std::span<const local_position_t> targets, bool erase)
    -> document_command_result_t {
    const auto& source = transaction.source_document();
    document_command_result_t result{.revision = source.revision, .diagnostics = {}};
    const auto* source_chart = admit_stroke_chart(source, chart_id, targets.size(), "BGM", result);
    if (!source_chart) return result;
    const auto* scoped_owner = source.find_bms_program(chart_id);
    const auto projection = read_owner_projection(scoped_owner);
    const auto& catalog = projection->value && resource ? catalog_of_sound(*resource, projection->value->song(), source) : source;
    if (source_chart->source_family == format_family_t::bmson)
        return apply_bmson_packed_stroke(transaction, chart_id, source_lane,
                                         resource, targets, erase);
    if (!validate_bgm_stroke_lane(*source_chart, source_lane, result)) return result;
    if (!erase && !validate_bgm_stroke_resource(catalog, *source_chart, resource, result))
        return result;
    const auto built = measure_index_t::from(*source_chart);
    if (!built) {
        reject(result, diagnostic_code_t::invalid_measure, "BGM stroke chart index is invalid");
        return result;
    }
    const auto cells = resolve_bgm_stroke_cells(*built, targets, result);
    if (!cells || cells->empty()) return result;
    if (scoped_owner)
        return commit_scoped_bgm_stroke(transaction, chart_id, *source_chart, *built, source_lane, *cells, resource, erase);
    const auto chart_offset = static_cast<std::size_t>(source_chart - source.charts.data());
    return erase ? commit_bgm_stroke_erase(transaction, chart_offset, *built, source_lane, *cells)
                 : commit_bgm_stroke_draw(transaction, chart_offset, *built, source_lane, *resource,
                                          *cells);
}



} // namespace

auto apply_bgm_stroke(document_command_transaction_t& transaction,
                      chart_id_t chart_id, object_id_t source_lane,
                      std::optional<resource_id_t> resource,
                      std::span<const local_position_t> targets, bool erase)
    -> document_command_result_t {
    if (!transaction.is_ready()) return transaction.finish_without_commit();
    return transaction.finish_with(run_apply_bgm_stroke(transaction, chart_id, source_lane, resource, targets, erase));
}

auto apply_bgm_stroke(document_history_t& history,
                      chart_id_t chart_id, object_id_t source_lane,
                      std::optional<resource_id_t> resource,
                      std::span<const local_position_t> targets, bool erase)
    -> document_command_result_t {
    auto transaction = document_command_transaction_t(history);
    return apply_bgm_stroke(transaction, chart_id, source_lane, resource, targets, erase);
}

auto is_branch_bgm_event(const chart_document_t& chart, const bgm_event_t& event) -> bool {
    return event.sound_channel_event || event.branch ||
        (event.provenance.family == format_family_t::bms &&
         !event.provenance.source_spelling.empty() &&
         branch_source_orders(chart).contains(event.provenance.source_order));
}

auto occupied_bgm_lanes_at(const chart_document_t& chart, local_position_t position,
                           object_id_t except) -> std::unordered_set<std::uint64_t> {
    std::unordered_set<std::uint64_t> occupied;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events)
            if (event.id != except && event.position == position)
                occupied.insert(event.source_lane.value);
    return occupied;
}

auto create_bgm_source_lane(chart_document_t& chart, document_command_result_t& result)
    -> object_id_t {
    const auto new_id = next_chart_object_id(chart, default_maximum_chart_objects).id;
    if (!new_id || chart.bgm_source_lanes.size() >= default_maximum_chart_objects) {
        reject(result, diagnostic_code_t::invalid_id, "BGM source lane ID space is exhausted");
        return {};
    }
    std::size_t order{};
    for (const auto& lane : chart.bgm_source_lanes) {
        if (lane.source_order == std::numeric_limits<std::size_t>::max()) {
            reject(result, diagnostic_code_t::invalid_id,
                   "BGM source lane order space is exhausted");
            return {};
        }
        order = std::max(order, lane.source_order + 1);
    }
    const object_id_t id = *new_id;
    chart.bgm_source_lanes.push_back({.id = id,
        .name = "BGM " + std::to_string(chart.bgm_source_lanes.size() + 1),
        .source_order = order});
    return id;
}

namespace {
auto bgm_destination_lane(const chart_document_t& chart, object_id_t preferred,
    local_position_t position, object_id_t event) -> attempt_t<object_id_t> {
    const auto start_lane = std::ranges::find(chart.bgm_source_lanes, preferred, &bgm_source_lane_t::id);
    if (start_lane == chart.bgm_source_lanes.end()) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "BGM move source lane is missing")}};
    const auto occupied = occupied_bgm_lanes_at(chart, position, event);
    std::vector<const bgm_source_lane_t*> lanes;
    for (const auto& lane : chart.bgm_source_lanes) lanes.push_back(&lane);
    std::ranges::sort(lanes, [](const auto* left, const auto* right) {
        return std::tie(left->source_order, left->id.value) < std::tie(right->source_order, right->id.value);
    });
    const auto start = std::ranges::find(lanes, &*start_lane);
    for (auto current = start; current != lanes.end(); ++current)
        if (!occupied.contains((*current)->id.value)) return {.value = (*current)->id};
    return {.value = object_id_t{}};
}
auto plan_bgm_event_move(const chart_document_t& chart, const move_bgm_event_action_t& action)
    -> attempt_t<bgm_event_t> {
    const auto index = measure_index_t::from(chart);
    if (!index) return {.diagnostics = index.error()};
    const auto snapped = snap_move_destination(chart, *index, action.position, action.snap, "BGM");
    if (!snapped.value) return {.diagnostics = snapped.diagnostics};
    const auto position = *snapped.value;
    const auto* original = chart.find_bgm_event(action.event);
    if (!original) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "BGM move event no longer exists")}};
    if (is_branch_bgm_event(chart, *original)) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature, "BGM move requires an ordinary root event")}};
    auto value = *original;
    if (value.end) {
        value.end = translate_bgm_end(*index, original->position, position, *value.end);
        if (!value.end) return {.diagnostics = {error(diagnostic_code_t::row_out_of_range, "BGM move would place its end outside the chart")}};
    }
    const auto lane = bgm_destination_lane(chart, action.source_lane ? action.source_lane : original->source_lane, position, action.event);
    if (!lane.value) return {.diagnostics = lane.diagnostics};
    if (position == original->position && *lane.value == original->source_lane) return {.value = *original};
    value.position = position; value.source_lane = *lane.value; value.structural_slot = 0; value.provenance = {};
    return {.value = std::move(value)};
}
auto apply_bgm_move(chart_document_t& chart, bgm_event_t value) -> attempt_t<document_edit_effect_t> {
    const auto* previous = chart.find_bgm_event(value.id);
    if (!previous) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "BGM move event no longer exists")}};
    if (*previous == value) return {.value = document_edit_effect_t{}};
    for (auto& measure : chart.measures) measure.bgm_events.erase_if([&](const auto& event) { return event.id == value.id; });
    chart.find_measure(value.position.measure)->bgm_events.push_back(std::move(value));
    return {.value = document_edit_effect_t{.changed = true, .command_label = "Move BGM event"}};
}
} // namespace
namespace {
// A BMS program edits the event inside the chart of the branch that owns it, so an event in an
// #IF block stays there. The visible chart only decides whether a new BGM column is needed first.
auto stage_scoped_bgm_event_move(document_command_transaction_t& transaction, const chart_document_t& visible,
                                 move_bgm_event_action_t action) -> attempt_t<document_edit_effect_t> {
    if (visible.find_bgm_event(action.event)) {
        const auto preview = plan_bgm_event_move(visible, action);
        if (preview.value && !preview.value->source_lane) {
            const auto column = transaction.stage_bms_bgm_column(action.chart);
            if (!column.value || !column.ok()) return {.diagnostics = column.diagnostics};
            action.source_lane = *column.value;
        }
    }
    return transaction.stage_bms_native_edit(action.chart, action.event,
        [&](chart_document_t& chart) -> attempt_t<bms_native_edit_effect_t> {
            auto plan = plan_bgm_event_move(chart, action);
            if (!plan.value || !plan.ok()) return {.diagnostics = plan.diagnostics};
            if (!plan.value->source_lane)
                return {.diagnostics = {error(diagnostic_code_t::collision,
                    "Every BGM column is taken at that row. Add a BGM column first.")}};
            const auto changed = apply_bgm_move(chart, *plan.value);
            if (!changed.value || !changed.ok()) return {.diagnostics = changed.diagnostics};
            return {.value = bms_native_edit_effect_t{.effect = *changed.value, .event = *plan.value}};
        });
}

} // namespace
auto stage_bgm_event_move(document_command_transaction_t& transaction, const move_bgm_event_action_t& action)
    -> attempt_t<document_edit_effect_t> {
    const auto* source = transaction.read_chart(action.chart);
    if (!source || !action.event) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "BGM move chart or event is missing")}};
    if (transaction.has_bms_program(action.chart)) return stage_scoped_bgm_event_move(transaction, *source, action);
    auto plan = plan_bgm_event_move(*source, action);
    if (!plan.value || !plan.ok()) return {.diagnostics = plan.diagnostics};
    return transaction.stage(action.chart, "BGM move chart is missing", [&](chart_document_t& chart, song_document_t&) -> attempt_t<document_edit_effect_t> {
        if (!plan.value->source_lane) {
            plan.value->source_lane = create_bgm_source_lane(chart, transaction.outcome());
            if (!plan.value->source_lane) return {.diagnostics = transaction.outcome().diagnostics};
        }
        return apply_bgm_move(chart, std::move(*plan.value));
    });
}
namespace {
auto plan_bga_event_move(const song_document_t& catalog, const chart_document_t& chart,
    const move_bga_event_action_t& action) -> attempt_t<bga_event_t> {
    const auto found = std::ranges::find(chart.bga_events, action.event, &bga_event_t::id);
    if (found == chart.bga_events.end()) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "BGA move event no longer exists")}};
    if (!editor_bga_lane_index(found->kind)) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature, "This visual event has no editable BGA lane")}};
    const auto index = measure_index_t::from(chart);
    if (!index) return {.diagnostics = index.error()};
    const auto snapped = snap_move_destination(chart, *index, action.position, action.snap, "BGA");
    if (!snapped.value) return {.diagnostics = snapped.diagnostics};
    const auto position = *snapped.value;
    document_command_result_t validation;
    const auto kind = resolve_bga_resource_kind(catalog, found->resource, action.bga_kind.value_or(found->kind), validation);
    if (!kind) return {.diagnostics = std::move(validation.diagnostics)};
    auto value = *found;
    value.position = position; value.kind = *kind;
    return {.value = std::move(value)};
}
auto stage_bga_event_move(document_command_transaction_t& transaction, const move_bga_event_action_t& action)
    -> attempt_t<document_edit_effect_t> {
    const auto* source = transaction.read_chart(action.chart);
    if (!source || !action.event) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "BGA move chart or event is missing")}};
    const auto* owner = transaction.current_document().find_bms_program(action.chart);
    const auto projection = read_owner_projection(owner, source->bms_authoring_chart);
    const auto& catalog = projection->value ? projection->value->song() : transaction.current_document();
    auto plan = plan_bga_event_move(catalog, *source, action);
    if (!plan.value || !plan.ok()) return {.diagnostics = plan.diagnostics};
    auto apply = [&](chart_document_t& chart) -> attempt_t<document_edit_effect_t> {
        const auto found = std::ranges::find(chart.bga_events, action.event, &bga_event_t::id);
        if (found == chart.bga_events.end()) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "BGA move event no longer exists")}};
        if (*found == *plan.value) return {.value = document_edit_effect_t{}};
        *found = *plan.value;
        return {.value = document_edit_effect_t{.changed = true, .command_label = "Move BGA event"}};
    };
    if (owner) return transaction.stage_bms_native_edit(action.chart, action.event,
        [&](chart_document_t& chart) -> attempt_t<bms_native_edit_effect_t> {
            const auto changed = apply(chart);
            if (!changed.value || !changed.ok()) return {.diagnostics = changed.diagnostics};
            return {.value = bms_native_edit_effect_t{.effect = *changed.value, .event = *plan.value}};
        });
    return transaction.stage(action.chart, "BGA move chart is missing", [&](chart_document_t& chart, song_document_t&) { return apply(chart); });
}
} // namespace

auto apply_bgm_event_move(document_history_t& history, const move_bgm_event_action_t& action) -> document_command_result_t {
    return apply_in_history(history, action, stage_bgm_event_move);
}
auto apply_bga_event_move(document_history_t& history, const move_bga_event_action_t& action) -> document_command_result_t {
    return apply_in_history(history, action, stage_bga_event_move);
}

namespace {
template<class Edit> auto stage_virtual_bms_edit(document_command_transaction_t& transaction,
    chart_id_t id, std::uint64_t row, snap_grid_t snap, Edit edit) -> attempt_t<document_edit_effect_t> {
    const auto* source = transaction.read_chart(id);
    if (!source || source->source_family != format_family_t::bms)
        return {.diagnostics = {error(diagnostic_code_t::invalid_id, "Virtual placement requires a BMS chart")}};
    const auto built = build_virtual_canvas(*source);
    if (const auto* failure = std::get_if<diagnostic_list_t>(&built)) return {.diagnostics = *failure};
    const auto& canvas = std::get<virtual_canvas_t>(built);
    const auto snapped = snap_canvas_row_or_exact(*source, canvas.authored_index, row, snap, canvas.total_rows);
    const auto destination = snapped ? canvas.measure_containing(*snapped) : std::nullopt;
    if (!destination || destination->authored || destination->number >= bms_addressable_measure_count)
        return {.diagnostics = {error(diagnostic_code_t::row_out_of_range, "Virtual placement requires an unmaterialized BMS measure")}};
    attempt_t<document_edit_effect_t> extent;
    if (transaction.has_bms_program(id)) extent = transaction.stage_bms_measure_extent(id, destination->number + 1);
    else extent = transaction.stage(id, "Virtual placement chart is missing", [&](chart_document_t& chart, song_document_t&) -> attempt_t<document_edit_effect_t> {
        if (!extend_chart_to_row(chart, *snapped)) return {.diagnostics = {error(diagnostic_code_t::invalid_measure, "Virtual measure extent exceeds the configured limits")}};
        return {.value = document_edit_effect_t{.changed = true}};
    });
    if (!extent.value || !extent.ok()) return extent;
    const auto* chart = transaction.read_chart(id);
    return edit(local_position_t{chart->measures[destination->number].id, *snapped - destination->begin_row});
}
}
auto apply_virtual_bms_resource_placement(document_history_t& history,
    const place_virtual_bms_resource_action_t& action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    auto staged = stage_virtual_bms_edit(transaction, action.chart, action.canvas_row, action.snap,
        [&](local_position_t position) { return stage_resource_placement(transaction,
            {.chart = action.chart, .resource = action.resource, .position = position, .lane = action.lane,
                .source_lane = action.source_lane, .kind = action.kind, .semantic_layers = action.semantic_layers, .bga_kind = action.bga_kind}); });
    if (staged.value) staged.value->command_label = "Place resource in virtual BMS measure";
    return transaction.finish_execution(std::move(staged));
}
auto apply_virtual_bms_bgm_event_move(document_history_t& history,
    const move_virtual_bms_bgm_event_action_t& action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    auto staged = stage_virtual_bms_edit(transaction, action.chart, action.canvas_row, action.snap,
        [&](local_position_t position) { return stage_bgm_event_move(transaction,
            {.chart = action.chart, .event = action.event, .position = position, .source_lane = action.source_lane}); });
    if (staged.value) staged.value->command_label = "Move BGM event into virtual BMS measure";
    return transaction.finish_execution(std::move(staged));
}
auto apply_virtual_bms_bga_event_move(document_history_t& history,
    const move_virtual_bms_bga_event_action_t& action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    auto staged = stage_virtual_bms_edit(transaction, action.chart, action.canvas_row, action.snap,
        [&](local_position_t position) { return stage_bga_event_move(transaction,
            {.chart = action.chart, .event = action.event, .position = position, .bga_kind = action.bga_kind}); });
    if (staged.value) staged.value->command_label = "Move BGA event into virtual BMS measure";
    return transaction.finish_execution(std::move(staged));
}

auto next_eligible_placement_resource(const song_document_t& document,
                                      resource_id_t current, resource_role_t role)
    -> std::optional<resource_id_t> {
    if (!current || (role != resource_role_t::sample && role != resource_role_t::bgm &&
                     role != resource_role_t::bga)) {
        return std::nullopt;
    }
    const auto start = std::ranges::find(document.resources, current, &resource_entry_t::id);
    if (start == document.resources.end()) {
        return std::nullopt;
    }
    for (auto it = start + 1; it != document.resources.end(); ++it) {
        if (it->missing || !it->id || !it->asset ||
            std::ranges::find(it->roles, role) == it->roles.end()) {
            continue;
        }
        const auto valid_asset = role == resource_role_t::bga
            ? std::ranges::any_of(document.visual_assets, [&](const auto& asset) {
                  return asset.id == it->asset && asset.kind == asset_kind_t::image;
              })
            : std::ranges::any_of(document.audio_assets, [&](const auto& asset) {
                  return asset.id == it->asset;
              });
        if (valid_asset) {
            return it->id;
        }
    }
    return std::nullopt;
}

auto stage_bms_resource_declaration(document_command_transaction_t& transaction,
    const bms_program_edit_target_t& target, bms_resource_declaration_t declaration)
    -> attempt_t<document_edit_effect_t> {
    const auto id = transaction.next_bms_program_item_id();
    if (!id) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "Scoped resource identities are exhausted.")}};
    return transaction.stage(bms_program_content_edit_batch_t{.target = target,
        .edits = {bms_program_content_insert_t{.item = {.id = *id, .value = std::move(declaration)}}},
        .label = "Assign BMS resource"});
}

namespace {
auto make_catalog_resource(const song_document_t& document, const create_resource_action_t& action)
    -> attempt_t<resource_entry_t> {
    document_command_result_t result{.revision = document.revision, .diagnostics = {}};
    if (document.resources.size() >= 100'000 || !text_util::is_valid_bounded_text(action.name, 255)) {
        reject(result, diagnostic_code_t::invalid_resolution,
               "resource catalog is full or the resource name is invalid");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    const auto audio_role = action.role == resource_role_t::sample ||
                            action.role == resource_role_t::bgm;
    const auto visual_role = action.role == resource_role_t::bga;
    if (!audio_role && !visual_role) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "resource creation requires a Sample, BGM, or BGA role");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    const auto audio = document.find_audio_asset(action.asset);
    const auto visual =
        std::ranges::find(document.visual_assets, action.asset, &visual_asset_t::id);
    if (!action.asset || (audio_role && audio == nullptr) ||
        (visual_role && visual == document.visual_assets.end())) {
        reject(result, diagnostic_code_t::dangling_asset,
               "resource creation requires a registered asset of the selected type");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    const auto id = id_ceiling_t<resource_id_t>::from(document).next();
    if (!id) {
        reject(result, diagnostic_code_t::invalid_id, "resource ID space is exhausted");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    auto name = action.name;
    if (name.empty()) {
        const auto& source_path = audio_role ? audio->source_path : visual->source_path;
        name = source_path.filename().generic_string();
    }
    if (!text_util::is_valid_bounded_text(name, 255)) {
        reject(result, diagnostic_code_t::invalid_resolution,
               "resource source filename exceeds the bounded name limit");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    resource_entry_t resource{.id = *id,
                              .name = std::move(name),
                              .asset = action.asset,
                              .roles = {action.role},
                              .target_identities = {},
                              .missing = false,
                              .provenance = {}};
    if (action.allocate_bms_identifier) {
        const auto identity = next_bms_resource_identity(document, visual_role);
        if (!identity) {
            reject(result, diagnostic_code_t::invalid_resolution,
                   "BMS resource namespace has no free nonzero identifier");
            return {.diagnostics = std::move(result.diagnostics)};
        }
        resource.target_identities.push_back(*identity);
    }
    return {.value = std::move(resource)};
}
auto stage_catalog_resource(document_command_transaction_t& transaction,
    const create_resource_action_t& action, std::optional<bms_program_target_key_t> selection)
    -> attempt_t<document_edit_effect_t> {
    auto resource = make_catalog_resource(transaction.current_document(), action);
    if (!resource.value || !resource.ok()) return {.diagnostics = std::move(resource.diagnostics)};
    const auto identity = resource.value->target_identities.empty() ? std::optional<target_resource_identity_t>{}
        : std::optional{resource.value->target_identities.front()};
    const auto id = resource.value->id;
    transaction.document().resources.push_back(std::move(*resource.value));
    if (identity && !transaction.current_document().prepared_bms_programs.empty()) {
        if (!selection) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
            "Select a scoped Chart before assigning a BMS resource identifier.")}};
        const auto target = transaction.bms_target(selection->difficulty);
        if (!target) return {.diagnostics = {error(diagnostic_code_t::invalid_id, target.error().message)}};
        const auto staged = stage_bms_resource_declaration(transaction, *target,
            {.name_space = identity->namespace_name == "BMP" ? bms_resource_namespace_t::bmp : bms_resource_namespace_t::wav,
                .identifier = identity->identifier, .resource = id});
        if (!staged.value || !staged.ok()) return staged;
    }
    return {.value = document_edit_effect_t{.changed = true, .command_label = "Create resource"}};
}
}
auto apply_resource_creation(document_history_t& history,
    const create_resource_action_t& action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    return transaction.finish_execution(stage_catalog_resource(transaction, action, history.bms_edit_target));
}

auto has_resource_asset_capacity(const song_document_t& document) -> bool {
    return document.audio_assets.size() + document.visual_assets.size() + document.midi_assets.size() < 100'000;
}

auto next_resource_asset_id(const song_document_t& document) -> std::optional<asset_id_t> {
    if (!has_resource_asset_capacity(document)) return std::nullopt;
    return id_ceiling_t<asset_id_t>::from(document).next();
}

// Whether `relative` is a safe path that names the same file as the absolute `source`.
auto names_project_file(const std::filesystem::path& source, const std::filesystem::path& relative) -> bool {
    if (!is_safe_relative_path(relative) || relative.filename().empty()) return false;
    auto from_end = source;
    for (auto rest = relative; !rest.empty(); rest = rest.parent_path(), from_end = from_end.parent_path())
        if (rest.filename() != from_end.filename()) return false;
    return true;
}

auto validate_part_import(const import_resource_asset_action_t& action, const std::filesystem::path& name,
                          document_command_result_t& result) -> bool {
    if (action.part->is_valid() && is_safe_relative_path(name) && !name.filename().empty() &&
        text_util::is_valid_bounded_text(name.generic_string(), 4096) && !action.copied_project_relative_path &&
        !action.expected_new_asset_id && !action.project_path)
        return true;
    reject(result, diagnostic_code_t::invalid_id, "a slice needs a project-relative name and a stretch of a file");
    return false;
}

auto validate_import_source_paths(const import_resource_asset_action_t& action,
                                  document_command_result_t& result)
    -> std::optional<std::pair<std::filesystem::path, std::optional<std::filesystem::path>>> {
    const auto path = action.source_path.lexically_normal();
    if (action.part) {
        if (!validate_part_import(action, path, result)) return std::nullopt;
        return std::pair{path, std::optional{path}};
    }
    const auto text = path.generic_string();
    if (!path.is_absolute() || path.filename().empty() || !text_util::is_valid_bounded_text(text, 4096)) {
        reject(result, diagnostic_code_t::invalid_id,
               "resource import requires a bounded absolute source file path");
        return std::nullopt;
    }
    if ((action.copied_project_relative_path || action.expected_new_asset_id) &&
        (!action.expected_new_asset_id || !*action.expected_new_asset_id)) {
        reject(result, diagnostic_code_t::invalid_id,
               "copied import requires a valid reserved asset ID");
        return std::nullopt;
    }
    if (action.project_path) {
        const auto relative = action.project_path->lexically_normal();
        if (action.copied_project_relative_path || !names_project_file(path, relative)) {
            reject(result, diagnostic_code_t::invalid_id, "project import path does not name its source file");
            return std::nullopt;
        }
        return std::pair{path, std::optional{relative}};
    }
    std::optional<std::filesystem::path> copied;
    if (action.copied_project_relative_path) {
        const auto candidate = action.copied_project_relative_path->lexically_normal();
        const auto copied_text = candidate.generic_string();
        if (!is_safe_relative_path(candidate) || candidate.filename().empty() ||
            !text_util::is_valid_bounded_text(copied_text, 4096) ||
            candidate.parent_path() != "assets" ||
            !candidate.filename().string().starts_with(
                std::to_string(action.expected_new_asset_id->value) + "-")) {
            reject(result, diagnostic_code_t::invalid_id,
                   "copied import path must be a safe ID-prefixed project asset path");
            return std::nullopt;
        }
        copied = candidate;
    }
    return std::pair{path, copied};
}

auto validate_import_source_geometry(const import_resource_asset_action_t& action,
                                     document_command_result_t& result) -> bool {
    const bool audio = action.role == resource_role_t::sample || action.role == resource_role_t::bgm;
    const bool visual = action.role == resource_role_t::bga;
    if ((!audio && !visual) || (audio && (!action.audio_stream || action.image_geometry)) ||
        (visual && (!action.image_geometry || action.audio_stream))) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "resource import role and decoded source type do not match");
        return false;
    }
    if ((audio && (action.audio_stream->sample_rate == 0 || action.audio_stream->channels == 0 ||
                   action.audio_stream->channels > 32)) ||
        (visual && (action.image_geometry->first == 0 || action.image_geometry->second == 0 ||
                    action.image_geometry->first > 16'384 || action.image_geometry->second > 16'384))) {
        reject(result, diagnostic_code_t::invalid_resolution,
               "resource import decoded source geometry is invalid");
        return false;
    }
    return true;
}

auto find_registered_import_asset(const song_document_t& document,
                                 const import_resource_asset_action_t& action,
                                 const std::filesystem::path& path,
                                 bool audio_role, bool visual_role) -> asset_id_t {
    if (action.part) return {};
    if (audio_role && !action.copied_project_relative_path) {
        const auto found = std::ranges::find_if(document.audio_assets, [&](const auto& item) {
            return item.source_path.lexically_normal() == path;
        });
        return found == document.audio_assets.end() ? asset_id_t{} : found->id;
    }
    if (visual_role && !action.copied_project_relative_path) {
        const auto found = std::ranges::find_if(document.visual_assets, [&](const auto& item) {
            return item.kind == asset_kind_t::image && item.source_path.lexically_normal() == path;
        });
        return found == document.visual_assets.end() ? asset_id_t{} : found->id;
    }
    return {};
}

auto append_imported_asset(song_document_t& document, const import_resource_asset_action_t& action,
                           const std::filesystem::path& source, asset_id_t& asset,
                           document_command_result_t& result) -> bool {
    const auto next_id = next_resource_asset_id(document);
    if (!next_id) {
        reject(result, diagnostic_code_t::invalid_resolution,
               "resource import asset catalog is full or IDs are exhausted");
        return false;
    }
    asset = *next_id;
    if (action.expected_new_asset_id && asset != *action.expected_new_asset_id) {
        reject(result, diagnostic_code_t::invalid_id,
               "reserved asset ID changed before copied import could commit");
        return false;
    }
    if ((action.copied_project_relative_path || action.project_path || action.part) &&
        (std::ranges::any_of(document.audio_assets, [&](const auto& item) {
             return item.source_path.lexically_normal() == source;
         }) || std::ranges::any_of(document.visual_assets, [&](const auto& item) {
             return item.source_path.lexically_normal() == source;
         }))) {
        reject(result, diagnostic_code_t::invalid_id,
               "copied import path is already registered to another asset");
        return false;
    }
    if (action.role == resource_role_t::sample || action.role == resource_role_t::bgm)
        document.audio_assets.push_back({.id = asset, .source_path = source,
            .stream = *action.audio_stream, .waveform_cache_path = std::nullopt, .part = action.part});
    else
        document.visual_assets.push_back({.id = asset, .kind = asset_kind_t::image,
            .source_path = source, .width = action.image_geometry->first,
            .height = action.image_geometry->second});
    return true;
}

void reject_overlong_audio(document_command_result_t& result) {
    reject(result, diagnostic_code_t::invalid_measure,
           "imported audio exceeds the chart's timing or measure limits");
}

// A BGM added to an imported chart that already has a timed song is one more sound in it, so that
// chart keeps its measures.
auto extend_charts_to_added_bgm(song_document_t& document, const audio_stream_info_t& stream,
                                document_command_result_t& result) -> bool {
    for (auto& chart : document.charts) {
        if ((chart.source_family == format_family_t::native_project || chart.virtual_tail_measures != 0) &&
            !extend_chart_to_audio_end(chart, stream)) {
            reject_overlong_audio(result);
            return false;
        }
    }
    return true;
}

// The first catalog entry with the Music role whose asset is audio; exports and
// the transport treat it as the song's main audio.
auto find_primary_music_resource(const song_document_t& document)
    -> std::vector<resource_entry_t>::const_iterator {
    return std::ranges::find_if(document.resources, [&](const resource_entry_t& resource) {
        return std::ranges::find(resource.roles, resource_role_t::music) != resource.roles.end() &&
               document.find_audio_asset(resource.asset) !=
                   nullptr;
    });
}

auto import_primary_music(document_history_t& history,
    const import_resource_asset_action_t& action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    const auto imported = stage_resource_asset_import(transaction, action, history.bms_edit_target);
    if (!imported.value || !imported.ok()) return transaction.finish_execution(imported);
    const auto staged = transaction.stage([](song_document_t& document) -> attempt_t<document_edit_effect_t> {
        auto& roles = document.resources.back().roles;
        if (std::ranges::find(roles, resource_role_t::music) == roles.end()) roles.insert(roles.begin(), resource_role_t::music);
        return {.value = document_edit_effect_t{.changed = true, .command_label = "Set song audio"}};
    });
    return transaction.finish_execution(staged);
}

// Repoints the existing music asset so every resource and event that plays the
// song keeps its reference.
auto relink_primary_music(document_history_t& history, const resource_entry_t& music,
                          const std::filesystem::path& source,
                          const import_resource_asset_action_t& action)
    -> document_command_result_t {
    document_command_result_t result{.revision = history.document.revision, .diagnostics = {}};
    auto transaction = document_command_transaction_t(history);
    auto& proposed = transaction.document();
    const auto asset = proposed.find_audio_asset(music.asset);
    if (!asset->part && asset->source_path.lexically_normal() == source) return result;
    asset->source_path = source;
    asset->part.reset();
    asset->stream = *action.audio_stream;
    asset->waveform_cache_path.reset();
    if (!action.name.empty()) {
        const auto resource = std::ranges::find(proposed.resources, music.id, &resource_entry_t::id);
        resource->name = action.name;
    }
    if (!extend_charts_to_audio_end(proposed, *action.audio_stream)) {
        reject_overlong_audio(result);
        return result;
    }
    return transaction.commit("Replace song audio");
}

auto stage_resource_asset_import(document_command_transaction_t& transaction,
    const import_resource_asset_action_t& action, std::optional<bms_program_target_key_t> selection)
    -> attempt_t<document_edit_effect_t> {
    return transaction.stage([&](song_document_t& proposed) -> attempt_t<document_edit_effect_t> {
    document_command_result_t result{.revision = transaction.current_document().revision, .diagnostics = {}};
    const auto paths = validate_import_source_paths(action, result);
    if (!paths || !validate_import_source_geometry(action, result)) return {.diagnostics = std::move(result.diagnostics)};
    const auto& path = paths->first;
    const auto& registered_copy = paths->second;
    const auto audio_role = action.role == resource_role_t::sample || action.role == resource_role_t::bgm;
    const auto visual_role = action.role == resource_role_t::bga;
    const auto& document = transaction.current_document();
    auto asset = find_registered_import_asset(document, action, path, audio_role, visual_role);
    if (asset && action.expected_new_asset_id) {
        reject(result, diagnostic_code_t::invalid_id,
               "reserved import expected a new asset but the source is already registered");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    if (!asset) {
        if (!append_imported_asset(proposed, action, registered_copy.value_or(path), asset, result))
            return {.diagnostics = std::move(result.diagnostics)};
    }
    const auto created = stage_catalog_resource(transaction,
        {.asset = asset, .role = action.role, .name = action.name,
            .allocate_bms_identifier = action.allocate_bms_identifier}, selection);
    if (!created.value || !created.ok()) return created;
    if (action.role == resource_role_t::bgm &&
        !extend_charts_to_added_bgm(proposed, *action.audio_stream, result)) return {.diagnostics = std::move(result.diagnostics)};
    return {.value = document_edit_effect_t{.changed = true, .command_label = "Import resource asset"}};
    });
}
auto apply_resource_asset_import(document_history_t& history,
    const import_resource_asset_action_t& action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    return transaction.finish_execution(stage_resource_asset_import(transaction, action, history.bms_edit_target));
}

namespace {

auto wav_slot_from(std::string_view identifier) -> std::optional<bms_slot_t> {
    const auto slot = bms_slot_t::from(identifier);
    if (!slot || slot->is_zero()) return std::nullopt;
    return slot;
}

auto is_bms_wav_identity(const target_resource_identity_t& identity) -> bool {
    if (identity.family != format_family_t::bms || identity.namespace_name.size() != 3) return false;
    return text_util::ascii_iequal(identity.namespace_name, "WAV");
}

auto find_wav_slot_owner(const song_document_t& song, std::size_t value) -> bms_wav_slot_owner_t {
    bms_wav_slot_owner_t result;
    for (const auto& resource : song.resources) {
        const auto owns_slot = std::ranges::any_of(resource.target_identities, [value](const auto& id) {
            return bms_wav_slot_value(id) == value;
        });
        if (!owns_slot) continue;
        if (result.resource && result.resource != resource.id) result.ambiguous = true;
        else result.resource = resource.id;
    }
    return result;
}

auto replace_imported_resource_with_exact_slot(document_history_t& draft,
                                               bms_slot_t slot,
                                               document_command_result_t& result) -> bool {
    if (draft.document.resources.empty()) {
        reject(result, diagnostic_code_t::invalid_id,
               "WAV slot import did not create a sound resource");
        return false;
    }
    auto& resource = draft.document.resources.back();
    std::erase_if(resource.target_identities, [](const auto& identity) {
        return is_bms_wav_identity(identity);
    });
    resource.target_identities.push_back({format_family_t::bms, slot.to_text(), "WAV"});
    return true;
}

auto batch_slot_files(assign_bms_wav_slot_batch_action_t action,
                      std::size_t first_slot,
                      document_command_result_t& result)
    -> std::optional<std::vector<import_resource_asset_action_t>> {
    if (action.imported_files.empty() || action.imported_files.size() > bms_max_slot) {
        reject(result, diagnostic_code_t::invalid_id,
               "BMS WAV slot batch needs between 1 and 1295 files");
        return std::nullopt;
    }
    if (action.imported_files.size() - 1 > bms_max_slot - first_slot) {
        reject(result, diagnostic_code_t::invalid_id,
               "BMS WAV slot batch would continue beyond ZZ");
        return std::nullopt;
    }
    auto paths = std::unordered_set<std::string>{};
    for (const auto& file : action.imported_files) {
        const auto path = file.source_path.lexically_normal();
        if (!paths.insert(path.generic_string()).second) {
            reject(result, diagnostic_code_t::invalid_id,
                   "BMS WAV slot batch contains a duplicate input path");
            return std::nullopt;
        }
        if (file.role != resource_role_t::sample) {
            reject(result, diagnostic_code_t::unsupported_feature,
                   "BMS WAV slot batch requires sample imports");
            return std::nullopt;
        }
    }
    std::ranges::sort(action.imported_files, [](const auto& left, const auto& right) {
        const auto left_name = left.source_path.filename().generic_string();
        const auto right_name = right.source_path.filename().generic_string();
        if (natural_name_less(left_name, right_name)) return true;
        if (natural_name_less(right_name, left_name)) return false;
        return left.source_path.generic_string() < right.source_path.generic_string();
    });
    return std::move(action.imported_files);
}

auto batch_slot_owners(const song_document_t& document, std::size_t first_slot,
                       std::size_t count, bool confirm_replacements,
                       document_command_result_t& result)
    -> std::optional<std::vector<resource_id_t>> {
    auto owners = std::vector<resource_id_t>{};
    auto replaced = std::unordered_set<std::uint64_t>{};
    owners.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const auto owner = find_wav_slot_owner(document, first_slot + index);
        if (owner.ambiguous) {
            reject(result, diagnostic_code_t::invalid_id,
                   "a destination WAV slot is assigned to more than one sound");
            return std::nullopt;
        }
        if (owner.resource && !confirm_replacements) {
            reject(result, diagnostic_code_t::invalid_id,
                   "replacing occupied WAV slots requires explicit confirmation");
            return std::nullopt;
        }
        if (owner.resource && !replaced.insert(owner.resource.value).second) {
            reject(result, diagnostic_code_t::invalid_id,
                   "multiple destination WAV slots refer to the same sound");
            return std::nullopt;
        }
        owners.push_back(owner.resource);
    }
    return owners;
}

auto import_slot_batch_entry(document_history_t& draft, import_resource_asset_action_t file,
                             bms_slot_t slot, resource_id_t owner,
                             document_command_result_t& result) -> bool {
    file.allocate_bms_identifier = false;
    const auto imported = apply_resource_asset_import(draft, file);
    if (!imported) {
        result.diagnostics.insert(result.diagnostics.end(), imported.diagnostics.begin(),
                                  imported.diagnostics.end());
        return false;
    }
    if (!owner) return replace_imported_resource_with_exact_slot(
        draft, slot, result);
    const auto temporary = draft.document.resources.back();
    std::erase_if(draft.document.resources, [&temporary](const auto& resource) {
        return resource.id == temporary.id;
    });
    const auto target = std::ranges::find(draft.document.resources, owner,
                                          &resource_entry_t::id);
    if (target == draft.document.resources.end()) {
        reject(result, diagnostic_code_t::invalid_id,
               "an occupied WAV slot sound disappeared during batch import");
        return false;
    }
    target->asset = temporary.asset;
    target->missing = false;
    if (!file.name.empty()) target->name = file.name;
    return true;
}

} // namespace

namespace {
auto scoped_wav_resource(const song_document_t& document, std::string_view identifier)
    -> std::optional<resource_id_t> {
    for (const auto& resource : document.resources)
        for (const auto& identity : resource.target_identities)
            if (identity.namespace_name == "WAV" && identity.identifier == identifier) return resource.id;
    return std::nullopt;
}

auto stage_scoped_wav_import(document_command_transaction_t& transaction,
    std::optional<bms_program_target_key_t> selection, import_resource_asset_action_t file,
    std::string identifier, bool confirmed) -> attempt_t<document_edit_effect_t> {
    if (!selection || file.role != resource_role_t::sample) return {.diagnostics = {error(diagnostic_code_t::invalid_id,
        "WAV slot assignment requires a selected scoped Chart and a sample import.")}};
    const auto target = transaction.bms_target(selection->difficulty);
    if (!target) return {.diagnostics = {error(diagnostic_code_t::invalid_id, target.error().message)}};
    const auto* owner = transaction.current_document().find_bms_program(selection->difficulty);
    const auto projection = owner->read_current_projection(target->chart);
    if (!projection->value) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "Scoped resource view is unavailable.")}};
    identifier = text_util::ascii_upper(std::move(identifier));
    const auto ns = bms_resource_namespace_t::wav;
    const auto existing = scoped_wav_resource(projection->value->song(), identifier);
    if (existing && !confirmed) return {.diagnostics = {error(diagnostic_code_t::invalid_id,
        "Replacing an occupied WAV slot requires confirmation.")}};
    std::optional<bms_program_owner_t> existing_owner;
    if (existing) {
        const auto origins = projection->value->owners(existing->value);
        if (origins.empty() || origins.front().chart != target->chart)
            return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
                "Select the Chart owning the inherited WAV declaration before replacing it.")}};
        existing_owner = origins.front();
    }
    file.allocate_bms_identifier = false;
    const auto imported = stage_resource_asset_import(transaction, file, selection);
    if (!imported.value || !imported.ok()) return imported;
    // Rebinding a local declaration must not relink a shared catalog resource.
    const auto resource = transaction.current_document().resources.back().id;
    bms_resource_declaration_t declaration{.name_space = ns,
        .identifier = std::move(identifier), .resource = resource};
    if (existing_owner) return transaction.stage(bms_program_content_edit_batch_t{
        .target = *target,
        .edits = {bms_program_content_update_t{.owner = *existing_owner, .value = std::move(declaration)}},
        .label = "Replace BMS WAV slot sound"});
    return stage_bms_resource_declaration(transaction, *target, std::move(declaration));
}
}

auto bms_wav_slot_value(const target_resource_identity_t& identity) -> std::optional<std::size_t> {
    if (!is_bms_wav_identity(identity)) return std::nullopt;
    return wav_slot_from(identity.identifier).transform(&bms_slot_t::value);
}

auto apply_bms_wav_slot_assignment(document_history_t& history,
                                   const assign_bms_wav_slot_action_t& action)
    -> document_command_result_t {
    document_command_result_t result{.revision = history.document.revision, .diagnostics = {}};
    const auto slot = wav_slot_from(action.identifier);
    if (!slot) {
        reject(result, diagnostic_code_t::invalid_id,
               "BMS WAV slot must be a supported nonzero base-36 identifier");
        return result;
    }
    if (action.imported_file.role != resource_role_t::sample) {
        reject(result, diagnostic_code_t::unsupported_feature,
               "BMS WAV slot assignment requires a sample import");
        return result;
    }
    if (!history.document.prepared_bms_programs.empty()) {
        document_command_transaction_t transaction(history);
        return transaction.finish_execution(stage_scoped_wav_import(transaction, history.bms_edit_target,
            action.imported_file, action.identifier, action.confirm_replacement));
    }
    const auto owner = find_wav_slot_owner(history.document, slot->value());
    if (owner.ambiguous) {
        reject(result, diagnostic_code_t::invalid_id,
               "BMS WAV slot is assigned to more than one sound");
        return result;
    }
    if (owner.resource && !action.confirm_replacement) {
        reject(result, diagnostic_code_t::invalid_id,
               "replacing an occupied BMS WAV slot requires confirmation");
        return result;
    }

    auto draft = document_history_t::from(history.document, 1, false);
    if (!import_slot_batch_entry(draft, action.imported_file, *slot, owner.resource, result)) return result;
    auto transaction = document_command_transaction_t(history);
    transaction.adopt_document(std::move(draft.document));
    return transaction.commit(owner.resource ? "Replace BMS WAV slot sound" : "Assign BMS WAV slot");
}

auto apply_bms_wav_slot_batch_assignment(document_history_t& history,
                                         const assign_bms_wav_slot_batch_action_t& action)
    -> document_command_result_t {
    document_command_result_t result{.revision = history.document.revision, .diagnostics = {}};
    const auto first_slot = wav_slot_from(action.first_identifier);
    if (!first_slot) {
        reject(result, diagnostic_code_t::invalid_id,
               "BMS WAV slot batch must start at a supported nonzero identifier");
        return result;
    }
    auto files = batch_slot_files(action, first_slot->value(), result);
    if (!files) return result;
    if (!history.document.prepared_bms_programs.empty()) {
        document_command_transaction_t transaction(history);
        for (std::size_t index = 0; index < files->size(); ++index) {
            const auto staged = stage_scoped_wav_import(transaction, history.bms_edit_target, (*files)[index],
                bms_slot_t::from(first_slot->value() + index)->to_text(), action.confirm_replacements);
            if (!staged.value || !staged.ok()) return transaction.finish_execution(staged);
        }
        return transaction.commit("Assign BMS WAV slot batch");
    }
    const auto owners = batch_slot_owners(history.document, first_slot->value(), files->size(),
                                          action.confirm_replacements, result);
    if (!owners) return result;
    auto draft = document_history_t::from(history.document, 1, false);
    for (std::size_t index = 0; index < files->size(); ++index) {
        if (!import_slot_batch_entry(draft, std::move((*files)[index]),
                                     *bms_slot_t::from(first_slot->value() + index),
                                     (*owners)[index], result)) return result;
    }
    auto transaction = document_command_transaction_t(history);
    transaction.adopt_document(std::move(draft.document));
    return transaction.commit("Assign BMS WAV slot batch");
}

auto apply_primary_music_set(document_history_t& history,
                             import_resource_asset_action_t action)
    -> document_command_result_t {
    document_command_result_t result{.revision = history.document.revision, .diagnostics = {}};
    if (!action.audio_stream) {
        reject(result, diagnostic_code_t::invalid_id, "song audio requires probed stream geometry");
        return result;
    }
    action.role = resource_role_t::bgm;
    const auto music = find_primary_music_resource(history.document);
    if (music == history.document.resources.end()) return import_primary_music(history, action);
    const auto paths = validate_import_source_paths(action, result);
    if (!paths) return result;
    return relink_primary_music(history, *music, paths->second.value_or(paths->first), action);
}

namespace {
auto stage_asset_relink(document_command_transaction_t& transaction,
                        const relink_resource_asset_action_t& action,
                        std::map<std::filesystem::path, std::filesystem::path>& audio_paths,
                        std::set<asset_id_t>& audio_ids) -> bool {
    const auto& original = transaction.source_document();
    auto& result = transaction.outcome();
    const auto path = action.source_path.lexically_normal();
    const auto path_text = path.generic_string();
    if (path.empty() || path.filename().empty() || !text_util::is_valid_bounded_text(path_text, 4096) ||
        (path.has_root_name() && !path.is_absolute())) {
        reject(result, diagnostic_code_t::invalid_id,
               "resource asset relink path is empty, malformed, or too long");
        return false;
    }
    if (!path.is_absolute() &&
        std::ranges::any_of(path, [](const auto& component) { return component == ".."; })) {
        reject(result, diagnostic_code_t::invalid_id,
               "relative resource paths cannot escape the project directory");
        return false;
    }
    if (!path.is_absolute() && !is_safe_relative_path(path)) {
        reject(result, diagnostic_code_t::invalid_id,
               "relative resource path must name a file without control characters");
        return false;
    }
    const auto audio = original.find_audio_asset(action.asset);
    const auto visual = std::ranges::find(original.visual_assets, action.asset,
                                           &visual_asset_t::id);
    if (!action.asset ||
        (audio == nullptr &&
         visual == original.visual_assets.end()) ||
        (audio != nullptr &&
         visual != original.visual_assets.end())) {
        reject(result, diagnostic_code_t::invalid_id,
               "resource asset relink requires one known audio or image asset");
        return false;
    }
    const auto current = audio != nullptr
                             ? audio->file_path()
                             : visual->source_path;
    if (current == path) {
        return true;
    }

    const auto staged = transaction.stage([&](song_document_t& proposed) -> attempt_t<document_edit_effect_t> {
        if (audio != nullptr) {
            // Every slice of the file moves with it.
            for (auto& asset : proposed.audio_assets) {
                if (asset.id != action.asset && !(asset.part && asset.part->file == current)) continue;
                asset.file_path() = path;
                audio_ids.insert(asset.id);
            }
            audio_paths.insert_or_assign(current.lexically_normal(), path);
        } else {
            const auto index = static_cast<std::size_t>(visual - original.visual_assets.begin());
            proposed.visual_assets[index].source_path = path;
        }
        return {.value = document_edit_effect_t{.changed = true}};
    });
    return staged.value.has_value();
}
} // namespace

auto apply_resource_asset_relinks(document_history_t& history,
                                  std::span<const relink_resource_asset_action_t> actions)
    -> document_command_result_t {
    document_command_transaction_t transaction(history);
    std::map<std::filesystem::path, std::filesystem::path> audio_paths;
    std::set<asset_id_t> audio_ids;
    for (const auto& action : actions)
        if (!stage_asset_relink(transaction, action, audio_paths, audio_ids))
            return transaction.finish_without_commit();
    if (!transaction.has_copy()) return transaction.finish_without_commit();
    const auto staged = transaction.stage([&](song_document_t& proposed) -> attempt_t<document_edit_effect_t> {
        for (auto& chart : proposed.charts)
            chart.metadata.overrides.transform_audio_paths([&](std::filesystem::path& reference) {
                if (const auto found = audio_paths.find(reference.lexically_normal()); found != audio_paths.end())
                    reference = found->second;
            });
        for (auto& resource : proposed.resources)
            if (audio_ids.contains(resource.asset)) resource.missing = false;
        return {.value = document_edit_effect_t{
            .changed = true, .command_label = actions.size() == 1 ? "Relink resource asset" : "Relink resource assets"}};
    });
    return transaction.finish_execution(staged);
}

auto apply_resource_asset_relink(document_history_t& history,
                                 const relink_resource_asset_action_t& action)
    -> document_command_result_t {
    return apply_resource_asset_relinks(history, std::span{&action, 1});
}

namespace {

using text_util::ascii_lowercase;

auto normalized_resource_name(std::string_view name) -> std::optional<std::string> {
    name = text_util::trim(name, " \t\r\n");
    if (name.empty()) return std::nullopt;
    if (!text_util::is_valid_bounded_text(name, 256) || std::ranges::any_of(name, [](unsigned char c) {
            return c < 32 || c == 127;
        })) return std::nullopt;
    return std::string{name};
}

auto normalized_sound_tag(std::string_view tag) -> std::optional<std::string> {
    tag = text_util::trim(tag, " \t");
    if (tag.empty() || !text_util::is_valid_bounded_text(tag, maximum_sound_tag_bytes) ||
        std::ranges::any_of(tag, [](char c) {
            return static_cast<unsigned char>(c) < 0x20 || c == 0x7f;
        })) {
        return std::nullopt;
    }
    return std::string{tag};
}

// Returns nullopt when any tag is invalid or the list is over the limit.
auto normalized_sound_tags(const std::vector<std::string>& tags)
    -> std::optional<std::vector<std::string>> {
    std::vector<std::string> result;
    std::vector<std::string> folded;
    for (const auto& tag : tags) {
        auto normalized = normalized_sound_tag(tag);
        if (!normalized) return std::nullopt;
        auto key = ascii_lowercase(*normalized);
        if (std::ranges::find(folded, key) != folded.end()) continue;
        folded.push_back(std::move(key));
        result.push_back(std::move(*normalized));
    }
    if (result.size() > maximum_sound_tags) return std::nullopt;
    return result;
}

auto remove_empty_sound_groups(song_document_t& document) -> void {
    std::erase_if(document.sound_groups, [&document](const auto& group) {
        return std::ranges::none_of(document.resources, [&group](const auto& resource) {
            return resource.sound_group == group.id;
        });
    });
}

} // namespace

auto count_chart_resource_references(const chart_document_t& chart) -> resource_reference_counts_t {
    reference_tally_t tally;
    tally.add(chart);
    return std::move(tally.uses);
}

auto count_resource_references(const song_document_t& document) -> resource_reference_counts_t {
    reference_tally_t tally;
    for (const auto& chart : document.charts) tally.add(chart);
    auto& counts = tally.uses;
    for (const auto& owner : document.prepared_bms_programs)
        for (const auto& [resource, uses] : count_program_uses(owner->prepared().program)) counts[resource] += uses;
    for (const auto& resource : document.resources)
        if (const auto others = tally.other_channel_events(resource); others > 0) counts[resource.id.value] += others;
    return std::move(counts);
}

auto stage_resource_sound_metadata(document_command_transaction_t& transaction,
    const set_resource_sound_metadata_action_t& action) -> attempt_t<document_edit_effect_t> {
    return transaction.stage([&](song_document_t& proposed) -> attempt_t<document_edit_effect_t> {
    document_command_result_t result{.revision = transaction.current_document().revision, .diagnostics = {}};
    const auto resource = std::ranges::find(transaction.current_document().resources, action.resource,
                                            &resource_entry_t::id);
    if (!action.resource || resource == transaction.current_document().resources.end()) {
        reject(result, diagnostic_code_t::invalid_id, "resource sound metadata needs a known resource");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    if (static_cast<std::uint8_t>(action.kind) > static_cast<std::uint8_t>(sound_kind_t::sample)) {
        reject(result, diagnostic_code_t::invalid_id, "resource sound kind is not recognized");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    const auto name = action.name ? normalized_resource_name(*action.name)
                                  : std::optional<std::string>{resource->name};
    if (!name) {
        reject(result, diagnostic_code_t::invalid_id,
               "resource name must be 1-256 bytes without control characters");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    auto tags = normalized_sound_tags(action.tags);
    if (!tags) {
        reject(result, diagnostic_code_t::invalid_id,
               "resource sound tags must be 1-64 bytes without control characters, at most 32");
        return {.diagnostics = std::move(result.diagnostics)};
    }
    const bool is_exported = action.is_exported.value_or(resource->is_exported);
    if (resource->name == *name && resource->sound_kind == action.kind && resource->tags == *tags &&
        resource->is_exported == is_exported)
        return {.value = document_edit_effect_t{}};
    auto& target = proposed.resources[static_cast<std::size_t>(
        resource - proposed.resources.begin())];
    target.name = *name;
    target.sound_kind = action.kind;
    target.tags = std::move(*tags);
    target.is_exported = is_exported;
    return {.value = document_edit_effect_t{.changed = true, .command_label = "Edit sound metadata"}};
    });
}
auto apply_resource_sound_metadata(document_history_t& history,
    const set_resource_sound_metadata_action_t& action) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    return transaction.finish_execution(stage_resource_sound_metadata(transaction, action));
}

auto apply_resource_deletions(document_history_t& history,
                              std::span<const resource_id_t> resources)
    -> document_command_result_t {
    document_command_result_t result{.revision = history.document.revision, .diagnostics = {}};
    if (resources.empty() || resources.size() > maximum_resource_deletions) {
        reject(result, diagnostic_code_t::invalid_resolution,
               "resource deletion needs a bounded nonempty selection");
        return result;
    }
    const auto reference_counts = count_resource_references(history.document);
    std::set<resource_id_t> doomed;
    for (const auto resource_id : resources) {
        const auto resource = std::ranges::find(history.document.resources, resource_id,
                                                &resource_entry_t::id);
        if (!resource_id || resource == history.document.resources.end()) {
            reject(result, diagnostic_code_t::invalid_id,
                   "resource deletion refers to an unknown catalog resource");
            return result;
        }
        if (!doomed.insert(resource_id).second) {
            reject(result, diagnostic_code_t::invalid_id,
                   "resource deletion lists a catalog resource twice");
            return result;
        }
        const auto found_count = reference_counts.find(resource_id.value);
        const auto reference_count = found_count == reference_counts.end() ? 0 : found_count->second;
        if (reference_count != 0) {
            const auto subject = resources.size() == 1
                ? std::string{"resource"} : "resource '" + resource->name + "'";
            reject(result, diagnostic_code_t::unsupported_feature,
                   subject + " is still referenced by " + std::to_string(reference_count) +
                       " stored event(s)");
            return result;
        }
    }
    auto transaction = document_command_transaction_t(history);
    auto& proposed = transaction.document();
    std::erase_if(proposed.resources,
                  [&](const auto& entry) { return doomed.contains(entry.id); });
    for (auto& owner : proposed.prepared_bms_programs) {
        const auto& known = owner->prepared().resources;
        if (std::ranges::none_of(known, [&](const auto& entry) { return doomed.contains(entry.id); })) continue;
        auto remaining = without_resources(*owner, doomed);
        if (!remaining) return transaction.reject(diagnostic_code_t::unsupported_feature, std::move(remaining.error()));
        owner = std::move(*remaining);
    }
    remove_empty_sound_groups(proposed);
    for (auto& chart : proposed.charts) {
        std::erase_if(chart.sound_layer_defaults,
                      [&](const auto& entry) { return doomed.contains(entry.resource); });
    }
    return transaction.commit(resources.size() == 1 ? "Delete resource" : "Delete resources");
}

auto apply_resource_deletion(document_history_t& history,
                             resource_id_t resource_id) -> document_command_result_t {
    return apply_resource_deletions(history,
                                    std::span<const resource_id_t>{&resource_id, 1});
}

auto validate_resource_assignment_selection(const song_document_t& document,
    const assign_resource_action_t& action, resource_assignment_limits_t limits,
    document_command_result_t& result)
    -> std::optional<std::vector<editor_selection_object_t>> {
    if (limits.maximum_selected_objects == 0 || limits.maximum_chart_objects == 0 ||
        action.objects.empty() || action.objects.size() > limits.maximum_selected_objects) {
        reject(result, diagnostic_code_t::invalid_resolution,
               "resource assignment requires a bounded nonempty selection");
        return std::nullopt;
    }
    auto selected = action.objects;
    std::ranges::sort(selected);
    if (std::ranges::adjacent_find(selected) != selected.end()) {
        reject(result, diagnostic_code_t::duplicate_id,
               "resource assignment contains a duplicate typed object");
        return std::nullopt;
    }
    std::set<resource_role_t> required_roles;
    for (const auto& object : selected) {
        if (!object.id) {
            reject(result, diagnostic_code_t::invalid_id,
                   "resource assignment uses the reserved zero object ID");
            return std::nullopt;
        }
        const auto role = object.kind == editor_selection_object_kind_t::note ? resource_role_t::sample
                        : object.kind == editor_selection_object_kind_t::bgm_event ? resource_role_t::bgm
                        : object.kind == editor_selection_object_kind_t::bga_event ? resource_role_t::bga
                                                                                : resource_role_t::music;
        required_roles.insert(role);
    }
    for (const auto role : required_roles)
        if (!validate_resource_role(document, action.resource, role, result)) return std::nullopt;
    return selected;
}

struct resource_assignment_scan_t {
    const std::vector<editor_selection_object_t>& selected;
    resource_id_t resource;
    std::size_t maximum_objects;
    std::vector<std::uint8_t>& occurrences;
    document_command_result_t& result;
    std::size_t visited{};
    bool changed{};
};

auto prepare_assigned_bga_kinds(const song_document_t& document, chart_document_t& chart,
                               resource_assignment_scan_t& scan) -> bool {
    for (auto& event : chart.bga_events) {
        if (!editor_bga_lane_index(event.kind)) continue;
        if (!std::ranges::binary_search(scan.selected,
            editor_selection_object_t{editor_selection_object_kind_t::bga_event, event.id})) continue;
        const auto kind = resolve_bga_resource_kind(document, scan.resource, event.kind, scan.result);
        if (!kind) return false;
        if (event.kind != *kind) {
            event.kind = *kind;
            scan.changed = true;
        }
    }
    return true;
}

template <typename Current>
auto assign_selected_resource(resource_assignment_scan_t& scan,
    editor_selection_object_t object, Current& current, bool retained_sound_link) -> bool {
    if (++scan.visited > scan.maximum_objects) {
        reject(scan.result, diagnostic_code_t::invalid_resolution,
               "resource assignment chart scan exceeds its configured cap");
        return false;
    }
    const auto found = std::ranges::lower_bound(scan.selected, object);
    if (found == scan.selected.end() || *found != object) return true;
    const auto index = static_cast<std::size_t>(found - scan.selected.begin());
    if (++scan.occurrences[index] != 1) {
        reject(scan.result, diagnostic_code_t::duplicate_id,
               "resource assignment target has an ambiguous typed identity");
        return false;
    }
    if (current == scan.resource) return true;
    if (retained_sound_link) {
        reject(scan.result, diagnostic_code_t::unsupported_feature,
               "edit the retained BMSON sound channel before changing its resource");
        return false;
    }
    current = scan.resource;
    scan.changed = true;
    return true;
}

auto scan_resource_assignment_targets(chart_document_t& chart, resource_assignment_scan_t& scan)
    -> bool {
    for (auto& measure : chart.measures) {
        for (auto& note : measure.notes)
            if (!assign_selected_resource(scan,
                    {editor_selection_object_kind_t::note, note.id}, note.sound,
                    note.sound_channel_event.has_value())) return false;
        for (auto& event : measure.bgm_events)
            if (!assign_selected_resource(scan,
                    {editor_selection_object_kind_t::bgm_event, event.id}, event.sound,
                    event.sound_channel_event.has_value())) return false;
    }
    for (auto& event : chart.bga_events)
        if (!assign_selected_resource(scan,
                {editor_selection_object_kind_t::bga_event, event.id}, event.resource, false))
            return false;
    if (std::ranges::find(scan.occurrences, std::uint8_t{0}) == scan.occurrences.end()) return true;
    reject(scan.result, diagnostic_code_t::invalid_id,
           "resource assignment refers to an unknown typed object");
    return false;
}

auto stage_resource_assignment(document_command_transaction_t& transaction,
    const assign_resource_action_t& action, resource_assignment_limits_t limits)
    -> attempt_t<document_edit_effect_t> {
    if (transaction.has_bms_program(action.chart)) {
        std::vector<object_id_t> ids;
        for (const auto& object : action.objects) ids.push_back(object.id);
        const auto* owner = transaction.current_document().find_bms_program(action.chart);
        const auto projection = owner->read_current_projection();
        if (!projection->value) {
            (void)transaction.reject(diagnostic_code_t::invalid_id, "Scoped resource assignment cannot evaluate its source.");
            return {.diagnostics = transaction.outcome().diagnostics};
        }
        const bool has_visual = std::ranges::contains(action.objects, editor_selection_object_kind_t::bga_event,
                                                      &editor_selection_object_t::kind);
        const auto& catalog = has_visual ? projection->value->song()
            : catalog_of_sound(action.resource, projection->value->song(), transaction.current_document());
        return transaction.stage_bms_native_objects(action.chart, ids, bms_existing_edit_kind_t::update,
            [&](chart_document_t& chart) -> attempt_t<document_edit_effect_t> {
                document_command_result_t result;
                auto selected = validate_resource_assignment_selection(catalog, action, limits, result);
                if (!selected) return {.diagnostics = std::move(result.diagnostics)};
                std::vector<std::uint8_t> occurrences(selected->size());
                resource_assignment_scan_t scan{*selected, action.resource, limits.maximum_chart_objects,
                    occurrences, result};
                if (!prepare_assigned_bga_kinds(catalog, chart, scan) || !scan_resource_assignment_targets(chart, scan))
                    return {.diagnostics = std::move(result.diagnostics)};
                return {.value = document_edit_effect_t{.changed = scan.changed,
                    .command_label = "Assign resource to selection"}};
            });
    }
    return transaction.stage(action.chart, "resource assignment refers to an unknown chart",
        [&](chart_document_t& chart, song_document_t& document) -> attempt_t<document_edit_effect_t> {
            document_command_result_t result;
            auto selected = validate_resource_assignment_selection(document, action, limits, result);
            if (!selected) return {.diagnostics = std::move(result.diagnostics)};
            std::vector<std::uint8_t> occurrences(selected->size());
            resource_assignment_scan_t scan{*selected, action.resource, limits.maximum_chart_objects,
                                            occurrences, result};
            if (!prepare_assigned_bga_kinds(document, chart, scan) ||
                !scan_resource_assignment_targets(chart, scan))
                return {.diagnostics = std::move(result.diagnostics)};
            return {.value = document_edit_effect_t{.changed = scan.changed,
                .command_label = "Assign resource to selection"}};
        });
}

auto apply_resource_assignment(document_history_t& history,
                               const assign_resource_action_t& action,
                               resource_assignment_limits_t limits) -> document_command_result_t {
    auto transaction = document_command_transaction_t(history);
    return transaction.finish_execution(stage_resource_assignment(transaction, action, limits));
}

} // namespace wormedit
