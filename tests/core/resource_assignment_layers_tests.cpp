#include "resource_assignment_scenarios.h"
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/semantic_layer_editor.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::resource_assignment_fixture;

namespace {

auto place_at(document_history_t& history, std::uint32_t division, resource_id_t resource)
    -> document_command_result_t {
    return apply_resource_placement(
        history,
        {.chart = chart_id_t{2}, .resource = resource,
         .position = {measure_id_t{3}, division}, .lane = lane_id_t{1},
         .kind = resource_placement_kind_t::sample_note});
}

} // namespace

TEST_CASE("sound layer defaults group sounds, undo as one step and tag painted notes",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    const auto set =
        apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                             .resources = {resource_id_t{1}, resource_id_t{2}},
                                             .layers = {layer_id_t{7}, layer_id_t{8}}});
    REQUIRE(set);
    REQUIRE(history.document.charts.front().sound_layer_defaults.size() == 2);
    CHECK(history.undo.size() == 1);

    REQUIRE(place_at(history, 480, resource_id_t{2}));
    const auto& painted = history.document.charts.front().measures.front().notes.back();
    CHECK(painted.sound == resource_id_t{2});
    CHECK(painted.semantic_layers == std::vector<layer_id_t>{layer_id_t{7}, layer_id_t{8}});

    const auto same =
        apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                             .resources = {resource_id_t{1}},
                                             .layers = {layer_id_t{7}, layer_id_t{8}}});
    CHECK_FALSE(same);
    CHECK(same.diagnostics.empty());

    REQUIRE(undo_document_command(history));
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().sound_layer_defaults.empty());
}

TEST_CASE("placement layers resolve through one rule for every placement kind",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    REQUIRE(apply_sound_layer_defaults(
        history,
        {.chart = chart_id_t{2}, .resources = {resource_id_t{1}}, .layers = {layer_id_t{7}}}));
    const auto& chart = history.document.charts.front();
    const std::optional<std::vector<layer_id_t>> none_armed;
    const std::optional<std::vector<layer_id_t>> no_layer{std::vector<layer_id_t>{}};
    const std::optional<std::vector<layer_id_t>> drums{std::vector{layer_id_t{8}}};

    CHECK(resolve_placement_layers(chart, none_armed, resource_id_t{1}) ==
          std::vector<layer_id_t>{layer_id_t{7}});
    CHECK(resolve_placement_layers(chart, none_armed, std::nullopt).empty());
    CHECK(resolve_placement_layers(chart, no_layer, resource_id_t{1}).empty());
    CHECK(resolve_placement_layers(chart, drums, resource_id_t{1}) ==
          std::vector<layer_id_t>{layer_id_t{8}});

    // A sample note and a BGM event take their layers from the same rule.
    for (const auto kind : {resource_placement_kind_t::sample_note,
                            resource_placement_kind_t::bgm_event}) {
        auto fresh = document_history_t::from(layered_sound_song());
        REQUIRE(apply_sound_layer_defaults(
            fresh,
            {.chart = chart_id_t{2}, .resources = {resource_id_t{1}}, .layers = {layer_id_t{7}}}));
        const auto armed = apply_resource_placement(
            fresh,
            {.chart = chart_id_t{2}, .resource = resource_id_t{1},
             .position = {measure_id_t{3}, 480}, .lane = lane_id_t{1}, .kind = kind,
             .semantic_layers = std::vector{layer_id_t{8}}});
        REQUIRE(armed);
        const auto& measure = fresh.document.charts.front().measures.back();
        const auto layers = kind == resource_placement_kind_t::sample_note
            ? measure.notes.back().semantic_layers : measure.bgm_events.back().semantic_layers;
        CHECK(layers == std::vector<layer_id_t>{layer_id_t{8}});
    }
}

TEST_CASE("a sound without layer defaults paints an untagged note",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    REQUIRE(place_at(history, 480, resource_id_t{2}));
    CHECK(history.document.charts.front().measures.front().notes.back().semantic_layers.empty());
}

TEST_CASE("sound layer defaults can be cleared and skip layers locked after assignment",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    REQUIRE(apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                                 .resources = {resource_id_t{1}},
                                                 .layers = {layer_id_t{7}, layer_id_t{8}}}));
    REQUIRE(apply_semantic_layer_edit(
        history,
        wormedit::update_edit_t<wormedit::semantic_layer_edit_value_t>{
            .chart = chart_id_t{2},
            .id = layer_id_t{7},
            .value = {
                .name = "Vocal", .color = {1.0, 0.5, 0.0, 1.0}, .visible = true, .locked = true}}));
    CHECK(sound_default_layers_for_placement(history.document.charts.front(), resource_id_t{1}) ==
          std::vector<layer_id_t>{layer_id_t{8}});

    REQUIRE(apply_sound_layer_defaults(
        history, {.chart = chart_id_t{2}, .resources = {resource_id_t{1}}, .layers = {}}));
    CHECK(history.document.charts.front().sound_layer_defaults.empty());
}

TEST_CASE("sound layer defaults reject bad batches atomically",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    const auto good_resources = std::vector<resource_id_t>{resource_id_t{1}, resource_id_t{2}};
    CHECK(has_code(apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                                        .resources = {resource_id_t{1}},
                                                        .layers = {layer_id_t{99}}}),
                   diagnostic_code_t::invalid_id));
    CHECK(has_code(apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                                        .resources = {resource_id_t{1}},
                                                        .layers = {layer_id_t{7}, layer_id_t{7}}}),
                   diagnostic_code_t::invalid_id));
    CHECK(has_code(apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                                        .resources = {resource_id_t{1}},
                                                        .layers = {layer_id_t{9}}}),
                   diagnostic_code_t::unsupported_feature));
    CHECK(has_code(
        apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                             .resources = {resource_id_t{1}, resource_id_t{404}},
                                             .layers = {layer_id_t{7}}}),
        diagnostic_code_t::invalid_id));
    CHECK(
        has_code(apply_sound_layer_defaults(
                     history, {.chart = chart_id_t{2}, .resources = {}, .layers = {layer_id_t{7}}}),
                 diagnostic_code_t::invalid_resolution));
    CHECK(has_code(apply_sound_layer_defaults(history, {.chart = chart_id_t{77},
                                                        .resources = good_resources,
                                                        .layers = {layer_id_t{7}}}),
                   diagnostic_code_t::invalid_id));
    CHECK(history.document.charts.front().sound_layer_defaults.empty());
    CHECK(history.undo.empty());
    CHECK(history.document.revision == 4);
}

TEST_CASE("deleting a layer or a sound removes its sound layer defaults",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    REQUIRE(apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                                 .resources = {resource_id_t{2}, resource_id_t{5}},
                                                 .layers = {layer_id_t{7}, layer_id_t{8}}}));
    REQUIRE(apply_semantic_layer_edit(
        history, wormedit::delete_edit_t<wormedit::semantic_layer_edit_value_t>{
                     .chart = chart_id_t{2}, .id = layer_id_t{7}}));
    for (const auto& entry : history.document.charts.front().sound_layer_defaults)
        CHECK(entry.layers == std::vector<layer_id_t>{layer_id_t{8}});
    REQUIRE(validate_document(history.document).empty());

    REQUIRE(apply_resource_deletion(history, resource_id_t{5}));
    REQUIRE(history.document.charts.front().sound_layer_defaults.size() == 1);
    CHECK(history.document.charts.front().sound_layer_defaults.front().resource ==
          resource_id_t{2});
    REQUIRE(validate_document(history.document).empty());

    REQUIRE(apply_semantic_layer_edit(
        history, wormedit::delete_edit_t<wormedit::semantic_layer_edit_value_t>{
                     .chart = chart_id_t{2}, .id = layer_id_t{8}}));
    CHECK(history.document.charts.front().sound_layer_defaults.empty());
}

TEST_CASE("validation reports dangling sound layer defaults",
          "[unit][core][resources][semantic-layer-editor]") {
    auto song = layered_sound_song();
    song.charts.front().sound_layer_defaults = {
        {.resource = resource_id_t{404}, .layers = {layer_id_t{7}}},
        {.resource = resource_id_t{1}, .layers = {layer_id_t{99}}},
        {.resource = resource_id_t{1}, .layers = {}}};
    const auto diagnostics = validate_document(song);
    CHECK(std::ranges::any_of(diagnostics, [](const auto& d) {
        return d.code == diagnostic_code_t::dangling_resource;
    }));
    CHECK(std::ranges::any_of(diagnostics, [](const auto& d) {
        return d.code == diagnostic_code_t::duplicate_id;
    }));
    CHECK(diagnostics.size() >= 4);
}

TEST_CASE("sound layer membership adds and removes one layer across a group",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    REQUIRE(apply_sound_layer_defaults(
        history,
        {.chart = chart_id_t{2}, .resources = {resource_id_t{1}}, .layers = {layer_id_t{7}}}));
    const auto group = std::vector<resource_id_t>{resource_id_t{1}, resource_id_t{2}};
    REQUIRE(apply_sound_layer_membership(
        history,
        {.chart = chart_id_t{2}, .resources = group, .layer = layer_id_t{8}, .member = true}));
    const auto& defaults = history.document.charts.front().sound_layer_defaults;
    REQUIRE(defaults.size() == 2);
    CHECK(defaults[0].layers == std::vector<layer_id_t>{layer_id_t{7}, layer_id_t{8}});
    CHECK(defaults[1].layers == std::vector<layer_id_t>{layer_id_t{8}});

    const auto same = apply_sound_layer_membership(
        history,
        {.chart = chart_id_t{2}, .resources = group, .layer = layer_id_t{8}, .member = true});
    CHECK_FALSE(same);
    CHECK(same.diagnostics.empty());

    REQUIRE(apply_sound_layer_membership(
        history,
        {.chart = chart_id_t{2}, .resources = group, .layer = layer_id_t{8}, .member = false}));
    REQUIRE(history.document.charts.front().sound_layer_defaults.size() == 1);
    CHECK(history.document.charts.front().sound_layer_defaults.front().layers ==
          std::vector<layer_id_t>{layer_id_t{7}});
    CHECK(validate_document(history.document).empty());
}

TEST_CASE("sound layer membership rejects locked additions and unknown targets",
          "[unit][core][resources][semantic-layer-editor]") {
    auto history = document_history_t::from(layered_sound_song());
    const auto group = std::vector<resource_id_t>{resource_id_t{1}};
    CHECK(has_code(
        apply_sound_layer_membership(
            history,
            {.chart = chart_id_t{2}, .resources = group, .layer = layer_id_t{9}, .member = true}),
        diagnostic_code_t::unsupported_feature));
    CHECK(has_code(
        apply_sound_layer_membership(
            history,
            {.chart = chart_id_t{2}, .resources = group, .layer = layer_id_t{99}, .member = true}),
        diagnostic_code_t::invalid_id));
    CHECK(has_code(
        apply_sound_layer_membership(
            history,
            {.chart = chart_id_t{2}, .resources = group, .layer = layer_id_t{99}, .member = false}),
        diagnostic_code_t::invalid_id));
    CHECK(history.undo.empty());
    CHECK(history.document.charts.front().sound_layer_defaults.empty());
}

namespace {

auto sound_note_layers_history() -> document_history_t {
    auto song = layered_sound_song();
    auto& notes = song.charts.front().measures.front().notes;
    notes.push_back({.id = object_id_t{30}, .position = {measure_id_t{3}, 480},
        .lane = lane_id_t{1}, .sound = resource_id_t{1}, .semantic_layers = {layer_id_t{8}}});
    notes.push_back({.id = object_id_t{31}, .position = {measure_id_t{3}, 720},
        .lane = lane_id_t{1}, .sound = resource_id_t{2}});
    return document_history_t::from(std::move(song));
}

void check_sound_note_assignment(bool overwrite) {
    auto history = sound_note_layers_history();
    REQUIRE(apply_sound_layer_membership(history, {.chart = chart_id_t{2},
                                                   .resources = {resource_id_t{1}},
                                                   .layer = layer_id_t{7},
                                                   .overwrite_note_layers = overwrite}));
    const auto& notes = history.document.charts.front().measures.front().notes;
    const auto expected = std::vector{layer_id_t{overwrite ? 7U : 8U}};
    CHECK(notes[0].semantic_layers == std::vector{layer_id_t{7}});
    CHECK(notes[1].semantic_layers == expected);
    CHECK(notes[2].semantic_layers.empty());
    CHECK(history.undo.size() == 1);
}

void check_sound_note_assignment_undo_and_paint() {
    auto history = sound_note_layers_history();
    const auto original = write_native_project(history.document).value;
    REQUIRE(apply_sound_layer_membership(
        history,
        {.chart = chart_id_t{2}, .resources = {resource_id_t{1}}, .layer = layer_id_t{7}}));
    REQUIRE(place_at(history, 240, resource_id_t{1}));
    CHECK(history.document.charts.front().measures.front().notes.back().semantic_layers ==
          std::vector{layer_id_t{7}});
    REQUIRE(undo_document_command(history));
    REQUIRE(undo_document_command(history));
    CHECK(write_native_project(history.document).value == original);
}

} // namespace

TEST_CASE("sound layers tag matching notes and optionally overwrite existing layers",
          "[unit][core][resources][sound-note-layers]") {
    check_sound_note_assignment(false);
    check_sound_note_assignment(true);
    check_sound_note_assignment_undo_and_paint();
}

TEST_CASE("sound layer overwrite rejects locked note memberships atomically",
          "[unit][core][resources][sound-note-layers]") {
    auto history = sound_note_layers_history();
    history.document.charts.front().measures.front().notes[1].semantic_layers = {layer_id_t{9}};
    const auto original = write_native_project(history.document).value;
    CHECK_FALSE(apply_sound_layer_membership(history, {.chart = chart_id_t{2},
                                                       .resources = {resource_id_t{1}},
                                                       .layer = layer_id_t{7},
                                                       .overwrite_note_layers = true}));
    CHECK(write_native_project(history.document).value == original);
    CHECK(history.undo.empty());
}
