#pragma once

#include "ui/frontend/request_stamp.h"
#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

struct nk_context;
struct compose_layers_state_t;

namespace wormedit::ui {
struct compose_request_t;
struct compose_semantic_layers_view_t;
struct compose_view_t;

namespace nuklear {

// What the Layers dock needs of the Compose frame around it, resolved by the dock dispatcher.
struct compose_layers_frame_t {
    // The document state this frame was projected from.
    request_stamp_t stamp;
    bool scene_available{};
    // Notes or BGM events are selected, so clicking a layer assigns them.
    bool has_selected_objects{};
    // No modal or popup covers the dock's pointer input.
    bool input_available{};

    [[nodiscard]] static auto from(const compose_view_t& view) -> compose_layers_frame_t;
};

// Every command the dock raises on a layer. The ones that carry a payload also have a method of
// their own on compose_layers_actions_t; `command` raises only the payload-free ones.
enum class layer_command_t {
    select,
    select_none,
    apply_to_selection,
    toggle_assist_tick,
    rename,
    set_color,
    toggle_visibility,
    toggle_solo,
    toggle_lock,
    select_notes,
    toggle_selected_notes,
    clear_target,
    toggle_required_filter,
    toggle_excluded_filter,
    move_up,
    move_down,
    delete_layer,
    delete_and_unlink,
    delete_notes,
    merge,
};

// Layers shares the frame's Compose slot and stamp with the other docks. Each method claims the
// slot against this frame's document and fills the request; it returns false while another
// action holds the slot, and then changes nothing.
class compose_layers_actions_t {
public:
    compose_layers_actions_t(compose_request_t& request, request_stamp_t& stamp, request_stamp_t live,
                             bool& canvas_keyboard_focus);
    auto command(layer_command_t command, layer_id_t layer) -> bool;
    auto rename(layer_id_t layer, std::string_view name) -> bool;
    auto set_color(layer_id_t layer, std::uint8_t red, std::uint8_t green, std::uint8_t blue,
                   std::uint8_t alpha) -> bool;
    auto merge(layer_id_t layer, std::span<const std::uint64_t> sources, layer_id_t destination) -> bool;
    auto set_filter(std::string_view filter) -> bool;
    auto set_window(std::size_t first_row, std::size_t row_count) -> bool;
    auto set_unlink_threshold(std::size_t minimum_elements) -> bool;
    auto unlink_small(std::size_t minimum_elements) -> bool;
    auto select_range(layer_id_t anchor, layer_id_t target) -> bool;
    // Choosing a row takes the keyboard from the chart canvas.
    void release_canvas_keyboard_focus();

private:
    compose_request_t& request_;
    request_stamp_t& stamp_;
    request_stamp_t live_;
    bool& canvas_keyboard_focus_;
};

} // namespace nuklear
} // namespace wormedit::ui

// Release a retained Layers popup in its workspace window after a lifecycle change.
void worm_ui_nuklear_dismiss_layer_popup(nk_context* context, compose_layers_state_t& state);

// Call inside the Layers dock group.
void worm_ui_nuklear_render_compose_layers(
    nk_context* context, const wormedit::ui::compose_semantic_layers_view_t& view,
    const wormedit::ui::nuklear::compose_layers_frame_t& frame, compose_layers_state_t& state,
    wormedit::ui::nuklear::compose_layers_actions_t& actions);

// The Layers dialogs (delete notes, unlink small layers) draw as top-level windows, after the dock
// panels, with the other Compose dialogs. They share the panel's request slot.
void worm_ui_nuklear_render_compose_layer_dialogs(
    nk_context* context, const wormedit::ui::compose_semantic_layers_view_t& view,
    const wormedit::ui::nuklear::compose_layers_frame_t& frame, compose_layers_state_t& state,
    wormedit::ui::nuklear::compose_layers_actions_t& actions);
