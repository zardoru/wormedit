#include <wormedit/core/editor_bga_visibility.h>
#include <wormedit/core/interaction_state.h>
#include <wormedit/core/interaction_types.h>
#include <wormedit/core/vocabulary.h>

namespace wormedit {

auto editor_bga_visibility_t::toggle_master(const chart_document_t& chart,
                                            editor_interaction_state_t& state) -> bool {
    const auto mask = editor_bga_visible_lane_mask(
        chart, state.bga_revealed_lane_mask, state.bga_hidden_lane_mask);
    const bool visible = state.bga_lane_visible && mask != 0;
    if (!visible && mask == 0)
        return set_lane(state, visual_event_kind_t::background, true);
    state.bga_lane_visible = !visible;
    return state.bga_lane_visible;
}

auto editor_bga_visibility_t::set_lane(editor_interaction_state_t& state,
                                       visual_event_kind_t kind, bool visible) -> bool {
    const auto lane = editor_bga_lane_index(kind);
    if (!lane || kind == visual_event_kind_t::video) return false;

    const auto bit = static_cast<std::uint8_t>(1U << *lane);
    if (visible) {
        state.bga_revealed_lane_mask |= bit;
        state.bga_hidden_lane_mask &= static_cast<std::uint8_t>(~bit);
        state.bga_lane_visible = true;
    } else {
        state.bga_hidden_lane_mask |= bit;
    }
    return true;
}

void editor_bga_visibility_t::reveal_for_navigation(editor_interaction_state_t& state,
                                                   visual_event_kind_t kind) {
    if (const auto lane = editor_bga_lane_index(kind))
        state.bga_hidden_lane_mask &= static_cast<std::uint8_t>(~(1U << *lane));
    state.bga_lane_visible = true;
}

} // namespace wormedit
