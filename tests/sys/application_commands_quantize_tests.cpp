// Registered Quantize commands: preview, settings and refusals.

#include "application_commands_timing_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/commands/application_commands.h"

#include <wormedit/core/interaction_dispatch.h>

#include <catch2/catch_test_macros.hpp>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

TEST_CASE("Quantize registry commands toggle session preview and preserve Apply Undo", "[sys][application_commands][quantize-intent]") {
    TimingInsertFixture fixture;
    auto& history = fixture.fixture.history;
    auto& note = history.document.charts.front().measures.front().notes.front();
    note.position.row = 130;
    const auto before = note.position;
    const auto note_id = note.id;
    fixture.compose_state->set_selected_notes({note.id});
    const auto revision = history.document.revision;
    require_command(fixture.invoke(application_command_kind_t::edit_toggle_quantize_preview).value);
    check_command(fixture.application_state.project.quantize.quantize_editor->preview_enabled);
    check_command(history.document.revision == revision && history.undo.empty());
    require_command(fixture.invoke(application_command_kind_t::edit_toggle_quantize_preview).value);
    check_command(!fixture.application_state.project.quantize.quantize_editor->preview_enabled);
    fixture.application_state.project.quantize.quantize_editor->request.divisions = 4;
    require_command(fixture.invoke(application_command_kind_t::edit_apply_quantize).value);
    check_command(history.undo.size() == 1);
    const auto& report = fixture.application_state.project.quantize.quantize_applied_report;
    require_command(report.has_value());
    check_command(report->total_rows == 1);
    check_command(report->rows.size() == 1);
    check_command(report->rows.front().object == note_id);
    check_command(report->rows.front().start_before == before);
    check_command(
        report->rows.front().start_after ==
        history.document.charts.front().measures.front().notes.front().position);
    require_command(fixture.invoke(application_command_kind_t::history_undo).value);
    check_command(history.document.charts.front().measures.front().notes.front().position == before);
    fixture.workspace.active_tab = wormedit::workspace_tab_t::metadata;
    check_command(!fixture.invoke(application_command_kind_t::edit_toggle_quantize_preview).value);
    check_command(!fixture.invoke(application_command_kind_t::edit_apply_quantize).value);
}

TEST_CASE("Registered Quantize rejects invalid stored panel settings atomically",
          "[sys][application_commands][quantize-intent]") {
    TimingInsertFixture fixture;
    auto& history = fixture.fixture.history;
    const auto revision = history.document.revision;
    fixture.application_state.project.quantize.quantize_editor =
        application_command_state_t::quantize_editor_t{
            .stamp = wormedit::chart_stamp_t::from(history.document,
                                                   fixture.compose_state->chart),
            .request = {.divisions = 0}};
    check_command(
        !fixture.invoke(application_command_kind_t::edit_apply_quantize).value);
    check_command(history.document.revision == revision);
    check_command(history.undo.empty());
    check_command(
        !fixture.application_state.project.quantize.quantize_applied_report.has_value());
    check_command(fixture.latest_message() ==
                            "Selection quantization has invalid settings.");
}

TEST_CASE("Registered Quantize does not apply preview-only resolution promotion",
          "[sys][application_commands][quantize-intent]") {
    TimingInsertFixture fixture;
    auto& history = fixture.fixture.history;
    const auto revision = history.document.revision;
    const auto resolution =
        history.document.charts.front().divisions_per_standard_measure;
    fixture.application_state.project.quantize.quantize_editor =
        application_command_state_t::quantize_editor_t{
            .stamp = wormedit::chart_stamp_t::from(history.document,
                                                   fixture.compose_state->chart),
            .request = {.divisions = 7, .allow_resolution_promotion = true}};
    check_command(
        !fixture.invoke(application_command_kind_t::edit_apply_quantize).value);
    check_command(history.document.revision == revision);
    check_command(history.undo.empty());
    check_command(
        history.document.charts.front().divisions_per_standard_measure == resolution);
}

TEST_CASE("Quantize command rejects collisions with preview off and rejects timing focus", "[sys][application_commands][quantize-intent]") {
    TimingInsertFixture fixture;
    auto& history = fixture.fixture.history;
    auto& notes = history.document.charts.front().measures.front().notes;
    notes[0].position.row = 130;
    notes[1].position.row = 240;
    const auto revision = history.document.revision;
    fixture.compose_state->set_selected_notes({notes[0].id});
    fixture.compose_state->set_selected_objects({{wormedit::editor_selection_object_kind_t::note, notes[0].id}});
    fixture.application_state.project.quantize.quantize_editor =
        application_command_state_t::quantize_editor_t{
            .stamp = wormedit::chart_stamp_t::from(history.document,
                                                   fixture.compose_state->chart),
            .request = {.divisions = 4,
                        .collisions = wormedit::quantization_collision_t::allow}};
    check_command(!fixture.invoke(application_command_kind_t::edit_apply_quantize).value);
    check_command(history.document.revision == revision && history.undo.empty());
    check_command(!fixture.application_state.project.quantize.quantize_editor->preview_enabled);
    fixture.application_state.project.compose_view.compose_timing_focus = true;
    check_command(!fixture.invoke(application_command_kind_t::edit_toggle_quantize_preview).value);
    check_command(!fixture.invoke(application_command_kind_t::edit_apply_quantize).value);
}

TEST_CASE("Registered Quantize uses panel settings rather than the active snap fallback", "[sys][gesture-verbs]") {
    TimingInsertFixture f;
    auto& history = f.fixture.history;
    f.compose_state->active_snap_denominator = 4;
    f.application_state.project.quantize.quantize_editor = application_command_state_t::quantize_editor_t{
        .stamp = wormedit::chart_stamp_t::from(history.document, f.compose_state->chart), .request = {.divisions = 8}};
    require_command(invoke_selection_command(f, "edit.apply_quantize").value.is_invoked());
    check_command(history.document.charts.front().measures.front().notes.front().position.row == 120);
    check_command(history.undo.size() == 1);
    require_command(undo_document_command(history));
    check_command(history.document.charts.front().measures.front().notes.front().position.row == 121);
}
