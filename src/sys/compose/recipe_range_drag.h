#pragma once

#include "ui/frontend/frame_input.h"

#include <wormedit/core/interaction_state.h>
#include <wormedit/core/sv_recipe.h>

#include <optional>

namespace wormedit::sys {

// A drag of a recipe's edge or body in the Compose field. The live preview and the edit on release
// both go through propose(), so they land on the same rows.
struct recipe_range_drag_t {
    const document_history_t& history;
    const editor_interaction_state_t& state;
    const editor_interaction_view_model_t& view;
    bool is_downscroll{};
    bool is_timing_locked{};

    [[nodiscard]] auto propose(const wormedit::ui::recipe_drag_input_t& pointer) const
        -> proposal_outcome_t<sv_recipe_range_drag_t>;
};

// A recipe to start editing from: 1x to 2x across the span, a point on every sixteenth.
[[nodiscard]] auto new_sv_recipe(const chart_document_t& chart, position_span_t range, sv_recipe_output_t output)
    -> sv_recipe_t;

// The first recipe that `after` overlaps and `before`, the same recipe with an older range, did not.
[[nodiscard]] auto new_recipe_overlap(const chart_document_t& chart, const measure_index_t& measures,
                                      const sv_recipe_t& before, const sv_recipe_t& after)
    -> std::optional<sv_recipe_overlap_t>;

} // namespace wormedit::sys
