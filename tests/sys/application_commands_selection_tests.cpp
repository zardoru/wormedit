// Commands on the selection: clear, delete, cut, copy and move to BGM.

#include "application_commands_area_request.h"
#include "application_commands_timing_fixture.h"
#include "session_window_overloads.h"
#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/commands/application_commands.h"
#include "sys/compose/actions/compose_note_to_bgm.h"
#include "sys/compose/input/compose_input.h"
#include "ui/frontend/actions.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

TEST_CASE("application command selection clear invokes producer-owned cursor restore once",
          "[unit][sys][application_commands][notifications]") {
    TimingInsertFixture fixture;
    int restored{};
    const auto original = wormedit::write_native_project(fixture.fixture.history.document).value;
    test_transport_t transport{fixture.application_state, true};
    transport.restore = [&] {
        ++restored;
        fixture.sink.post(wormedit::notification_severity_t::success, wormedit::notification_source_t::audio,
                          "Chart preview stopped; cursor restored.");
    };
    REQUIRE(fixture.invoke(application_command_kind_t::selection_clear).value);
    CHECK(restored == 1);
    fixture.center.drain_inbox(wormedit::notification_time_t{0});
    const auto entries = fixture.center.snapshot(4);
    REQUIRE(entries.size() == 1);
    CHECK(entries.front().message == "Chart preview stopped; cursor restored.");
    CHECK(wormedit::write_native_project(fixture.fixture.history.document).value == original);
}

TEST_CASE("Clearing an empty Compose selection is a silent no-op",
          "[sys][commands][selection-escape]") {
    TimingInsertFixture fixture;
    fixture.compose_state->clear_object_selection();
    fixture.compose_state->retained_selection_range.reset();
    fixture.compose_state->retained_canvas_selection_range.reset();
    fixture.compose_state->selected_canvas_measure.reset();
    const auto revision = fixture.fixture.history.document.revision;
    REQUIRE(fixture.invoke(application_command_kind_t::selection_clear).value);
    fixture.center.drain_inbox(wormedit::notification_time_t{});
    CHECK(fixture.center.size() == 0);
    CHECK(fixture.fixture.history.document.revision == revision);
    CHECK(fixture.fixture.history.selections.undo.empty());
}

TEST_CASE("Clearing Compose selection preserves the active tool and layer solo",
          "[unit][sys][commands][selection-escape]") {
    TimingInsertFixture fixture;
    auto& app = fixture.application_state;
    const bool layer_brush = GENERATE(false, true);
    app.project.compose_gesture.set_paint_tool(layer_brush
        ? wormedit::sys::paint_tool_t::semantic_layer : wormedit::sys::paint_tool_t::note);
    app.project.semantic_layer->semantic_layer_solo_active = true;
    const auto tool = app.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note);
    const auto brush = app.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::semantic_layer);
    REQUIRE(fixture.invoke(application_command_kind_t::selection_clear).value);
    CHECK(fixture.compose_state->selected_object_ids().empty());
    CHECK(fixture.compose_state->selected_note_ids().empty());
    CHECK(app.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note) == tool);
    CHECK(app.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::semantic_layer) == brush);
    CHECK(app.project.semantic_layer->semantic_layer_solo_active);
}

TEST_CASE("Escape cancels a mouse selection without clearing its committed selection",
          "[sys][commands][selection-history][selection-escape]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    auto& state = *fixture.compose_state;
    auto& history = fixture.fixture.history;
    const auto before = editor_selection_snapshot_t::from(state);
    REQUIRE(dispatch_editor_action(history, state,
        begin_editor_area_selection_action_t{10.0, 0.5, 0.0, 200.0}));
    REQUIRE(fixture.invoke(application_command_kind_t::selection_clear).value);
    CHECK_FALSE(state.is_pending());
    CHECK(editor_selection_snapshot_t::from(state) == before);
    CHECK(history.selections.undo.empty());
}

TEST_CASE("Selection Undo is routed without changing the document revision",
          "[sys][commands][selection-history]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    auto& state = *fixture.compose_state;
    auto& history = fixture.fixture.history;
    const auto before = editor_selection_snapshot_t::from(state);
    REQUIRE(fixture.invoke(application_command_kind_t::selection_clear).value);
    CHECK(state.selected_note_ids().empty());
    REQUIRE(fixture.invoke(application_command_kind_t::history_undo).value);
    CHECK(editor_selection_snapshot_t::from(state) == before);
    CHECK(history.document.revision == 9);
}

TEST_CASE("Clearing an area span is an undoable transient selection change",
          "[sys][commands][selection-history]") {
    using namespace wormedit;
    AreaFixture f;
    f.state.retained_selection_range = position_span_t{{measure_id_t{1}, 121}, {measure_id_t{1}, 620}};
    const auto before = editor_selection_snapshot_t::from(f.state);
    f.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_CLEAR;
    (void)f.dispatch();
    CHECK_FALSE(f.state.retained_selection_range);
    CHECK(apply_editor_history(f.history, f.state, true).changed);
    CHECK(editor_selection_snapshot_t::from(f.state) == before);
    CHECK(f.history.document.revision == 9);
}

namespace {
auto bmson_bgm_command_history() -> wormedit::document_history_t {
    std::ifstream input(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "bmson" / "published-vox-slicing.bmson",
                        std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    const auto parsed = wormedit::parse_bmson_bytes(std::as_bytes(std::span{bytes.data(), bytes.size()}));
    REQUIRE(parsed.value);
    auto song = *parsed.value;
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    return wormedit::document_history_t::from(std::move(song));
}

struct bmson_bgm_command_fixture_t {
    TimingInsertFixture route;
    wormedit::bgm_event_t original;
    std::size_t measure_index{};
    std::size_t source_channel_count{};

    bmson_bgm_command_fixture_t() {
        using namespace wormedit;
        auto& history = route.fixture.history;
        history = bmson_bgm_command_history();
        const auto& chart = history.document.charts.front();
        source_channel_count = chart.sound_channels.size();
        const auto measure = std::ranges::find_if(chart.measures, [](const auto& item) {
            return !item.bgm_events.empty();
        });
        REQUIRE(measure != chart.measures.end());
        measure_index = static_cast<std::size_t>(measure - chart.measures.begin());
        original = measure->bgm_events.front();
        const auto chart_id = chart.id;
        const auto lane = chart.lane_layouts.front().layout.lanes.front().id;
        const std::array events{original.id};
        REQUIRE(move_bgm_events_to_lane(history, chart_id, events, lane).applied);
        constexpr std::array snaps{std::uint64_t{4}};
        auto setup = editor_interaction_state_t::from(history, chart_id, lane, original.position, snaps, 4, 192);
        REQUIRE(setup);
        route.compose_state = std::move(*setup.state);
        route.compose_state->set_selected_notes({original.id});
        route.workspace.song = history.document.id;
        route.workspace.selected_chart = chart_id;
    }

    void check_stem_binding(const wormedit::bgm_event_t& restored) const {
        CHECK(restored.source_lane == original.source_lane);
        CHECK(restored.position == original.position);
        CHECK(restored.sound_channel_event == original.sound_channel_event);
        CHECK(restored.sound == original.sound);
    }

    void check_returned(bool successive) const {
        using namespace wormedit;
        const auto& chart = route.fixture.history.document.charts.front();
        CHECK(chart.sound_channels.size() == source_channel_count);
        CHECK(chart.find_note(original.id) == nullptr);
        const auto& events = chart.measures[measure_index].bgm_events;
        const auto restored = std::ranges::find(events, original.id, &bgm_event_t::id);
        REQUIRE(restored != events.end());
        check_stem_binding(*restored);
        CHECK(route.compose_state->selected_note_ids().empty());
        CHECK(route.compose_state->selected_object_ids().empty() == successive);
    }
};

} // namespace

TEST_CASE("Move to BGM availability includes BMSON without enabling other format families",
          "[sys][application_commands][note-to-bgm][bmson]") {
    using namespace wormedit;
    const auto family = GENERATE(format_family_t::bms, format_family_t::bmson, format_family_t::native_project,
        format_family_t::stepmania, format_family_t::osu_mania, format_family_t::midi, format_family_t::quaver);
    TimingInsertFixture f;
    auto& chart = f.fixture.history.document.charts.front();
    chart.source_family = family;
    CHECK(compose_move_to_bgm_available(chart, *f.compose_state, f.application_state) ==
          (family == format_family_t::bms || family == format_family_t::bmson));
}

TEST_CASE("Move to BGM commands return linked BMSON notes to their source stem in one undo step",
          "[sys][application_commands][note-to-bgm][bmson]") {
    using namespace wormedit;
    const auto successive = GENERATE(false, true);
    bmson_bgm_command_fixture_t f;
    auto& history = f.route.fixture.history;
    const auto before = write_native_project(history.document).value;
    const auto undo_count = history.undo.size();
    REQUIRE(f.route.invoke(successive ? application_command_kind_t::edit_move_next_to_bgm
                                     : application_command_kind_t::edit_move_to_bgm).value);
    f.check_returned(successive);
    CHECK(history.undo.size() == undo_count + 1);
    REQUIRE(f.route.invoke(application_command_kind_t::history_undo).value);
    CHECK(write_native_project(history.document).value == before);
}

TEST_CASE("Move to BGM application commands gate formats and retain rejection selection",
          "[unit][sys][application_commands][t424]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    auto& chart = fixture.fixture.history.document.charts.front();
    fixture.compose_state->set_selected_notes({object_id_t{3}, object_id_t{1}, object_id_t{2}});
    const auto original_selection = fixture.compose_state->selected_note_ids();
    const auto revision = fixture.fixture.history.document.revision;
    check_command(!fixture.invoke(application_command_kind_t::edit_move_to_bgm).value);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.compose_state->selected_note_ids() == original_selection);
    chart.source_family = format_family_t::bms;
    const auto moved = fixture.invoke(application_command_kind_t::edit_move_next_to_bgm);
    require_command(moved.value);
    check_command(fixture.compose_state->selected_note_ids() == std::vector{object_id_t{3}, object_id_t{2}});
    check_command(fixture.compose_state->selected_object_ids() == std::vector<editor_selection_object_t>{
        {editor_selection_object_kind_t::note, object_id_t{3}}, {editor_selection_object_kind_t::note, object_id_t{2}}});
    check_command(fixture.fixture.history.undo.size() == 1);
    check_command(fixture.fixture.history.document.charts.front().measures.front().bgm_events.front().id == object_id_t{1});
    check_command(undo_document_command(fixture.fixture.history));
}

TEST_CASE("Edit menu Delete stages stem and ordinary removal atomically",
          "[unit][sys][application_commands][mixed-delete][bmson]") {
    using namespace wormedit;
    const auto blocked = GENERATE(false, true);
    TimingInsertFixture f;
    auto& history = f.fixture.history;
    history.document.audio_assets = {{.id = asset_id_t{5}, .stream = {48000, 2, 480000, true}}};
    history.document.resources = {{.id = resource_id_t{6}, .asset = asset_id_t{5}, .roles = {resource_role_t::sample}}};
    auto& chart = history.document.charts.front();
    chart.source_family = format_family_t::bmson;
    chart.measures.front().notes.resize(2);
    auto& stem = chart.measures.front().notes.front();
    stem.sound = resource_id_t{6};
    stem.sound_channel_event = object_id_t{31};
    chart.bgm_source_lanes = {{.id = object_id_t{22}, .stem_channel = object_id_t{30}}};
    chart.sound_channels = {{.id = object_id_t{30}, .source_clip = {.id = clip_id_t{32}, .source = asset_id_t{5}},
        .events = {{.id = object_id_t{31}, .position = stem.position, .lane = stem.lane}}}};
    f.compose_state->set_selected_notes({object_id_t{1}, object_id_t{2}});
    f.compose_state->set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{1}},
                                       {editor_selection_object_kind_t::note, object_id_t{2}}});
    if (blocked) {
        chart.measures.front().bgm_events.push_back({.id = object_id_t{33},
            .position = {measure_id_t{1}, 720}, .source_lane = object_id_t{22},
            .sound = resource_id_t{6}, .sound_channel_event = object_id_t{34}});
        chart.sound_channels.front().events.push_back({.id = object_id_t{34},
            .position = {measure_id_t{1}, 720}, .continuation = true, .playable = false});
        f.compose_state->add_selected_object({editor_selection_object_kind_t::bgm_event, object_id_t{33}});
    }
    require_command(validate_document(history.document).empty());
    const auto before = write_native_project(history.document).value;
    const auto selection = f.compose_state->selected_object_ids();
    const auto result = f.invoke(application_command_kind_t::edit_delete);
    check_command(result.value != blocked);
    check_command(history.undo.size() == (blocked ? 0 : 1));
    if (blocked) {
        check_command(write_native_project(history.document).value == before);
        check_command(f.compose_state->selected_object_ids() == selection);
    } else {
        check_command(history.document.charts.front().measures.front().notes.empty());
        check_command(history.document.charts.front().measures.front().bgm_events.size() == 1);
        require_command(undo_document_command(history));
        check_command(write_native_project(history.document).value == before);
    }
}

namespace {
void add_selection_spans(TimingInsertFixture& f) {
    using namespace wormedit;
    auto& chart = f.fixture.history.document.charts.front();
    chart.kiai = {{.id = object_id_t{200}, .position = {measure_id_t{1}, 240}, .enabled = true},
                  {.id = object_id_t{201}, .position = {measure_id_t{1}, 480}, .enabled = false}};
    chart.sv_recipes = {{.id = recipe_id_t{300}, .name = "Selection recipe",
        .range = {{measure_id_t{1}, 0}, {measure_id_t{1}, 480}}, .output = sv_recipe_output_t::sv,
        .curve = sv_recipe_curve_t::linear, .parameters = {.value_from = {1, 1}, .value_to = {2, 1}}}};
    f.application_state.project.timing_recipe.kiai_selected_head = 200;
}

} // namespace

TEST_CASE("Registered Delete removes mixed notes timing Kiai and recipe with one Undo",
          "[sys][application_commands][gesture-delete]") {
    using namespace wormedit;
    TimingInsertFixture f;
    add_selection_spans(f);
    f.application_state.project.timing_recipe.recipe_selected = 300;
    f.compose_state->add_selected_object({editor_selection_object_kind_t::bpm_event, object_id_t{102}});
    const auto original = write_native_project(f.fixture.history.document).value;
    require_command(original.has_value());
    require_command(invoke_selection_command(f, "edit.delete").value.is_invoked());
    const auto& chart = f.fixture.history.document.charts.front();
    check_command(chart.measures.front().notes.size() == 2);
    check_command(chart.bpms.size() == 1);
    check_command(chart.kiai.empty());
    check_command(chart.sv_recipes.empty());
    check_command(f.application_state.project.timing_recipe.kiai_selected_head == 0);
    check_command(f.application_state.project.timing_recipe.recipe_selected == 0);
    check_command(f.fixture.history.undo.size() == 1);
    require_command(undo_document_command(f.fixture.history));
    check_command(write_native_project(f.fixture.history.document).value == original);
}

TEST_CASE("Registered Cut rejects a late stem deletion without publishing timing or clipboard",
          "[sys][application_commands][gesture-delete]") {
    using namespace wormedit;
    TimingInsertFixture f;
    add_selection_spans(f);
    auto& history = f.fixture.history;
    auto& chart = history.document.charts.front();
    chart.source_family = format_family_t::bmson;
    history.document.audio_assets = {{.id = asset_id_t{5}, .stream = {48000, 2, 480000, true}}};
    history.document.resources = {{.id = resource_id_t{6}, .asset = asset_id_t{5}, .roles = {resource_role_t::bgm}}};
    chart.bgm_source_lanes = {{.id = object_id_t{22}, .stem_channel = object_id_t{30}}};
    chart.sound_channels = {{.id = object_id_t{30}, .name = "Stem",
        .source_clip = {.id = clip_id_t{32}, .source = asset_id_t{5}, .end_frame = 480000},
        .events = {{.id = object_id_t{31}, .position = {measure_id_t{1}, 0}, .playable = false},
                   {.id = object_id_t{34}, .position = {measure_id_t{1}, 720}, .continuation = true, .playable = false}}}};
    chart.measures.front().bgm_events = {{.id = object_id_t{33}, .position = {measure_id_t{1}, 0},
        .source_lane = object_id_t{22}, .sound = resource_id_t{6}, .sound_channel_event = object_id_t{31}},
        {.id = object_id_t{35}, .position = {measure_id_t{1}, 720}, .source_lane = object_id_t{22},
         .sound = resource_id_t{6}, .sound_channel_event = object_id_t{34}}};
    f.compose_state->clear_object_selection();
    f.compose_state->set_selected_objects({{editor_selection_object_kind_t::bgm_event, object_id_t{33}},
        {editor_selection_object_kind_t::bgm_event, object_id_t{35}},
        {editor_selection_object_kind_t::bpm_event, object_id_t{102}}});
    f.application_state.project.clipboard.chart_clipboard = chart_clipboard_t{.source_song = song_id_t{999}, .source_chart = chart_id_t{999}};
    require_command(validate_document(history.document).empty());
    auto metadata_edit = history.document;
    metadata_edit.metadata.title = "Redo must survive rejection";
    require_command(static_cast<bool>(commit_document_command(history, std::move(metadata_edit), "Metadata edit")));
    require_command(undo_document_command(history));
    require_command(history.redo.size() == 1);
    const auto redo_bytes = write_native_project(history.redo.front().snapshot).value;
    const auto original = write_native_project(history.document).value;
    const auto selected = f.compose_state->selected_object_ids();
    const auto next_revision = history.next_revision;
    check_command(!invoke_selection_command(f, "edit.cut").value.is_invoked());
    check_command(write_native_project(history.document).value == original);
    check_command(history.undo.empty());
    check_command(history.next_revision == next_revision);
    require_command(history.redo.size() == 1);
    check_command(write_native_project(history.redo.front().snapshot).value == redo_bytes);
    check_command(f.compose_state->selected_object_ids() == selected);
    check_command(f.application_state.project.timing_recipe.kiai_selected_head == 200);
    require_command(f.application_state.project.clipboard.chart_clipboard.has_value());
    check_command(f.application_state.project.clipboard.chart_clipboard->source_song == song_id_t{999});
}

TEST_CASE("Registered Delete handles a span-only Kiai or recipe selection",
          "[sys][application_commands][gesture-delete]") {
    using namespace wormedit;
    const bool recipe = GENERATE(false, true);
    TimingInsertFixture f;
    add_selection_spans(f);
    f.compose_state->clear_object_selection();
    f.application_state.project.timing_recipe.kiai_selected_head = recipe ? 0 : 200;
    f.application_state.project.timing_recipe.recipe_selected = recipe ? 300 : 0;
    const auto original = write_native_project(f.fixture.history.document).value;
    require_command(invoke_selection_command(f, "edit.delete").value.is_invoked());
    const auto& chart = f.fixture.history.document.charts.front();
    check_command(chart.kiai.empty() == !recipe);
    check_command(chart.sv_recipes.empty() == recipe);
    check_command(chart.measures.front().notes.size() == 3);
    check_command(f.fixture.history.undo.size() == 1);
    require_command(undo_document_command(f.fixture.history));
    check_command(write_native_project(f.fixture.history.document).value == original);
}

TEST_CASE("Registered Cut publishes mixed copied objects with one Undo and Redo",
          "[sys][application_commands][gesture-delete]") {
    using namespace wormedit;
    TimingInsertFixture f;
    add_selection_spans(f);
    f.compose_state->add_selected_object({editor_selection_object_kind_t::bpm_event, object_id_t{102}});
    const auto original = write_native_project(f.fixture.history.document).value;
    require_command(invoke_selection_command(f, "edit.cut").value.is_invoked());
    require_command(f.application_state.project.clipboard.chart_clipboard.has_value());
    check_command(f.application_state.project.clipboard.chart_clipboard->objects.size() == 4);
    check_command(f.application_state.project.timing_recipe.kiai_selected_head == 0);
    const auto& chart = f.fixture.history.document.charts.front();
    check_command(chart.measures.front().notes.size() == 2);
    check_command(chart.bpms.size() == 1);
    check_command(chart.kiai.empty());
    check_command(chart.sv_recipes.size() == 1);
    check_command(f.fixture.history.undo.size() == 1);
    const auto cut = write_native_project(f.fixture.history.document).value;
    require_command(undo_document_command(f.fixture.history));
    check_command(write_native_project(f.fixture.history.document).value == original);
    require_command(redo_document_command(f.fixture.history));
    check_command(write_native_project(f.fixture.history.document).value == cut);
}

TEST_CASE("Registered Delete and Cut reject locked mixed selection atomically",
          "[sys][application_commands][gesture-delete]") {
    using namespace wormedit;
    const auto id = GENERATE("edit.delete", "edit.cut");
    TimingInsertFixture f;
    add_selection_spans(f);
    f.application_state.project.timing_recipe.timing_locked = true;
    f.application_state.project.clipboard.chart_clipboard = chart_clipboard_t{.source_song = song_id_t{999}, .source_chart = chart_id_t{999}};
    f.compose_state->add_selected_object({editor_selection_object_kind_t::bpm_event, object_id_t{102}});
    const auto original = write_native_project(f.fixture.history.document).value;
    const auto selection = f.compose_state->selected_object_ids();
    check_command(!invoke_selection_command(f, id).value.is_invoked());
    check_command(write_native_project(f.fixture.history.document).value == original);
    check_command(f.fixture.history.undo.empty());
    check_command(f.compose_state->selected_object_ids() == selection);
    check_command(f.application_state.project.timing_recipe.kiai_selected_head == 200);
    check_command(f.application_state.project.clipboard.chart_clipboard->source_song == song_id_t{999});
}

TEST_CASE("Registered recipe Copy and Cut retain recipes alongside selected objects",
          "[sys][application_commands][gesture-delete][clipboard]") {
    using namespace wormedit;
    const auto command = GENERATE("edit.copy", "edit.cut");
    TimingInsertFixture f;
    add_selection_spans(f);
    f.application_state.project.timing_recipe.recipe_selected = 300;
    require_command(invoke_selection_command(f, command).value.is_invoked());
    const auto& clipboard = f.application_state.project.clipboard.chart_clipboard;
    require_command(clipboard.has_value());
    check_command(clipboard->recipes.size() == 1);
    check_command(clipboard->objects.size() == 3);
    const bool cut = std::string_view{command} == "edit.cut";
    check_command(f.fixture.history.document.charts.front().sv_recipes.empty() == cut);
    check_command(f.fixture.history.undo.size() == (cut ? 1U : 0U));
    check_command(f.application_state.project.timing_recipe.recipe_selected == (cut ? 0U : 300U));
}

TEST_CASE("Registered menu verbs reject paste and pending gestures atomically", "[sys][gesture-verbs]") {
    using namespace wormedit;
    const auto id = GENERATE("edit.apply_quantize", "markers.add_bookmark", "selection.select_same_sound_chart",
        "edit.move_to_bgm", "transport.loop_selection", "transport.toggle_loop_selection",
        "measures.insert_before", "measures.insert_after", "measures.remove_empty",
        "measures.split_at_cursor");
    const int owner = GENERATE(0, 1, 2);
    TimingInsertFixture f;
    f.fixture.history.document.charts.front().source_family = format_family_t::bms;
    unsigned calls{};
    test_transport_t transport{f.application_state};
    transport.change_loop = [&](auto, auto, auto, auto, bool) { ++calls; return true; };
    if (owner == 1) f.application_state.project.clipboard.paste_session = application_command_state_t::paste_session_t{};
    else if (owner == 0) f.compose_state->active_gesture.emplace();
    const auto original = write_native_project(f.fixture.history.document).value;
    const auto selected = f.compose_state->selected_note_ids();
    check_command(!invoke_selection_command(f, id, owner == 2).value.is_invoked());
    check_command(write_native_project(f.fixture.history.document).value == original);
    check_command(f.compose_state->selected_note_ids() == selected);
    check_command(f.fixture.history.undo.empty());
    check_command(calls == 0);
}

TEST_CASE("Registered BGM move consumes chart order and rejects Timing focus", "[sys][gesture-verbs]") {
    using namespace wormedit;
    TimingInsertFixture f;
    f.fixture.history.document.charts.front().source_family = format_family_t::bms;
    f.compose_state->set_selected_notes({object_id_t{3}, object_id_t{1}, object_id_t{2}});
    f.application_state.project.compose_view.compose_timing_focus = true;
    check_command(!invoke_selection_command(f, "edit.move_to_bgm").value.is_invoked());
    f.application_state.project.compose_view.compose_timing_focus = false;
    for (const auto id : {1ULL, 2ULL, 3ULL}) {
        require_command(invoke_selection_command(f, "edit.move_next_to_bgm").value.is_invoked());
        check_command(f.fixture.history.document.charts.front().measures.front().bgm_events.back().id == object_id_t{id});
    }
    check_command(f.compose_state->selected_note_ids().empty());
    check_command(f.fixture.history.undo.size() == 3);
}
