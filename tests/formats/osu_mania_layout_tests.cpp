#include "osu_mania_test_fixture.h"

#include <wormedit/core/lane_profile_switch.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace wormedit::osu_mania_test;

namespace {

auto note_at_source_time(const wormedit::chart_document_t& chart, std::int64_t time)
    -> const wormedit::note_t* {
    const auto marker = ",192," + std::to_string(time) + ",";
    for (const auto& measure : chart.measures)
        for (const auto& note : measure.notes)
            if (note.provenance.source_spelling.read().contains(marker)) return &note;
    return nullptr;
}

auto position_for_source_time(const wormedit::chart_document_t& chart, std::int64_t time)
    -> std::optional<wormedit::local_position_t> {
    const auto* note = note_at_source_time(chart, time);
    return note ? std::optional{note->position} : std::nullopt;
}

auto lane_for_source(const wormedit::chart_document_t& chart, std::string_view prefix)
    -> std::optional<wormedit::lane_id_t> {
    const auto* note = source_note(chart, prefix);
    return note ? std::optional{note->lane} : std::nullopt;
}

auto lane_for_source_time(const wormedit::chart_document_t& chart, std::int64_t time)
    -> std::optional<wormedit::lane_id_t> {
    const auto* note = note_at_source_time(chart, time);
    return note ? std::optional{note->lane} : std::nullopt;
}

auto lane_near_source_time(const wormedit::chart_document_t& chart, std::int64_t x,
                          std::int64_t time, std::int64_t maximum_error)
    -> std::optional<wormedit::lane_id_t> {
    const auto prefix = std::to_string(x) + ",192,";
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            const auto& source = note.provenance.source_spelling.read();
            if (!source.starts_with(prefix)) continue;
            const auto begin = prefix.size();
            const auto end = source.find(',', begin);
            if (end == std::string::npos) continue;
            std::int64_t candidate{};
            const auto parsed = std::from_chars(source.data() + begin, source.data() + end,
                                                candidate);
            if (parsed.ec == std::errc{} && parsed.ptr == source.data() + end &&
                std::llabs(candidate - time) <= maximum_error)
                return note.lane;
        }
    }
    return std::nullopt;
}

void check_quantized_source_times(const wormedit::chart_document_t& before,
                                  const wormedit::chart_document_t& after) {
    const auto original = note_source_times(before);
    const auto exported = note_source_times(after);
    REQUIRE(exported.size() == original.size());
    for (std::size_t index = 0; index < original.size(); ++index)
        CHECK(std::llabs(exported[index] - original[index]) <= 1);
}

auto position_near_source_time(const wormedit::chart_document_t& chart, std::int64_t time)
    -> std::optional<wormedit::local_position_t> {
    const auto exact = position_for_source_time(chart, time);
    return exact ? exact : position_for_source_time(chart, time + 1);
}

} // namespace

TEST_CASE("osu!mania supports every layout from 1K through 18K",
          "[unit][format][osu-mania][lanes]") {
    const auto source_for_keys = [](std::int64_t keys) {
        return std::string{"osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:"} +
               std::to_string(keys) +
               "\n[TimingPoints]\n0,500,4,0,0,100,1,0\n[HitObjects]\n"
               "0,192,0,1,0,0:0:0:0:\n512,192,500,1,0,0:0:0:0:\n";
    };
    for (std::int64_t keys = 1; keys <= 18; ++keys) {
        CAPTURE(keys);
        const auto source = source_for_keys(keys);
        const auto result = wormedit::parse_osu_mania_bytes(bytes(source));
        REQUIRE(result.value.has_value());

        const auto& chart = result.value->charts.front();
        REQUIRE(chart.lane_layouts.size() == 1);
        REQUIRE(chart.lane_layouts.front().layout.lanes.size() == static_cast<std::size_t>(keys));
        CHECK(wormedit::validate_document(*result.value).empty());
        const auto first = lane_for_source(chart, "0,192,0,");
        const auto last = lane_for_source(chart, "512,192,500,");
        REQUIRE(first.has_value());
        REQUIRE(last.has_value());
        CHECK(*first == chart.lane_layouts.front().layout.lanes.front().id);
        CHECK(*last == chart.lane_layouts.front().layout.lanes.back().id);
    }
}

TEST_CASE("osu!mania rejects key counts outside 1K through 18K",
          "[unit][format][osu-mania][lanes][negative]") {
    for (const auto keys : {0, 19}) {
        CAPTURE(keys);
        const auto source =
            std::string{"osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:"} +
            std::to_string(keys) + "\n[TimingPoints]\n0,500,4,0,0,100,1,0\n[HitObjects]\n";
        const auto result = parse_inline(source);
        CHECK_FALSE(result.value.has_value());
        CHECK(has_code(result, wormedit::osu_mania_parse_diagnostic_code_t::invalid_difficulty));
    }
}

TEST_CASE("osu!mania writer preserves every lane from 1K through 18K",
          "[unit][format][osu-mania][writer][lanes]") {
    for (std::int64_t keys = 1; keys <= 18; ++keys) {
        CAPTURE(keys);
        std::string source = "osu file format v14\n[General]\nMode:3\n[Metadata]\nTitle:Keys\n"
                             "[Difficulty]\nCircleSize:" +
                             std::to_string(keys) +
                             "\n[TimingPoints]\n0,500,4,0,0,100,1,0\n[HitObjects]\n";
        source += "0,192,0,1,0,\n";
        source += "512,192,1000,1,0,\n";
        for (std::int64_t lane = 0; lane < keys; ++lane) {
            const auto x = ((2 * lane + 1) * 256) / keys;
            source += std::to_string(x) + ",192," + std::to_string(2000 + lane * 100) + ",1,0,\n";
        }
        const auto imported = parse_inline(source);
        REQUIRE(imported.value.has_value());
        CHECK(wormedit::validate_document(*imported.value).empty());
        const auto written = write_inline(*imported.value);
        REQUIRE(written.value.has_value());
        CHECK(written.ok());
        CHECK(written.value->find("CircleSize:" + std::to_string(keys)) != std::string::npos);

        const auto reimported = parse_inline(*written.value);
        REQUIRE(reimported.value.has_value());
        CHECK(wormedit::validate_document(*reimported.value).empty());
        const auto& chart = reimported.value->charts.front();
        REQUIRE(chart.lane_layouts.size() == 1);
        REQUIRE(chart.lane_layouts.front().layout.lanes.size() == static_cast<std::size_t>(keys));
        const auto first_boundary = lane_for_source_time(chart, 0);
        const auto last_boundary = lane_for_source_time(chart, 1000);
        REQUIRE(first_boundary.has_value());
        REQUIRE(last_boundary.has_value());
        CHECK(*first_boundary == chart.lane_layouts.front().layout.lanes.front().id);
        CHECK(*last_boundary == chart.lane_layouts.front().layout.lanes.back().id);
        for (std::int64_t lane = 0; lane < keys; ++lane) {
            const auto x = ((2 * lane + 1) * 256) / keys;
            const auto position =
                "" + std::to_string(x) + ",192," + std::to_string(2000 + lane * 100) + ",";
            const auto actual_lane = lane_for_source(chart, position);
            REQUIRE(actual_lane.has_value());
            CHECK(*actual_lane ==
                  chart.lane_layouts.front().layout.lanes[static_cast<std::size_t>(lane)].id);
        }
    }
}

TEST_CASE("osu!mania key counts 1 through 18 preserve rewired measure geometry",
          "[unit][format][osu-mania][writer][lanes][rewiring]") {
    constexpr std::array<std::int64_t, 4> boundary_times{1000, 1500, 2499, 2500};

    for (std::int64_t keys = 1; keys <= 18; ++keys) {
        CAPTURE(keys);
        std::string source{rewiring_source};
        const auto circle_size = source.find("CircleSize:4");
        REQUIRE(circle_size != std::string::npos);
        source.replace(circle_size, std::string_view{"CircleSize:4"}.size(),
                       "CircleSize:" + std::to_string(keys));

        std::string lane_objects;
        for (std::int64_t lane = 0; lane < keys; ++lane) {
            const auto x = ((2 * lane + 1) * 256) / keys;
            for (const auto time : {400 + lane * 10, 2000 + lane * 10, 3000 + lane * 10}) {
                lane_objects += std::to_string(x) + ",192," + std::to_string(time) + ",1,0,\n";
            }
        }
        const auto hit_objects = source.find("[HitObjects]\n");
        REQUIRE(hit_objects != std::string::npos);
        source.insert(hit_objects + std::string_view{"[HitObjects]\n"}.size(), lane_objects);

        const auto imported = parse_inline(source);
        REQUIRE(imported.value.has_value());
        CHECK(imported.ok());
        CHECK(wormedit::validate_document(*imported.value).empty());
        const auto& source_chart = imported.value->charts.front();
        REQUIRE(source_chart.lane_layouts.size() == 1);
        REQUIRE(source_chart.lane_layouts.front().layout.lanes.size() ==
                static_cast<std::size_t>(keys));

        const auto written = write_inline(*imported.value);
        REQUIRE(written.value.has_value());
        CHECK(written.ok());
        const auto reimported = parse_inline(*written.value);
        REQUIRE(reimported.value.has_value());
        CHECK(reimported.ok());
        CHECK(wormedit::validate_document(*reimported.value).empty());
        const auto& round_tripped = reimported.value->charts.front();
        REQUIRE(round_tripped.lane_layouts.size() == 1);
        REQUIRE(round_tripped.lane_layouts.front().layout.lanes.size() ==
                static_cast<std::size_t>(keys));
        check_quantized_source_times(source_chart, round_tripped);

        REQUIRE(round_tripped.measures.size() == source_chart.measures.size());
        for (std::size_t measure = 0; measure < source_chart.measures.size(); ++measure) {
            const auto& before = source_chart.measures[measure].definition;
            const auto& after = round_tripped.measures[measure].definition;
            CHECK(after.length == before.length);
        }

        for (std::int64_t lane = 0; lane < keys; ++lane) {
            const auto x = ((2 * lane + 1) * 256) / keys;
            const auto time = 400 + lane * 10;
            const auto prefix = std::to_string(x) + ",192," + std::to_string(time) + ",";
            const auto before = lane_for_source(source_chart, prefix);
            const auto after = lane_near_source_time(round_tripped, x, time, 1);
            REQUIRE(before.has_value());
            REQUIRE(after.has_value());
            CHECK(
                *before ==
                source_chart.lane_layouts.front().layout.lanes[static_cast<std::size_t>(lane)].id);
            CHECK(
                *after ==
                round_tripped.lane_layouts.front().layout.lanes[static_cast<std::size_t>(lane)].id);
        }

        for (const auto time : boundary_times) {
            CAPTURE(time);
            const auto before = position_for_source_time(source_chart, time);
            const auto after = position_near_source_time(round_tripped, time);
            REQUIRE(before.has_value());
            REQUIRE(after.has_value());
            CHECK(after->measure == before->measure);
            CHECK(after->row == before->row);
        }
    }
}

TEST_CASE("osu!mania writer rejects layouts outside 1K through 18K while the model stays generic",
          "[unit][format][osu-mania][writer][lanes][negative]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:1
[TimingPoints]
0,500,4,0,0,100,1,0
[HitObjects]
256,192,0,1,0,
)osu";
    const auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());

    auto empty_layout = *imported.value;
    empty_layout.charts.front().lane_layouts.front().layout.lanes.clear();
    empty_layout.charts.front().input_profile = {};
    empty_layout.charts.front().measures.front().notes.clear();
    const auto empty_result = write_inline(empty_layout);
    CHECK_FALSE(empty_result.value.has_value());
    CHECK(std::ranges::any_of(empty_result.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::invalid_layout;
    }));

    auto nineteen_keys = *imported.value;
    auto& layout = nineteen_keys.charts.front().lane_layouts.front().layout;
    for (std::uint32_t order = 1; order < 19; ++order) {
        layout.lanes.push_back({.id = wormedit::lane_id_t{10'000 + order},
                                .name = "Key " + std::to_string(order + 1),
                                .role = wormedit::lane_role_t::playable,
                                .display_order = order});
    }
    CHECK(wormedit::validate_document(nineteen_keys).empty());
    const auto nineteen_result = write_inline(nineteen_keys);
    CHECK_FALSE(nineteen_result.value.has_value());
    CHECK(std::ranges::any_of(nineteen_result.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::invalid_layout;
    }));
}

TEST_CASE("osu mania imports bind lanes without changing exported chart bytes", "[osu][default-input]") {
    auto parsed = fixture("mania-tags-bookmarks-kiai.osu");
    REQUIRE(parsed.value);
    const auto& input = parsed.value->charts.front().input_profile;
    CHECK(input.bindings.size() == parsed.value->charts.front().lane_layouts.front().layout.lanes.size());
    CHECK(input.bindings.front().key == wormedit::physical_key_t::digit_1);
    const auto bound = write_inline(*parsed.value);
    parsed.value->charts.front().input_profile = {};
    const auto unbound = write_inline(*parsed.value);
    CHECK(bound.value == unbound.value);
}

namespace {

void check_osu_split_layout(const wormedit::lane_layout_t& actual,
                            const wormedit::lane_layout_t& expected) {
    CHECK(actual.profile_id == expected.profile_id);
    CHECK(actual.split_stage == expected.split_stage);
    CHECK(actual.split_after_column == expected.split_after_column);
    REQUIRE(actual.lanes.size() == expected.lanes.size());
    for (std::size_t index = 0; index < expected.lanes.size(); ++index) {
        CHECK(actual.lanes[index].id == expected.lanes[index].id);
        CHECK(actual.lanes[index].role == expected.lanes[index].role);
        CHECK(actual.lanes[index].stage == expected.lanes[index].stage);
        CHECK(actual.lanes[index].display_order == expected.lanes[index].display_order);
        CHECK(actual.lanes[index].key_color == expected.lanes[index].key_color);
    }
}

void check_ordinary_osu_class(wormedit::lane_key_color_t actual, std::uint32_t keys,
                              std::uint32_t column) {
    // Ordinary even-key osu layouts mirror their classes around the center.
    CHECK(actual == (std::min(column, keys - column - 1) % 2 == 0
        ? wormedit::lane_key_color_t::white : wormedit::lane_key_color_t::black));
}

void require_specialstyle(bool value) { REQUIRE(value); }

void check_specialstyle(bool value) { CHECK(value); }

auto specialstyle_x(std::uint32_t keys, std::uint32_t column) -> std::string {
    return std::to_string((2 * column + 1) * 512 / (2 * keys)) + ",192,";
}

auto specialstyle_source(std::uint32_t keys, std::string_view style) -> std::string {
    auto source = "osu file format v14\n[General]\nMode:3\n" + std::string{style} +
        "[Difficulty]\nCircleSize:" + std::to_string(keys) +
        "\n[TimingPoints]\n0,500,4,0,0,100,1,0\n[HitObjects]\n";
    for (std::uint32_t column = 0; column < keys; ++column)
        source += specialstyle_x(keys, column) + std::to_string(column * 100) + ",1,0,0:0:0:0:\n";
    return source;
}

void check_specialstyle_lanes(const wormedit::chart_document_t& chart, std::uint32_t keys, bool special) {
    const auto& layout = chart.lane_layouts.front().layout;
    check_specialstyle(layout.split_stage == (special && keys > 10));
    require_specialstyle(layout.lanes.size() == keys);
    for (std::uint32_t column = 0; column < keys; ++column) {
        CAPTURE(column);
        const auto& lane = layout.lanes[column];
        check_specialstyle(lane_for_source(chart, specialstyle_x(keys, column)) == lane.id);
        check_specialstyle(lane.role == wormedit::lane_role_t::playable);
        if (!special) check_ordinary_osu_class(lane.key_color, keys, column);
        else if (column == 0) check_specialstyle(lane.key_color == wormedit::lane_key_color_t::scratch);
    }
}

} // namespace

TEST_CASE("osu SpecialStyle layouts survive native and osu roundtrips",
          "[unit][format][osu-mania][lanes]") {
    using namespace wormedit;
    for (const auto keys : osu_special_style_keys) {
        for (const auto style : {"", "SpecialStyle:0\n", "SpecialStyle:1\n", "SpecialStyle:2\n"}) {
            CAPTURE(keys, style);
            const auto imported = parse_inline(specialstyle_source(keys, style));
            require_specialstyle(imported.value.has_value());
            const auto& chart = imported.value->charts.front();
            check_specialstyle_lanes(chart, keys, std::string_view(style) == "SpecialStyle:1\n");
            const auto& layout = chart.lane_layouts.front().layout;
            const auto reopened = native_reopen(*imported.value);
            const auto& profile = reopened.charts.front().input_profile;
            check_osu_split_layout(reopened.charts.front().lane_layouts.front().layout, layout);
            check_specialstyle(profile.profile_id == chart.input_profile.profile_id);
            check_specialstyle(profile.bindings.size() == chart.input_profile.bindings.size());
            const auto exported = write_inline(reopened);
            require_specialstyle(exported.value.has_value());
            const auto reimported = parse_inline(*exported.value);
            require_specialstyle(reimported.value.has_value());
            check_osu_split_layout(reimported.value->charts.front().lane_layouts.front().layout, layout);
            check_specialstyle(validate_document(*reimported.value).empty());
        }
    }
}

TEST_CASE("Selected SpecialStyle layout replaces retained osu style on export",
          "[format][osu-mania][scratchpad-specialstyle]") {
    using namespace wormedit;
    for (const auto keys : osu_special_style_keys) {
        const auto source = "osu file format v14\n[General]\nMode:3\nSpecialStyle:0\n"
            "[Difficulty]\nCircleSize:" + std::to_string(keys) +
            "\n[TimingPoints]\n0,500,4,0,0,100,1,0\n[HitObjects]\n16,192,100,1,0,0:0:0:0:\n";
        auto parsed = parse_inline(source);
        require_specialstyle(parsed.value.has_value());
        auto history = document_history_t::from(*parsed.value);
        const auto id = history.document.charts.front().id;
        const auto position = history.document.charts.front().lane_layouts.front().position;
        require_specialstyle(static_cast<bool>(apply_lane_profile_switch(
            history, id, position, make_osu_mania_profile(keys, true)->layout)));
        auto exported = write_inline(native_reopen(history.document));
        require_specialstyle(exported.value.has_value());
        check_specialstyle(exported.value->find("SpecialStyle:1") != std::string::npos);
        check_specialstyle(exported.value->find("SpecialStyle:0") == std::string::npos);
        auto reopened = parse_inline(*exported.value);
        require_specialstyle(reopened.value.has_value());
        check_specialstyle(reopened.value->charts.front().lane_layouts.front().layout.profile_id.ends_with("-specialstyle"));
        require_specialstyle(static_cast<bool>(apply_lane_profile_switch(
            history, id, position, make_osu_mania_profile(keys)->layout)));
        exported = write_inline(history.document, {.preserve_unknown_fields = false});
        require_specialstyle(exported.value.has_value());
        check_specialstyle(exported.value->find("SpecialStyle:0") != std::string::npos);
    }
}
