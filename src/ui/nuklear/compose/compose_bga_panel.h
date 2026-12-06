#pragma once

#include "ui/frontend/bga_usage.h"
#include "ui/frontend/workspace_types.h"
#include "ui/frontend/request_stamp.h"
#include <wormedit/core/vocabulary.h>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

struct nk_context;
struct SDL_Renderer;
struct worm_ui_nuklear_compose_state_t;
struct compose_bga_catalog_state_t;
struct compose_bga_stack_state_t;

namespace wormedit::ui {
struct compose_request_t;
struct compose_bga_catalog_view_t;
struct compose_bga_stack_view_t;
struct compose_ui_window_t;

namespace nuklear {

// BGA shares the frame's Compose slot and stamp with the other docks.
class compose_bga_actions_t {
public:
    compose_bga_actions_t(compose_request_t& request, request_stamp_t& stamp, request_stamp_t captured,
                          std::string& menu_command, WormUiWorkspaceActionKind& workspace_kind,
                          bga_usage_activation_t& usage);
    [[nodiscard]] auto is_available() const -> bool;
    void import_files(std::vector<std::string> paths);
    void remove_unused();
    void delete_row(resource_id_t resource);
    auto renumber(std::span<const std::uint64_t> selection, bool all) -> bool;
    void next_free_slot();
    void activate_usage(const bga_usage_activation_t& usage);

private:
    compose_request_t& request_;
    request_stamp_t& stamp_;
    request_stamp_t captured_;
    std::string& menu_command_;
    WormUiWorkspaceActionKind& workspace_kind_;
    bga_usage_activation_t& usage_;
};

// Shared canvas interaction, including the separate queued Draw-source input.
class compose_bga_input_t {
public:
    compose_bga_input_t(worm_ui_nuklear_compose_state_t& state, compose_ui_window_t& action);
    [[nodiscard]] auto armed_resource() const -> resource_id_t;
    void arm_draw_bga(resource_id_t resource);
    void clear_draw_source();
    void set_lane_visible(visual_event_kind_t kind, bool visible);
    void click_event(object_id_t event, request_stamp_t stamp);

private:
    worm_ui_nuklear_compose_state_t& state_;
    compose_ui_window_t& action_;
};

} // namespace nuklear
} // namespace wormedit::ui

// Call inside the BGA dock group. `input_available` is false while a modal covers the canvas.
void worm_ui_nuklear_render_compose_bga(
    nk_context* context, const wormedit::ui::compose_bga_catalog_view_t& view,
    compose_bga_catalog_state_t& state, wormedit::ui::nuklear::compose_bga_actions_t& actions,
    wormedit::ui::nuklear::compose_bga_input_t& input, bool input_available);
void worm_ui_nuklear_bga_set_renderer(SDL_Renderer* renderer);
void worm_ui_nuklear_render_bga_stack_picker(
    nk_context* context, const wormedit::ui::compose_bga_stack_view_t& view,
    compose_bga_stack_state_t& state, wormedit::ui::nuklear::compose_bga_input_t& input);
