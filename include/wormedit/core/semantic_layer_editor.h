#pragma once

#include <wormedit/core/command.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <span>
#include <variant>
#include <vector>

namespace wormedit {

struct editor_interaction_state_t;
struct editor_interaction_result_t;

struct semantic_layer_edit_limits_t {
    std::size_t maximum_layers{100'000};
    std::size_t maximum_note_selection{100'000};
    std::size_t maximum_chart_objects{default_maximum_chart_objects};
    std::size_t maximum_name_bytes{4U * 1024U};
    std::size_t maximum_total_name_bytes{1U * 1024U * 1024U};
};

// Shared definition validation for ordinary edits and prepared generators.
[[nodiscard]] auto validate_semantic_layer_definitions(std::span<const semantic_layer_t>,
    semantic_layer_edit_limits_t limits = {}) -> diagnostic_list_t;

// Layer colors use normalized floating-point components at the editor boundary
// and are rounded to the document's 8-bit RGBA representation on commit.
struct semantic_layer_rgba_t {
    double red{};
    double green{};
    double blue{};
    double alpha{1.0};
    auto operator==(const semantic_layer_rgba_t&) const -> bool = default;
};

struct semantic_layer_palette_window_t {
    // Projects one bounded palette page from visible layers plus an explicitly
    // selected hidden layer. reveal_selected moves the window to that stable ID;
    // otherwise requested_page is clamped after document edits.
    [[nodiscard]] static auto from(const chart_document_t& chart,
                                   std::optional<layer_id_t> selected_layer,
                                   std::size_t requested_page, bool reveal_selected,
                                   std::size_t page_size, std::size_t maximum_layers = 100'000)
        -> std::optional<semantic_layer_palette_window_t>;
    // Projects a bounded scrolling window over every layer, including hidden
    // layers, in chart order. The first row clamps after catalog edits. A zero
    // row count or a chart exceeding maximum_layers rejects the request.
    [[nodiscard]] static auto from(const chart_document_t& chart, std::size_t first_row,
                                   std::size_t row_count, std::size_t maximum_layers = 100'000)
        -> std::optional<semantic_layer_palette_window_t>;

    // The scrolling window over only the layers whose name contains name_filter, in chart order.
    // Matching is case-insensitive for ASCII and byte-exact otherwise, so CJK and other UTF-8
    // names match their own text without any per-layer allocation. Text past
    // maximum_layer_filter_bytes is dropped at a character boundary. first_row and total_count
    // are in filtered coordinates; catalog_count is the whole catalog. An empty filter is the
    // plain window. Rejects like the unfiltered window.
    [[nodiscard]] static auto from(const chart_document_t& chart, std::size_t first_row,
                                   std::size_t row_count, std::string_view name_filter,
                                   std::size_t maximum_layers = 100'000)
        -> std::optional<semantic_layer_palette_window_t>;

    static constexpr std::size_t maximum_layer_filter_bytes = 256;

    std::size_t first_row{};
    std::size_t catalog_count{};
    std::size_t page{};
    std::size_t page_count{};
    std::size_t total_count{};
    std::vector<std::size_t> layer_indices;
};

struct semantic_layer_edit_value_t {
    std::string name;
    semantic_layer_rgba_t color;
    bool visible{true};
    bool locked{};
    auto operator==(const semantic_layer_edit_value_t&) const -> bool = default;
};

struct semantic_layer_delete_options_t {
    bool remove_from_notes{};
    auto operator==(const semantic_layer_delete_options_t&) const -> bool = default;
};

template <> struct chart_edit_value_traits_t<semantic_layer_edit_value_t> {
    using id_type = layer_id_t;
    using delete_options_type = semantic_layer_delete_options_t;
};

struct reorder_semantic_layers_action_t {
    chart_id_t chart;
    // Must contain every current layer exactly once in the requested order.
    std::vector<layer_id_t> ordered_layers;
};

enum class membership_operation_t { assign, remove, toggle };

struct semantic_layer_membership_edit_t {
    chart_id_t chart;
    layer_id_t layer;
    std::vector<object_id_t> notes;
    std::vector<object_id_t> bgm_events;
    membership_operation_t operation{membership_operation_t::assign};
};

struct clear_semantic_layer_membership_action_t {
    chart_id_t chart;
    std::vector<object_id_t> notes;
    std::vector<object_id_t> bgm_events;
};

// Compose assignment replaces previous memberships. Toggle clears notes already
// in the target, and replaces every other note with that one target.
struct replace_notes_semantic_layer_action_t {
    chart_id_t chart;
    layer_id_t layer;
    std::vector<object_id_t> notes;
    bool toggle{};
    std::vector<object_id_t> bgm_events;
};

// Everything one layer holds across the whole chart, never a scrolled window. Only notes and BGM
// events carry layer memberships, so these are every "element" of a layer.
struct semantic_layer_members_t {
    [[nodiscard]] static auto from(const chart_document_t& chart, layer_id_t layer)
        -> semantic_layer_members_t;
    [[nodiscard]] auto element_count() const -> std::size_t {
        return notes.size() + bgm_events_without_sound.size() + bgm_events_with_sound;
    }

    std::vector<object_id_t> notes;
    // BGM events with no sound bound; "Delete notes in layer" removes these with the notes.
    std::vector<object_id_t> bgm_events_without_sound;
    // BGM events with a sound; "Delete notes in layer" always keeps these.
    std::size_t bgm_events_with_sound{};
};

// The unlocked layers whose element count (notes plus BGM events, chart-wide) is below a threshold.
// One query shared by the "Unlink small layers" preview and its edit. Locked layers are only counted.
struct small_semantic_layers_t {
    [[nodiscard]] static auto from(const chart_document_t& chart, std::size_t minimum_elements)
        -> small_semantic_layers_t;

    std::vector<layer_id_t> layers;
    std::size_t elements{};
    std::size_t locked_skipped{};
};

// Removes the memberships of every unlocked layer below minimum_elements and deletes those layers,
// in one history step. Notes and BGM events stay in the chart unassigned. Sound defaults pointing
// at a removed layer are cleared. No qualifying layer is a no-op without a history entry.
struct unlink_small_semantic_layers_action_t {
    chart_id_t chart;
    std::size_t minimum_elements{};
};

// Moves the memberships and sound defaults of every layer in `layers` into `destination` (which
// must be one of them) and deletes the others, in one history step. The destination keeps its name,
// color and order. All listed layers must exist, be unique and be unlocked.
struct merge_semantic_layers_action_t {
    chart_id_t chart;
    std::vector<layer_id_t> layers;
    layer_id_t destination;
};

using semantic_layer_edit_action_t =
    std::variant<wormedit::insert_edit_t<wormedit::semantic_layer_edit_value_t>,
                 wormedit::update_edit_t<wormedit::semantic_layer_edit_value_t>,
                 wormedit::delete_edit_t<wormedit::semantic_layer_edit_value_t>,
                 reorder_semantic_layers_action_t, semantic_layer_membership_edit_t,
                 clear_semantic_layer_membership_action_t, replace_notes_semantic_layer_action_t,
                 unlink_small_semantic_layers_action_t, merge_semantic_layers_action_t>;

// Applies one layer edit through shared document history. Layer IDs are stable,
// nonzero, chart-local values. Membership actions affect only the explicitly
// listed notes and preserve all gameplay fields. Locked layers cannot have
// memberships changed or be deleted; their metadata and order remain editable
// so a layer can be renamed or unlocked. Deleting a populated layer requires
// remove_from_notes=true and removes its memberships in the same transaction.
[[nodiscard]] auto apply_semantic_layer_edit(document_history_t& history,
                                             const semantic_layer_edit_action_t& action,
                                             semantic_layer_edit_limits_t limits = {})
    -> document_command_result_t;

// Every layer between two layers (inclusive, chart order) among those whose name contains
// name_filter. Empty when either layer is missing or filtered out. Same matching and cap as the
// filtered window; this is what Shift-click ranges resolve against, off-window ends included.
[[nodiscard]] auto semantic_layer_filtered_range(const chart_document_t& chart, std::string_view name_filter,
                                                 layer_id_t first, layer_id_t second) -> std::vector<layer_id_t>;

struct delete_semantic_layer_members_action_t {
    chart_id_t chart;
    layer_id_t layer;
};

// Deletes every note assigned to the layer plus its BGM events that have no sound, in one history
// step, through the shared selection delete (hold tails and links follow its rules). The layer
// stays, now holding only BGM events with sounds. A locked layer or a member that also belongs to
// another locked layer rejects. The prior selection is kept minus what was deleted. No members is
// an accepted no-op without a history entry.
[[nodiscard]] auto delete_semantic_layer_members(document_history_t& history,
    editor_interaction_state_t& state, const delete_semantic_layer_members_action_t& action,
    semantic_layer_edit_limits_t limits = {}) -> editor_interaction_result_t;

struct sound_layer_defaults_action_t {
    chart_id_t chart;
    // 1..maximum_sound_layer_default_resources catalog sounds.
    std::vector<resource_id_t> resources;
    // The layers every listed sound receives when painted; empty clears them.
    std::vector<layer_id_t> layers;
};

inline constexpr std::size_t maximum_sound_layer_default_resources = 100'000;

// Sets or clears the default layers of a group of sounds on one chart in one
// history step, so painting those sounds tags the new note. Layers must exist
// on the chart, be unlocked and unique; resources must be catalog sounds. Any
// invalid entry rejects the whole batch. A no-op creates no history entry.
[[nodiscard]] auto apply_sound_layer_defaults(document_history_t& history,
                                              const sound_layer_defaults_action_t& action)
    -> document_command_result_t;

struct sound_layer_membership_action_t {
    chart_id_t chart;
    std::vector<resource_id_t> resources;
    layer_id_t layer;
    // true adds the layer to every listed sound, false removes it.
    bool member{true};
    // Adding also tags existing notes. Preserve assigned layers unless requested.
    bool overwrite_note_layers{};
    // Optional chart-wide fill for unassigned BGM; BGM supports one layer only.
    bool assign_unlayered_bgm{};
};

// Adds or removes one layer from the defaults of a group of sounds while the
// other layers of each sound stay as they are. Adding needs an unlocked layer;
// removing works on locked ones. Same atomic rules as apply_sound_layer_defaults.
// Adding tags matching unlayered notes in the same history step. Overwrite also
// replaces assigned memberships; locked memberships reject the whole request.
[[nodiscard]] auto apply_sound_layer_membership(document_history_t& history,
                                                const sound_layer_membership_action_t& action)
    -> document_command_result_t;

struct add_selected_sounds_to_semantic_layer_action_t {
    chart_id_t chart;
    layer_id_t layer;
    std::vector<object_id_t> notes;
    std::vector<object_id_t> bgm_events;
};

// Deduplicates the sounds of selected notes/BGM, adds the target to their defaults,
// and fills matching unassigned notes/BGM across this chart in one Undo step.
// Explicit memberships are retained. Silent selected objects are ignored; an all-
// silent selection is a no-op. Invalid or repeated selected IDs reject the batch.
[[nodiscard]] auto add_selected_sounds_to_semantic_layer(document_history_t& history, const add_selected_sounds_to_semantic_layer_action_t& action,
    semantic_layer_edit_limits_t limits = {}) -> document_command_result_t;

// Layers a sound brings to a freshly placed note: its defaults that still exist
// on the chart and are unlocked, in the stored order.
[[nodiscard]] auto sound_default_layers_for_placement(const chart_document_t& chart,
                                                      resource_id_t resource)
    -> std::vector<layer_id_t>;

// The one rule for the layers a freshly placed object gets, whatever path placed it
// (lane key, note paint, pointer, cursor, virtual BMS canvas, BGM/BGA): an explicit
// palette target wins (an empty vector means No layer); otherwise the sound's defaults.
[[nodiscard]] auto resolve_placement_layers(
    const chart_document_t& chart,
    const std::optional<std::vector<layer_id_t>>& armed_layers,
    std::optional<resource_id_t> sound) -> std::vector<layer_id_t>;

} // namespace wormedit
