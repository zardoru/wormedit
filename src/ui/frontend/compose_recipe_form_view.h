#pragma once

#include "compose.h"

#include <wormedit/core/id.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/* The selected SV recipe's editable form, as stored in the document. name and expression_source
   are valid for the frame; expression_source is the frozen module source of a Lua recipe.
   status_text carries the last preview or apply diagnostic. Held as indirect_t in compose_view_t,
   so only the recipe panel, the view builders and their tests include this header. */
namespace wormedit::ui {
struct compose_recipe_sample_view_t {
    std::uint64_t absolute_row{};
    double value{};
    auto operator==(const compose_recipe_sample_view_t&) const -> bool = default;
};
struct compose_recipe_impulse_box_view_t {
    std::uint64_t entry_row{}, exit_row{};
    double raw_area{}, area{}, realized_area{}, area_error{}, width_milliseconds{};
    auto operator==(const compose_recipe_impulse_box_view_t&) const -> bool = default;
};
// A whole-note grid the recipe can sample on, as rows between points ("1/16" is 1/16 of a
// standard measure).
struct compose_recipe_spacing_view_t {
    std::uint64_t denominator{};
    std::uint64_t rows{};
    auto operator==(const compose_recipe_spacing_view_t&) const -> bool = default;
};
// A vertex of the selected recipe's whole-span shape: `position` and `value` both in [0, 1],
// the value normalized to the span's own range (a flat curve sits at 0.5).
struct compose_recipe_shape_point_view_t {
    double position{};
    double value{};
    auto operator==(const compose_recipe_shape_point_view_t&) const -> bool = default;
};
// One line of the selected recipe's plot: `count` shape points from `first`.
enum class compose_recipe_shape_role_t { other, selected, result };
struct compose_recipe_shape_line_view_t {
    compose_recipe_shape_role_t role{};
    std::size_t first{};
    std::size_t count{};
    auto operator==(const compose_recipe_shape_line_view_t&) const -> bool = default;
};
// What the selected recipe and the ones it overlaps multiply to at one place.
struct compose_recipe_reading_view_t {
    // "M3:1"
    std::string place;
    double result{};
    // The chart's own value there when it is not 1.
    std::optional<double> chart_value;
    // The place across the selected recipe's span; nothing outside it.
    std::optional<double> position;
    auto operator==(const compose_recipe_reading_view_t&) const -> bool = default;
};
struct compose_recipe_form_view_t {
    std::vector<compose_recipe_sample_view_t> sampled_points;
    std::vector<compose_recipe_spacing_view_t> spacing_options;
    std::vector<compose_recipe_shape_point_view_t> shape_points;
    std::vector<compose_recipe_shape_line_view_t> shape_lines;
    std::optional<compose_recipe_reading_view_t> reading;
    // Set when a drag made the recipe overlap another one: "Multiplies with Rise, M2:3 to M2:4".
    std::string overlap_note;
    bool can_trim_overlap{};
    double shape_minimum{};
    double shape_maximum{};
    // The shape and lane show the edited candidate rather than the stored recipe.
    bool previewing{};
    std::vector<compose_recipe_impulse_box_view_t> impulse_boxes;
    std::size_t composed_point_count{};
    bool evaluation_busy{};
    std::vector<std::string_view> postprocess_labels;
    bool visible{};
    bool enabled{};
    wormedit::recipe_id_t recipe_id{};
    wormedit::recipe_id_t definition_id{};
    std::string_view name{};
    std::string_view expression_source{};
    std::string_view status_text{};
    wormedit::ui::timing_recipe_form_t form{};
    auto operator==(const compose_recipe_form_view_t&) const -> bool = default;
    void reset();
};
} // namespace wormedit::ui
