#pragma once

#include <wormedit/core/vocabulary.h>

#include <cstdint>
#include <vector>

namespace wormedit { struct sv_recipe_t; }

namespace wormedit::ui {
enum class timing_recipe_fixed_extent_t { point_count, step_rows };
// Which end of its span a bump touches.
enum class timing_recipe_bump_end_t { neither, first, last };

// One exact value as typed: a decimal or a fraction (see parse_exact_rational).
struct timing_recipe_rational_text_t {
    char text[64]{};
    auto operator==(const timing_recipe_rational_text_t&) const -> bool = default;
};

struct timing_recipe_lua_parameter_form_t {
    char name[129]{};
    timing_recipe_rational_text_t value{};
    auto operator==(const timing_recipe_lua_parameter_form_t&) const -> bool = default;
};
struct timing_recipe_impulse_form_t {
    timing_recipe_rational_text_t at{};
    timing_recipe_rational_text_t area{};
    auto operator==(const timing_recipe_impulse_form_t&) const -> bool = default;
};
struct timing_recipe_postprocess_form_t {
    wormedit::sv_recipe_postprocess_kind_t kind{wormedit::sv_recipe_postprocess_kind_t::multiply};
    wormedit::sv_recipe_normalization_t mode{wormedit::sv_recipe_normalization_t::preserve_displacement};
    wormedit::sv_recipe_bump_solve_t solve{wormedit::sv_recipe_bump_solve_t::y};
    timing_recipe_rational_text_t value{};
    auto operator==(const timing_recipe_postprocess_form_t&) const -> bool = default;
};
struct timing_recipe_form_t {
    static constexpr int integer_text_bytes = 32;

    char lua_source_reference[4097]{};
    char lua_entry_point[129]{"curve"};
    char lua_seed[32]{"0"};
    wormedit::sv_recipe_lua_mode_t lua_mode{wormedit::sv_recipe_lua_mode_t::pure};
    std::vector<timing_recipe_lua_parameter_form_t> lua_parameters;
    std::vector<std::uint32_t> lua_cycles;
    std::vector<timing_recipe_impulse_form_t> impulses;
    std::vector<timing_recipe_postprocess_form_t> postprocess;
    timing_recipe_rational_text_t finite_box_width_milliseconds{};
    bool lua_reload{};
    // The ready-made curve a Lua recipe uses; `custom` for a module of the user's own.
    wormedit::sv_curve_preset_t lua_preset{};
    wormedit::sv_recipe_output_t output{};
    wormedit::sv_recipe_curve_t curve{};
    wormedit::sv_recipe_sampling_mode_t sampling_mode{};
    wormedit::ui::timing_recipe_fixed_extent_t fixed_extent{};
    wormedit::ui::timing_recipe_rational_text_t value_from{};
    wormedit::ui::timing_recipe_rational_text_t value_to{};
    wormedit::ui::timing_recipe_rational_text_t shape{};
    wormedit::ui::timing_recipe_rational_text_t bump_start{};
    wormedit::ui::timing_recipe_rational_text_t bump_length{};
    // Kept apart from the texts, which are incomplete while one is being typed.
    timing_recipe_bump_end_t bump_end{};
    wormedit::ui::timing_recipe_rational_text_t bump_x{};
    wormedit::ui::timing_recipe_rational_text_t bump_y{};
    wormedit::ui::timing_recipe_rational_text_t tolerance{};
    wormedit::ui::timing_recipe_rational_text_t transition_duration{};
    bool transition_is_seconds{};
    wormedit::sv_recipe_repeat_kind_t repeat{};
    wormedit::ui::timing_recipe_rational_text_t repeat_beats{"1"};
    wormedit::sv_recipe_after_end_t after_end{};
    char fixed_point_count[integer_text_bytes]{};
    char fixed_step_rows[integer_text_bytes]{};
    char adaptive_max_points[integer_text_bytes]{};
    auto operator==(const timing_recipe_form_t&) const -> bool = default;
    [[nodiscard]] static auto from(const wormedit::sv_recipe_t&) -> timing_recipe_form_t;
    void refill(const wormedit::sv_recipe_t&);
};
} // namespace wormedit::ui
