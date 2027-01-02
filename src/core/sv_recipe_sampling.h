#pragma once

#include <wormedit/core/sv_recipe.h>

#include <cstdint>
#include <vector>

// Chooses the rows a recipe is evaluated at and evaluates it there: fixed or adaptive points, one
// Lua session, and one curve per repeat.
namespace wormedit::sv_recipe_detail {

struct sampled_emissions_t {
    std::vector<sv_recipe_emission_t> emissions;
    bool tolerance_met{true};
};

// Points in a fixed schedule over `span` rows, including one on the exclusive end.
[[nodiscard]] auto fixed_emission_count(const sv_recipe_t& recipe, std::uint64_t span) -> std::uint64_t;

// Where the recipe's curve starts over, in order and without overlaps. Empty when it runs once.
[[nodiscard]] auto recipe_cycles(const chart_document_t& chart, const sv_recipe_t& recipe,
                                 const measure_index_t& index, const sv_recipe_row_range_t& range)
    -> std::vector<sv_recipe_row_range_t>;
// The bump's rows inside one cycle. The end rounds up: a jump that lasts a little longer needs less
// speed to cover the same distance, where a shorter one could need more than a game allows.
[[nodiscard]] auto bump_rows(const sv_recipe_t& recipe, const sv_recipe_row_range_t& cycle)
    -> sv_recipe_row_range_t;

// Both validate the recipe first. A Lua recipe needs a current sv_recipe_evaluation_scope_t.
[[nodiscard]] auto sample_script_emissions(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> diagnosed_t<sampled_emissions_t>;
[[nodiscard]] auto sample_cycles(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> diagnosed_t<sampled_emissions_t>;

} // namespace wormedit::sv_recipe_detail
