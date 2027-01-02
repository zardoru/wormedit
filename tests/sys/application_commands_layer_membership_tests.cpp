// Layer locks and the membership of selected, painted and right-clicked notes.

#include "../support/stale_action_assertions.h"
#include "application_commands_area_fixture.h"
#include "sys/compose/compose_semantic_layer_commands.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/semantic_layer_editor.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>
#include <vector>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

namespace {
void check_layer_lock(bool condition) { CHECK(condition); }

void require_layer_lock(bool condition) { REQUIRE(condition); }

} // namespace

TEST_CASE("Layer row lock commands round trip through shared history and undo",
          "[unit][sys][commands][application_commands]") {
    using namespace wormedit;
    AreaFixture fixture;
    fixture.history.document.charts.front().semantic_layers = {
        {.id = layer_id_t{7}, .name = "Layer", .color = {32, 64, 128, 255}},
        {.id = layer_id_t{9}, .name = "Other", .color = {64, 128, 32, 255}}};
    const auto update = [&](bool locked) {
        return apply_semantic_layer_edit(
            fixture.history, wormedit::update_edit_t<wormedit::semantic_layer_edit_value_t>{
                                 .chart = chart_id_t{7},
                                 .id = layer_id_t{9},
                                 .value = {.name = "Other",
                                           .color = {64.0 / 255, 128.0 / 255, 32.0 / 255, 1},
                                           .visible = true,
                                           .locked = locked}});
    };
    require_layer_lock(update(true).applied);
    check_layer_lock(!fixture.history.document.charts.front().semantic_layers.front().locked);
    check_layer_lock(fixture.history.document.charts.front().semantic_layers.back().locked);
    require_layer_lock(update(false).applied);
    check_layer_lock(!fixture.history.document.charts.front().semantic_layers.back().locked);
    require_layer_lock(undo_document_command(fixture.history));
    check_layer_lock(fixture.history.document.charts.front().semantic_layers.back().locked);
    require_layer_lock(undo_document_command(fixture.history));
    check_layer_lock(!fixture.history.document.charts.front().semantic_layers.back().locked);
}

namespace {
void seed_membership_fixture(AreaFixture& fixture, bool locked = false) {
    using namespace wormedit;
    auto& chart = fixture.history.document.charts.front();
    chart.semantic_layers = {
        {.id = layer_id_t{7}, .name = "First", .color = {32, 64, 128, 255}, .locked = locked},
        {.id = layer_id_t{8}, .name = "Second", .color = {64, 128, 32, 255}}};
    chart.measures.front().notes[0].semantic_layers = {layer_id_t{7}};
    chart.measures.front().notes[1].semantic_layers = {layer_id_t{8}};
    fixture.state.set_selected_notes({object_id_t{1}, object_id_t{2}});
}

void check_membership(bool condition) { CHECK(condition); }

void require_membership(bool condition) { REQUIRE(condition); }

} // namespace

TEST_CASE("Compose No layer assigns mixed selection in one step and binds target after success",
          "[unit][sys][application_commands][semantic-layer]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture);
    const auto original = fixture.history.document;
    bool none = false;
    std::optional<layer_id_t> target = layer_id_t{7};
    const auto result = apply_compose_layer_assignment(fixture.history, fixture.state, 9, true, {}, none, target);
    require_membership(static_cast<bool>(result));
    check_membership(static_cast<bool>(none));
    check_membership(static_cast<bool>(!(target)));
    check_membership(static_cast<bool>(fixture.history.undo.size() == 1));
    check_membership(static_cast<bool>(fixture.state.selected_note_ids().size() == 2));
    for (const auto& note : fixture.history.document.charts.front().measures.front().notes)
        check_membership(static_cast<bool>(note.semantic_layers.empty()));
    require_membership(static_cast<bool>(undo_document_command(fixture.history)));
    check_membership(static_cast<bool>(write_native_project(fixture.history.document).value == write_native_project(original).value));
}

TEST_CASE("Compose semantic-layer assignment includes selected BGM events with selected notes",
          "[unit][sys][application_commands][semantic-layer][bgm]") {
    using namespace wormedit;
    AreaFixture fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.semantic_layers = {
        {.id = layer_id_t{7}, .name = "Old", .color = {32, 64, 128, 255}},
        {.id = layer_id_t{8}, .name = "Target", .color = {64, 128, 32, 255}}};
    chart.bgm_source_lanes = {{.id = object_id_t{30}, .name = "BGM"}};
    chart.measures.front().bgm_events = {{.id = object_id_t{20},
                                          .position = {measure_id_t{1}, 240},
                                          .source_lane = object_id_t{30},
                                          .semantic_layers = {layer_id_t{7}}}};
    fixture.state.set_selected_notes({object_id_t{1}});
    fixture.state.set_selected_objects({
        {editor_selection_object_kind_t::note, object_id_t{1}},
        {editor_selection_object_kind_t::bgm_event, object_id_t{20}}});
    bool target_none = false;
    std::optional<layer_id_t> target = layer_id_t{7};
    const auto assigned = apply_compose_layer_assignment(
        fixture.history, fixture.state, fixture.history.document.revision,
        false, layer_id_t{8}, target_none, target);
    REQUIRE(static_cast<bool>(assigned));
    const auto& assigned_chart = fixture.history.document.charts.front();
    CHECK(assigned_chart.measures.front().notes.front().semantic_layers ==
          std::vector{layer_id_t{8}});
    CHECK(assigned_chart.measures.front().bgm_events.front().semantic_layers ==
          std::vector{layer_id_t{8}});
    CHECK(fixture.history.undo.size() == 1);
    CHECK(fixture.state.selected_note_ids() == std::vector{object_id_t{1}});
    CHECK(fixture.state.selected_object_ids().size() == 2);
}

TEST_CASE("Compose rejected clear and replacement preserve target and selection",
          "[unit][sys][application_commands][semantic-layer]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture, true);
    const auto original = fixture.history.document;
    const auto selection = fixture.state.selected_note_ids();
    bool none = false;
    std::optional<layer_id_t> target = layer_id_t{7};
    for (const auto clear : {true, false}) {
        const auto result = apply_compose_layer_assignment(fixture.history, fixture.state, 9,
            clear, layer_id_t{8}, none, target);
        check_membership(static_cast<bool>(!(result)));
        check_membership(static_cast<bool>(!(result.diagnostics.empty())));
        check_membership(static_cast<bool>(!(none)));
        check_membership(static_cast<bool>(target == layer_id_t{7}));
        check_membership(static_cast<bool>(fixture.state.selected_note_ids() == selection));
        check_membership(static_cast<bool>(write_native_project(fixture.history.document).value == write_native_project(original).value));
        check_membership(static_cast<bool>(fixture.history.undo.empty()));
    }
}

TEST_CASE("Compose No layer paint clears mixed memberships once and undo restores each source",
          "[unit][sys][application_commands][semantic-layer][paint]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture);
    const auto original = fixture.history.document;
    require_membership(static_cast<bool>(begin_compose_layer_paint(fixture.history, fixture.state, true, {}, object_id_t{1}, true)));
    require_membership(static_cast<bool>(dispatch_editor_action(fixture.history, fixture.state,
        update_semantic_layer_paint_gesture_action_t{object_id_t{2}, true})));
    require_membership(static_cast<bool>(finish_compose_layer_paint(fixture.history, fixture.state, {})));
    check_membership(static_cast<bool>(fixture.history.undo.size() == 1));
    check_membership(static_cast<bool>(!(fixture.state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>())));
    check_membership(static_cast<bool>(fixture.state.selected_note_ids().size() == 2));
    for (const auto& note : fixture.history.document.charts.front().measures.front().notes)
        check_membership(static_cast<bool>(note.semantic_layers.empty()));
    require_membership(static_cast<bool>(undo_document_command(fixture.history)));
    check_membership(static_cast<bool>(write_native_project(fixture.history.document).value == write_native_project(original).value));
}

TEST_CASE("Compose No layer paint rejects locked membership and exposes status diagnostic",
          "[unit][sys][application_commands][semantic-layer][paint]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture, true);
    const auto original = fixture.history.document;
    require_membership(static_cast<bool>(begin_compose_layer_paint(fixture.history, fixture.state, true, {}, object_id_t{2}, true)));
    require_membership(static_cast<bool>(dispatch_editor_action(fixture.history, fixture.state,
        update_semantic_layer_paint_gesture_action_t{object_id_t{1}, true})));
    const auto result = finish_compose_layer_paint(fixture.history, fixture.state, {});
    check_membership(static_cast<bool>(!(result)));
    require_membership(static_cast<bool>(!(result.diagnostics.empty())));
    check_membership(static_cast<bool>(result.diagnostics.front().message.find("locked") != std::string::npos));
    check_membership(static_cast<bool>(!(fixture.state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>())));
    check_membership(static_cast<bool>(write_native_project(fixture.history.document).value == write_native_project(original).value));
    check_membership(static_cast<bool>(fixture.history.undo.empty()));
    check_membership(static_cast<bool>(fixture.state.selected_note_ids().size() == 2));
}

TEST_CASE("Compose ordinary layer paint replaces other sources while toggling its own target",
          "[unit][sys][application_commands][semantic-layer][paint]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture);
    require_membership(static_cast<bool>(begin_compose_layer_paint(fixture.history, fixture.state, false, layer_id_t{8}, object_id_t{1}, true)));
    require_membership(static_cast<bool>(finish_compose_layer_paint(fixture.history, fixture.state, object_id_t{2})));
    const auto& notes = fixture.history.document.charts.front().measures.front().notes;
    check_membership(static_cast<bool>(notes[0].semantic_layers == std::vector{layer_id_t{8}}));
    check_membership(static_cast<bool>(notes[1].semantic_layers.empty()));
    check_membership(static_cast<bool>(fixture.history.undo.size() == 1));
}

TEST_CASE("Compose No layer no-op still binds target and releases an unassigned paint stroke",
          "[unit][sys][application_commands][semantic-layer]") {
    using namespace wormedit;
    AreaFixture fixture;
    bool none = false;
    std::optional<layer_id_t> target = layer_id_t{7};
    const auto result = apply_compose_layer_assignment(fixture.history, fixture.state, 9, true, {}, none, target);
    check_membership(!result.applied && result.diagnostics.empty());
    check_membership(none && !target);
    require_membership(static_cast<bool>(begin_compose_layer_paint(fixture.history, fixture.state, true, {}, object_id_t{1}, true)));
    require_membership(static_cast<bool>(finish_compose_layer_paint(fixture.history, fixture.state, {})));
    check_membership(!fixture.state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>());
    check_membership(fixture.history.undo.empty());
}

TEST_CASE("Note context selects only an unselected hit before assigning one layer",
          "[unit][sys][application_commands][note-menu]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture);
    fixture.state.set_selected_notes({object_id_t{1}});
    require_membership(static_cast<bool>(select_compose_note_context(fixture.history, fixture.state, 9, object_id_t{2})));
    check_membership(fixture.state.selected_note_ids() == std::vector{object_id_t{2}});
    bool none = false;
    std::optional<layer_id_t> target;
    require_membership(static_cast<bool>(apply_compose_layer_assignment(fixture.history,
        fixture.state, 9, false, layer_id_t{7}, none, target)));
    const auto& notes = fixture.history.document.charts.front().measures.front().notes;
    check_membership(notes[0].semantic_layers == std::vector{layer_id_t{7}});
    check_membership(notes[1].semantic_layers == std::vector{layer_id_t{7}});
    check_membership(fixture.history.undo.size() == 1);
    require_membership(undo_document_command(fixture.history));
    check_membership(fixture.history.document.charts.front().measures.front().notes[1].semantic_layers ==
                     std::vector{layer_id_t{8}});
}

TEST_CASE("Note context preserves selected groups and clearing removes mixed layers once",
          "[unit][sys][application_commands][note-menu]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture);
    require_membership(static_cast<bool>(select_compose_note_context(fixture.history, fixture.state, 9, object_id_t{2})));
    check_membership(fixture.state.selected_note_ids() == std::vector{object_id_t{1}, object_id_t{2}});
    bool none = false;
    std::optional<layer_id_t> target{layer_id_t{8}};
    require_membership(static_cast<bool>(apply_compose_layer_assignment(fixture.history,
        fixture.state, 9, true, {}, none, target)));
    const auto& notes = fixture.history.document.charts.front().measures.front().notes;
    check_membership(notes[0].semantic_layers.empty());
    check_membership(notes[1].semantic_layers.empty());
    check_membership(fixture.history.undo.size() == 1);
}

TEST_CASE("Note context rejects stale and unknown hits without replacing selection",
          "[unit][sys][application_commands][note-menu]") {
    using namespace wormedit;
    AreaFixture fixture;
    seed_membership_fixture(fixture);
    const auto selection = fixture.state.selected_note_ids();
    const auto stale = select_compose_note_context(fixture.history, fixture.state, 8, object_id_t{3});
    check_membership(!stale);
    test::check_stale_action_message(stale.diagnostics, "Note context");
    check_membership(!select_compose_note_context(fixture.history, fixture.state, 9, object_id_t{999}));
    check_membership(fixture.state.selected_note_ids() == selection);
    check_membership(fixture.history.undo.empty());
}
