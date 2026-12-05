#pragma once

namespace wormedit {

struct chart_document_t;
struct editor_interaction_state_t;
enum class visual_event_kind_t;

// Owns view-only BGA lane visibility transitions shared by Compose controls and navigation.
struct editor_bga_visibility_t {
    [[nodiscard]] static auto toggle_master(const chart_document_t& chart,
                                            editor_interaction_state_t& state) -> bool;
    [[nodiscard]] static auto set_lane(editor_interaction_state_t& state,
                                       visual_event_kind_t kind, bool visible) -> bool;
    static void reveal_for_navigation(editor_interaction_state_t& state,
                                      visual_event_kind_t kind);
};

} // namespace wormedit
