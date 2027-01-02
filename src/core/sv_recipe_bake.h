#pragma once

#include <wormedit/core/sv_recipe.h>

namespace wormedit::sv_recipe_detail {

// A detached copy of the chart in which this recipe alone, enabled or not, became ordinary events
// ordered after the chart's own. The copy holds no recipes. Without a value there is always a diagnostic.
[[nodiscard]] auto materialize_sv_recipe(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> sv_recipe_export_bake_outcome_t;

} // namespace wormedit::sv_recipe_detail
