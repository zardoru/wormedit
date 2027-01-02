#pragma once

#include <wormedit/core/sv_recipe.h>

#include <optional>

namespace wormedit::sv_recipe_detail {

// Compiles the candidate's output family as if the candidate were stored in the chart: in place of
// `replacing_recipe`, or after every stored recipe when there is none.
[[nodiscard]] auto compile_sv_recipe_preview(const chart_document_t& chart, const sv_recipe_prepared_t& candidate,
                                             std::optional<recipe_id_t> replacing_recipe)
    -> sv_recipe_compilation_outcome_t;

} // namespace wormedit::sv_recipe_detail
