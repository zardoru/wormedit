#include <wormedit/core/command.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace wormedit;

namespace {
constexpr std::uint64_t beat = 240;

// Two 4/4 measures with a tap on each of the given rows; rows repeat to make chords.
auto chart_with_notes(const std::vector<std::uint64_t>& rows) -> chart_document_t {
    chart_document_t chart{.id = chart_id_t{10}, .divisions_per_standard_measure = 960,
        .measures = {{.id = measure_id_t{1}, .definition = {{1, 1}, meter_t{4, 4}}},
                     {.id = measure_id_t{2}, .definition = {{1, 1}, meter_t{4, 4}}}}};
    for (std::size_t note = 0; note < rows.size(); ++note)
        chart.measures[rows[note] / 960].notes.push_back({.id = object_id_t{100 + note},
            .position = {measure_id_t{1 + rows[note] / 960}, rows[note] % 960}, .lane = lane_id_t{1}});
    return chart;
}

auto repeating(sv_recipe_repeat_t repeat) -> sv_recipe_t {
    return {.id = recipe_id_t{1}, .name = "repeat", .range = {{measure_id_t{1}, 0}, {measure_id_t{2}, 0}},
            .curve = sv_recipe_curve_t::bump,
            .parameters = {.bump_start = {0, 1}, .bump_length = {1, 4}, .bump_x = {3, 1}, .bump_y = {1, 2}},
            .repeat = repeat};
}

auto teleport() -> sv_recipe_t {
    auto recipe = repeating({sv_recipe_repeat_kind_t::note_to_note});
    recipe.parameters = {.bump_start = {0, 1}, .bump_length = {1, 11}, .bump_x = {10, 1}, .bump_y = {1, 10}};
    recipe.postprocess = {{.kind = sv_recipe_postprocess_kind_t::balance_bump, .solve = sv_recipe_bump_solve_t::x}};
    return recipe;
}

struct step_t {
    std::uint64_t row{};
    double value{};
    auto operator==(const step_t&) const -> bool = default;
};

auto steps(const chart_document_t& chart, const sv_recipe_t& recipe) -> std::vector<step_t> {
    const auto sampled = sample_sv_recipe(chart, recipe);
    INFO((sampled.diagnostics.empty() ? "no diagnostic" : sampled.diagnostics.front().message));
    REQUIRE(sampled);
    std::vector<step_t> result;
    for (const auto& point : sampled.points) result.push_back({point.absolute_row, point.value});
    return result;
}

// The distance covered between two rows, in rows at normal speed.
auto distance(const std::vector<step_t>& points, std::uint64_t from, std::uint64_t to) -> double {
    double covered{};
    for (std::size_t point = 0; point < points.size(); ++point) {
        const auto begin = std::max(from, points[point].row);
        const auto end = std::min(to, point + 1 < points.size() ? points[point + 1].row : to);
        if (begin < end) covered += points[point].value * static_cast<double>(end - begin);
    }
    return covered;
}

auto rejection(const chart_document_t& chart, const sv_recipe_t& recipe) -> std::string {
    const auto sampled = sample_sv_recipe(chart, recipe);
    return sampled.diagnostics.empty() ? std::string{} : sampled.diagnostics.front().message;
}
} // namespace

TEST_CASE("a note-to-note recipe runs its curve once in every gap", "[unit][sv-recipe][repeat]") {
    // A chord counts once, a mine is not hit, and the chart keeps its speed outside the gaps.
    auto chart = chart_with_notes({beat, 2 * beat, 2 * beat, 3 * beat + 120});
    chart.measures.front().notes.push_back({.id = object_id_t{200}, .position = {measure_id_t{1}, beat + 60},
                                            .lane = lane_id_t{2}, .kind = note_kind_t::mine});
    CHECK(steps(chart, repeating({sv_recipe_repeat_kind_t::note_to_note})) ==
          std::vector<step_t>{{0, 1}, {beat, 3}, {beat + 60, .5}, {2 * beat, 3}, {2 * beat + 90, .5},
                              {3 * beat + 120, 1}, {960, 1}});
}

TEST_CASE("a note on the recipe's end closes its last gap", "[unit][sv-recipe][repeat]") {
    const auto chart = chart_with_notes({0, 960});
    CHECK(steps(chart, repeating({sv_recipe_repeat_kind_t::note_to_note})) ==
          std::vector<step_t>{{0, 3}, {240, .5}, {960, .5}});
}

TEST_CASE("a recipe from each note stops at its length or the next note", "[unit][sv-recipe][repeat]") {
    const auto chart = chart_with_notes({0, 120, 3 * beat});
    CHECK(steps(chart, repeating({sv_recipe_repeat_kind_t::each_note, {1, 1}})) ==
          std::vector<step_t>{{0, 3}, {30, .5}, {120, 3}, {180, .5}, {360, 1}, {3 * beat, 3}, {3 * beat + 60, .5}, {960, .5}});
}

TEST_CASE("a beat repeat does not drift when its length falls between rows", "[unit][sv-recipe][repeat]") {
    auto recipe = repeating({sv_recipe_repeat_kind_t::beats, {1, 7}});
    recipe.curve = sv_recipe_curve_t::constant;
    recipe.parameters.value_from = {2, 1};
    const auto points = steps(chart_with_notes({}), recipe);
    REQUIRE(points.size() == 29);
    for (std::size_t repeat = 0; repeat < 28; ++repeat)
        CHECK(points[repeat].row == static_cast<std::uint64_t>(std::llround(static_cast<double>(repeat) * 240.0 / 7.0)));
}

TEST_CASE("Teleport keeps every note's spacing inside the speeds osu! allows", "[unit][sv-recipe][repeat]") {
    // Gaps of 1/2, 1/6, 1/4 and 1 beat, and two rows one apart.
    const std::vector<std::uint64_t> notes{0, 120, 160, 220, 460, 461, 960};
    const auto points = steps(chart_with_notes(notes), teleport());
    for (std::size_t note = 1; note < notes.size(); ++note) {
        CAPTURE(notes[note]);
        CHECK(distance(points, notes[note - 1], notes[note]) ==
              Catch::Approx(static_cast<double>(notes[note] - notes[note - 1])));
    }
    const auto [slowest, fastest] = std::ranges::minmax(points, {}, &step_t::value);
    CHECK(slowest.value == Catch::Approx(.1));
    CHECK(fastest.value <= 10.0);
}

TEST_CASE("Teleport can freeze first and jump last", "[unit][sv-recipe][repeat]") {
    auto recipe = teleport();
    recipe.parameters.bump_start = {10, 11};
    const std::vector<std::uint64_t> notes{0, 120, 160, 960};
    const auto points = steps(chart_with_notes(notes), recipe);
    CHECK(points.front().value == Catch::Approx(.1));
    CHECK(std::ranges::max(points, {}, &step_t::value).value <= 10.0);
    for (std::size_t note = 1; note < notes.size(); ++note)
        CHECK(distance(points, notes[note - 1], notes[note]) ==
              Catch::Approx(static_cast<double>(notes[note] - notes[note - 1])));
}

TEST_CASE("Teleport balances against speed changes inside a gap", "[unit][sv-recipe][repeat]") {
    auto chart = chart_with_notes({0, 2 * beat});
    chart.scrolls = {{.id = object_id_t{50}, .position = {measure_id_t{1}, beat}, .multiplier = {2, 1}}};
    chart.sv_recipes = {teleport()};
    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(compiled);
    std::vector<step_t> points;
    for (const auto& point : compiled.points) points.push_back({point.absolute_row, point.value});
    CHECK(distance(points, 0, 2 * beat) == Catch::Approx(3.0 * beat));
}

TEST_CASE("a repeating recipe follows note edits", "[unit][sv-recipe][repeat]") {
    song_document_t song{.id = song_id_t{1}};
    song.charts.push_back(chart_with_notes({0, 480, 960}));
    song.charts.front().sv_recipes = {teleport()};
    const auto before = sv_recipe_prepared_t::from(song.charts.front(), song.charts.front().sv_recipes.front());
    REQUIRE(before.diagnostics.empty());
    auto edited = song.charts.front();
    edited.measures.front().notes.back().position.row = 240;
    const auto index = measure_index_t::from(edited);
    REQUIRE(index);
    CHECK(before.value.has_matching_geometry(song.charts.front(), *index));
    CHECK_FALSE(before.value.has_matching_geometry(edited, *index));
    CHECK(steps(edited, teleport())[2].row == 240);
}

TEST_CASE("a repeating recipe multiplies with the recipe it overlaps", "[unit][sv-recipe][repeat]") {
    auto chart = chart_with_notes({0, 480, 960});
    auto half = repeating({});
    half.id = recipe_id_t{2};
    half.curve = sv_recipe_curve_t::constant;
    half.parameters.value_from = {1, 2};
    chart.sv_recipes = {repeating({sv_recipe_repeat_kind_t::note_to_note}), half};
    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(compiled);
    std::vector<step_t> points;
    for (const auto& point : compiled.points) points.push_back({point.absolute_row, point.value});
    CHECK(points == std::vector<step_t>{{0, 1.5}, {120, .25}, {480, 1.5}, {600, .25}, {960, 1}});
}

TEST_CASE("curves restart in each repeat with their own points", "[unit][sv-recipe][repeat]") {
    auto recipe = repeating({sv_recipe_repeat_kind_t::note_to_note});
    recipe.curve = sv_recipe_curve_t::linear;
    recipe.parameters = {.value_from = {1, 1}, .value_to = {2, 1}};
    recipe.sampling.fixed_point_count = 3;
    // Uneven gaps would never divide evenly; each rounds its own points.
    CHECK(steps(chart_with_notes({0, 240, 340, 960}), recipe) ==
          std::vector<step_t>{{0, 1}, {120, 1.5}, {240, 1}, {290, 1.5}, {340, 1}, {650, 1.5}, {960, 1.5}});
}

TEST_CASE("repeats reject what they cannot do and say why", "[unit][sv-recipe][repeat]") {
    const auto chart = chart_with_notes({0, 960});
    CHECK(rejection(chart, repeating({sv_recipe_repeat_kind_t::beats, {0, 1}})).contains("above 0 beats"));
    auto impulse = repeating({sv_recipe_repeat_kind_t::note_to_note});
    impulse.impulses = {{.at = {0, 1}, .area = {1, 1}}};
    CHECK(rejection(chart, impulse).contains("Impulses"));
    auto dense = repeating({sv_recipe_repeat_kind_t::beats, {1, 240}});
    dense.range.end = {measure_id_t{2}, 960};
    dense.curve = sv_recipe_curve_t::constant;
    CHECK(rejection(chart, dense).empty());
    auto many = chart;
    for (std::uint64_t measure = 3; measure <= 6; ++measure)
        many.measures.push_back({.id = measure_id_t{measure}, .definition = {{1, 1}, meter_t{4, 4}}});
    dense.range.end = {measure_id_t{6}, 0};
    CHECK(rejection(many, dense).contains("needs 4800 SV points"));
    // On a fine grid only the first repeats are looked at.
    auto fine = many;
    fine.divisions_per_standard_measure = 1'000'000'000;
    dense.repeat.beats = {1, 1'000'000};
    CHECK(rejection(fine, dense).contains("needs more than 65536 SV points"));
}

TEST_CASE("a project keeps a recipe's repeat and leaves it out when off", "[unit][sv-recipe][repeat][native-project]") {
    song_document_t song{.id = song_id_t{1}};
    song.charts.push_back(chart_with_notes({}));
    song.charts.front().sv_recipes = {repeating({sv_recipe_repeat_kind_t::each_note, {3, 2}})};
    const auto written = write_native_project(song);
    REQUIRE(written.value);
    const auto loaded = parse_native_project(*written.value);
    REQUIRE(loaded.value);
    CHECK(loaded.value->charts.front().sv_recipes == song.charts.front().sv_recipes);
    song.charts.front().sv_recipes.front().repeat = {};
    const auto plain = write_native_project(song);
    REQUIRE(plain.value);
    CHECK_FALSE(plain.value->contains("\"repeat\":"));
}
