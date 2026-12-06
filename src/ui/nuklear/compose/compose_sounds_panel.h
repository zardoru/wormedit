#pragma once

#include "ui/frontend/request_stamp.h"
#include "ui/frontend/sound_import.h"
#include <wormedit/core/bms_slot.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

struct nk_context;
struct worm_ui_nuklear_compose_state_t;
struct compose_sounds_state_t;

namespace wormedit::ui {
struct compose_request_t;
struct compose_sounds_view_t;
struct compose_ui_window_t;
struct sound_import_request_t;

namespace nuklear {

// Sounds shares the frame's Compose slot and stamp with the other docks.
class compose_sounds_actions_t {
public:
    enum class selection_edit_t { delete_sounds, ungroup, add_layer, remove_layer, clear_layers };

    compose_sounds_actions_t(compose_request_t& request, request_stamp_t& stamp,
                             request_stamp_t captured, std::string& menu_command,
                             sound_import_request_t& sound_import);
    [[nodiscard]] auto is_available() const -> bool;
    void audition(resource_id_t resource);
    void delete_row(resource_id_t resource);
    auto edit_selection(selection_edit_t edit, std::span<const std::uint64_t> selection,
                        layer_id_t layer = {}, std::optional<bool> overwrite = {}) -> bool;
    void assign_slot(bms_slot_t slot, std::string_view path, bool confirmed);
    auto renumber(std::span<const std::uint64_t> selection, bool all) -> bool;
    auto relink_fallback(resource_id_t resource, std::uint32_t candidate) -> bool;
    void next_free_slot();
    void pick_files(std::optional<sound_import_kind_t> kind = {});

private:
    compose_request_t& request_;
    request_stamp_t& stamp_;
    request_stamp_t captured_;
    std::string& menu_command_;
    sound_import_request_t& sound_import_;
};

// Shared canvas interaction, including the separate queued Draw-source input.
class compose_sounds_input_t {
public:
    compose_sounds_input_t(worm_ui_nuklear_compose_state_t& state, compose_ui_window_t& action);
    [[nodiscard]] auto has_draw_source() const -> bool;
    [[nodiscard]] auto armed_resource() const -> resource_id_t;
    [[nodiscard]] auto advances_after_place() const -> bool;
    void toggle_advance_after_place();
    void arm_draw_sound(resource_id_t resource);
    void clear_draw_source();
    void release_canvas_keyboard_focus();
    void select_same_sound_in_chart(resource_id_t resource);
    void begin_stem_drag(request_stamp_t stamp, object_id_t lane, resource_id_t resource);

private:
    worm_ui_nuklear_compose_state_t& state_;
    compose_ui_window_t& action_;
};

} // namespace nuklear
} // namespace wormedit::ui

// Call inside the Sounds dock group. The dispatcher has already routed its active tab.
void worm_ui_nuklear_render_compose_sounds(
    nk_context* context, const wormedit::ui::compose_sounds_view_t& view,
    compose_sounds_state_t& state, wormedit::ui::nuklear::compose_sounds_actions_t& actions,
    wormedit::ui::nuklear::compose_sounds_input_t& input, bool input_available);
