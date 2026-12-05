#pragma once

#include <cstdint>

struct worm_ui_nuklear_compose_state_t;

namespace wormedit::ui::nuklear::frontend {

enum class compose_modal_route_t : std::uint32_t {
    canvas = 1 << 0,
    popup = 1 << 1,
    editor = 1 << 2,
    context_menu = 1 << 3,
    canvas_editor = 1 << 4,
    project = 1 << 5,
    external_project = 1 << 6,
    keys_forward = 1 << 7,
    keys_snap = 1 << 8,
    keys_picker = 1 << 9,
    keys_bookmark_chooser = 1 << 10,
    keys_bookmark_rename = 1 << 11,
    keys_filter_escape = 1 << 12,
    keys_bga_stack = 1 << 13,
    keys_review_menu = 1 << 14,
    keys_review = 1 << 15,
    keys_slot_batch = 1 << 16,
    keys_slot_confirmation = 1 << 17,
    keys_inline_offset = 1 << 18,
};

struct compose_modal_routes_t {
    compose_modal_route_t routes{};

    bool has(compose_modal_route_t route) const { return (static_cast<std::uint32_t>(routes) & static_cast<std::uint32_t>(route)) != 0; }
};

auto compose_modal_routes(const worm_ui_nuklear_compose_state_t& state,
                          bool export_confirmation_required = false) -> compose_modal_routes_t;

} // namespace wormedit::ui::nuklear::frontend
