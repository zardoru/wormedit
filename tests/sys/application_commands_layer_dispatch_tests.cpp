// Semantic layer commands through the application dispatcher.

#include "application_commands_timing_fixture.h"
#include "application_dispatch_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/commands/application_commands.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>
#include <vector>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

namespace {
void seed_layer_commands(TimingInsertFixture& fixture, bool locked = false) {
    using namespace wormedit;
    auto& chart = fixture.fixture.history.document.charts.front();
    chart.semantic_layers = {
        {.id = layer_id_t{7}, .name = "First", .color = {32, 64, 128, 255}, .locked = locked},
        {.id = layer_id_t{8}, .name = "Second", .color = {64, 128, 32, 255}}};
    chart.measures.front().notes.front().semantic_layers = {layer_id_t{7}};
    fixture.compose_state->set_selected_notes({object_id_t{1}, object_id_t{2}});
}

} // namespace

TEST_CASE("Application semantic feedback follows successful binding and accepts unchanged membership",
          "[sys][application_commands][route-parity][notifications]") {
    using namespace wormedit;
    const auto mode = GENERATE(0, 1, 2); // applied, failed bind, semantic no-op
    TimingInsertFixture fixture;
    seed_layer_commands(fixture);
    fixture.compose_state->set_selected_notes({object_id_t{1}});
    fixture.application_state.project.semantic_layer->semantic_layer_target = layer_id_t{7};
    if (mode != 2)
        fixture.application_state.project.semantic_layer->semantic_layer_target = layer_id_t{8};
    if (mode != 0) fixture.workspace.song = song_id_t{99};
    const auto revision = fixture.fixture.history.document.revision;
    const auto result = fixture.invoke(application_command_kind_t::semantic_layer_apply);
    check_command(result.value == (mode != 1));
    check_command(fixture.fixture.history.undo.size() == (mode == 2 ? 0 : 1));
    check_command((fixture.fixture.history.document.revision == revision) == (mode == 2));
    if (mode == 0) {
        check_command(fixture.workspace.document_revision == fixture.fixture.history.document.revision);
        check_command(fixture.workspace.history.undo_depth == 1);
    }
    fixture.center.drain_inbox(notification_time_t{});
    const auto entries = fixture.center.snapshot(4);
    require_command(entries.size() == 1);
    check_command(entries.front().count == 1);
    check_command(entries.front().message == (mode == 0 ? "Semantic-layer membership updated."
        : mode == 1 ? "workspace cannot be rebound to a different song identity"
                    : "Semantic-layer membership was unchanged."));
    check_command(entries.front().source == (mode == 1 ? notification_source_t::document
                                              : notification_source_t::edit));
    check_command(entries.front().severity == (mode == 0 ? notification_severity_t::success
        : mode == 1 ? notification_severity_t::error : notification_severity_t::info));
}

TEST_CASE("Application No layer command clears selection and disables other membership operations",
          "[unit][sys][application_commands][semantic-layer]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    seed_layer_commands(fixture);
    fixture.application_state.project.semantic_layer->semantic_layer_target_none = true;
    require_command(fixture.invoke(application_command_kind_t::semantic_layer_apply).value);
    check_command(fixture.fixture.history.undo.size() == 1);
    check_command(fixture.fixture.history.document.charts.front().measures.front().notes.front().semantic_layers.empty());
    check_command(!fixture.invoke(application_command_kind_t::semantic_layer_remove).value);
    check_command(fixture.latest_message() == "No layer only assigns");
    check_command(!fixture.invoke(application_command_kind_t::semantic_layer_toggle).value);
    check_command(fixture.fixture.history.undo.size() == 1);
    require_command(fixture.invoke(application_command_kind_t::semantic_layer_clear_target).value);
    check_command(!fixture.application_state.project.semantic_layer->semantic_layer_target_none);
}

TEST_CASE("Application layer commands replace membership and reject locked sources without edits",
          "[unit][sys][application_commands][semantic-layer]") {
    using namespace wormedit;
    for (const auto locked : {false, true}) {
        TimingInsertFixture fixture;
        seed_layer_commands(fixture, locked);
        fixture.application_state.project.semantic_layer->semantic_layer_target = layer_id_t{8};
        const auto original = write_native_project(fixture.fixture.history.document).value;
        const auto result = fixture.invoke(application_command_kind_t::semantic_layer_apply);
        check_command(result.value == !locked);
        if (locked) {
            check_command(fixture.latest_message().find("locked") != std::string::npos);
            check_command(write_native_project(fixture.fixture.history.document).value == original);
        } else {
            const auto& notes = fixture.fixture.history.document.charts.front().measures.front().notes;
            check_command(notes[0].semantic_layers == std::vector{layer_id_t{8}});
            check_command(notes[1].semantic_layers == std::vector{layer_id_t{8}});
        }
        check_command(fixture.application_state.project.semantic_layer->semantic_layer_target == layer_id_t{8});
    }
}

TEST_CASE("Application numbered layer selection resets No layer target",
          "[unit][sys][application_commands][semantic-layer]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    seed_layer_commands(fixture);
    fixture.application_state.project.semantic_layer->semantic_layer_target_none = true;
    const auto result = invoke_application_command(
        {.kind = application_command_kind_t::semantic_layer_select_slot, .semantic_layer_slot = 1},
        fixture.fixture.history, fixture.workspace, fixture.compose_state, fixture.preview,
        fixture.application_state, fixture.sink);
    require_command(result.value);
    check_command(!fixture.application_state.project.semantic_layer->semantic_layer_target_none);
    check_command(fixture.application_state.project.semantic_layer->semantic_layer_target == layer_id_t{7});
}
