#include "../../src/scripting/lua_curve.h"

#include <wormedit/core/sv_curve_presets.h>
#include <wormedit/core/sv_recipe.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <numeric>
#include <optional>
#include <vector>

using namespace wormedit;

namespace {

// One 4/4 measure, sampled on sixteenths with the preset's own values.
auto preset_values(sv_curve_preset_t id, std::vector<bpm_event_t> bpms = {},
                   std::optional<signed_rational_t> first_parameter = {}) -> std::vector<double> {
    const auto* preset = sv_curve_preset_definition_t::find(id);
    REQUIRE(preset);
    chart_document_t chart{.id = chart_id_t{1},
                           .measures = {{.id = measure_id_t{2}}, {.id = measure_id_t{3}}},
                           .bpms = std::move(bpms)};
    sv_recipe_t recipe{.id = recipe_id_t{4}, .name = "Preset", .range = {{measure_id_t{2}, 0}, {measure_id_t{3}, 0}},
                       .curve = sv_recipe_curve_t::lua_expression, .expression_source = std::string{preset->source},
                       .lua = sv_recipe_lua_t{}};
    recipe.sampling.fixed_point_count.reset();
    recipe.sampling.fixed_step_rows = chart.divisions_per_standard_measure / 16;
    for (const auto& parameter : preset->parameters)
        recipe.lua->parameters.push_back({.name = std::string{parameter.name}, .value = parameter.value});
    recipe.lua->entry_point = preset->entry_point;
    if (first_parameter) recipe.lua->parameters.front().value = *first_parameter;

    const scripting::lua_curve_backend_t backend;
    const sv_recipe_evaluation_scope_t scope{backend};
    const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    INFO((prepared.diagnostics.empty() ? "" : prepared.diagnostics.front().message));
    REQUIRE(prepared.ok());
    std::vector<double> values;
    for (std::uint64_t step = 0; step < 16; ++step)
        values.push_back(static_cast<double>(
            prepared.value.value_at(step * *recipe.sampling.fixed_step_rows).value_or(-1.0L)));
    return values;
}

auto average(const std::vector<double>& values) -> double {
    return std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
}

} // namespace

TEST_CASE("a wave swings around normal speed", "[lua-curve][sv-presets]") {
    const auto values = preset_values(sv_curve_preset_t::wave);
    CHECK(values.front() == 1.0);
    CHECK(std::ranges::max(values) == Catch::Approx(1.25));
    CHECK(std::ranges::min(values) == Catch::Approx(0.75));
    CHECK(average(values) == Catch::Approx(1.0));
}

TEST_CASE("a stutter jumps on every beat and keeps the average speed", "[lua-curve][sv-presets]") {
    const auto values = preset_values(sv_curve_preset_t::stutter);
    CHECK(std::vector(values.begin(), values.begin() + 5) == std::vector{2.5, 0.5, 0.5, 0.5, 2.5});
    CHECK(average(values) == Catch::Approx(1.0));
}

TEST_CASE("bounces and ramps start over where they should", "[lua-curve][sv-presets]") {
    const auto bounce = preset_values(sv_curve_preset_t::bounce);
    CHECK((bounce[0] == 0.5 && bounce[2] == 1.25 && bounce[4] == 0.5));
    const auto ramp = preset_values(sv_curve_preset_t::ramp);
    CHECK((ramp.front() == 0.5 && std::ranges::is_sorted(ramp) && ramp.back() < 1.5));
}

TEST_CASE("a random curve stays within its swing and repeats exactly", "[lua-curve][sv-presets]") {
    const auto values = preset_values(sv_curve_preset_t::random);
    CHECK(std::ranges::all_of(values, [](double value) { return value >= 0.75 && value <= 1.25; }));
    CHECK(std::ranges::adjacent_find(values) == values.end());
    CHECK(preset_values(sv_curve_preset_t::random) == values);
}

TEST_CASE("steady speed cancels each BPM change", "[lua-curve][sv-presets]") {
    const auto quarter = chart_document_t{}.divisions_per_standard_measure / 4;
    const auto bpm = [&](std::uint64_t id, std::uint32_t beat, std::uint64_t value) {
        return bpm_event_t{.id = object_id_t{id}, .position = {measure_id_t{2}, beat * quarter},
                           .beats_per_minute = {static_cast<std::int64_t>(value), 1}};
    };
    // Stored out of order, as after an insertion.
    const std::vector bpms{bpm(10, 0, 120), bpm(12, 2, 60), bpm(11, 1, 240)};
    const auto values = preset_values(sv_curve_preset_t::steady, bpms);
    CHECK((values[0] == 1.0 && values[3] == 1.0));
    CHECK((values[4] == 0.5 && values[7] == 0.5));
    CHECK((values[8] == 2.0 && values[15] == 2.0));
    CHECK(preset_values(sv_curve_preset_t::steady, bpms, signed_rational_t{240, 1})[4] == 1.0);
}
