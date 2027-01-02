// Timing insertion, Timing Settings and measure line commands.

#include "application_commands_timing_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/commands/application_commands.h"
#include "sys/compose/input/compose_input.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/timing_lane_controller.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <variant>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

TEST_CASE("Timing Settings command toggles without changing chart cursor selection or tool", "[sys][timing-settings]") {
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;
    const auto cursor = fixture.compose_state->cursor;
    const auto tool = fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note);
    const auto selection = fixture.compose_state->selected_object_ids();
    CHECK(fixture.invoke(application_command_kind_t::timing_open_settings).value);
    CHECK(fixture.application_state.preferences.timing_settings_visible);
    CHECK(fixture.invoke(application_command_kind_t::timing_open_settings).value);
    CHECK_FALSE(fixture.application_state.preferences.timing_settings_visible);
    CHECK(fixture.fixture.history.document.revision == revision);
    CHECK(fixture.fixture.history.undo.empty());
    CHECK(fixture.compose_state->cursor == cursor);
    CHECK(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note) == tool);
    CHECK(fixture.compose_state->selected_object_ids() == selection);
}

namespace {
auto bpm_preview_matches(const wormedit::timing_lane_pseudonote_outcome_t& preview,
                         wormedit::local_position_t cursor) -> bool {
    using namespace wormedit;
    return preview.report()->kind == timing_lane_kind_t::bpm && preview.report()->position == cursor &&
           preview.report()->initial_value_source == timing_lane_initial_value_source_t::effective_at_position &&
           std::get<timing_bpm_value_t>(preview.report()->value).beats_per_minute == signed_rational_t{150, 1};
}

auto sv_preview_matches(const wormedit::timing_lane_pseudonote_outcome_t& preview,
                        wormedit::local_position_t cursor) -> bool {
    using namespace wormedit;
    return preview.report()->kind == timing_lane_kind_t::scroll && preview.report()->position == cursor &&
           preview.report()->initial_value_source == timing_lane_initial_value_source_t::effective_at_position &&
           std::get<timing_scroll_value_t>(preview.report()->value).multiplier == signed_rational_t{3, 2};
}

auto history_unchanged(const wormedit::document_history_t& history, std::uint64_t revision) -> bool {
    return history.document.revision == revision && history.undo.empty();
}

auto bpm_stage_ready(const TimingInsertFixture& fixture,
                     const wormedit::dispatch_outcome_t& result,
                     std::uint64_t revision) -> bool {
    return result.value && fixture.preview && bpm_preview_matches(*fixture.preview, fixture.cursor) &&
           history_unchanged(fixture.fixture.history, revision);
}

auto confirm_bpm_once(TimingInsertFixture& fixture, std::uint64_t revision) -> bool {
    if (!fixture.preview) return false;
    const auto committed = wormedit::apply_proposal(
        fixture.fixture.history, *fixture.preview, false);
    return committed.applied && fixture.fixture.history.document.revision == revision + 1 &&
           fixture.fixture.history.undo.size() == 1;
}

auto sv_stage_ready(const TimingInsertFixture& fixture,
                    const wormedit::dispatch_outcome_t& result,
                    std::uint64_t revision) -> bool {
    return result.value && fixture.preview && sv_preview_matches(*fixture.preview, fixture.cursor) &&
           history_unchanged(fixture.fixture.history, revision);
}

} // namespace

TEST_CASE("BPM insertion stages effective cursor BPM and commits only on confirmation",
          "[unit][sys][commands][timing]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;

    const auto result = fixture.invoke(application_command_kind_t::timing_insert_bpm);
    CHECK(bpm_stage_ready(fixture, result, revision));
    CHECK(confirm_bpm_once(fixture, revision));
}

TEST_CASE("SV insertion stages the effective cursor scroll multiplier",
          "[unit][sys][commands][timing]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;

    const auto result = fixture.invoke(application_command_kind_t::timing_insert_sv);
    CHECK(sv_stage_ready(fixture, result, revision));
}

TEST_CASE("timing insertion rejects locked edits and missing charts",
          "[unit][sys][commands][timing]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;
    fixture.application_state.project.timing_recipe.timing_locked = true;
    CHECK_FALSE(fixture.invoke(application_command_kind_t::timing_insert_bpm).value);
    CHECK(fixture.latest_message() == "Timing edits are locked.");
    CHECK_FALSE(fixture.preview);
    fixture.application_state.project.timing_recipe.timing_locked = false;
    fixture.workspace.selected_chart.reset();
    CHECK_FALSE(fixture.invoke(application_command_kind_t::timing_insert_sv).value);
    CHECK_FALSE(fixture.preview);
    CHECK(fixture.fixture.history.document.revision == revision);
}

TEST_CASE("Measure line command toggles the bar line at the cursor", "[sys][application_commands][measure-split]") {
    TimingInsertFixture fixture;
    const auto result = fixture.invoke(application_command_kind_t::measures_split_at_cursor);
    require_command(result.value);
    const auto& document = fixture.fixture.history.document;
    check_command(document.charts.front().measures.size() == 3);
    check_command(document.charts.front().measures.back().id == wormedit::measure_id_t{2});
    check_command(fixture.compose_state->cursor.row == 0);
    check_command(fixture.compose_state->cursor.measure == document.charts.front().measures[1].id);
    check_command(fixture.fixture.history.undo.size() == 1);
    // Pressing again on the new bar line removes it, and the cursor keeps its row.
    require_command(fixture.invoke(application_command_kind_t::measures_split_at_cursor).value);
    check_command(document.charts.front().measures.size() == 2);
    check_command(fixture.compose_state->cursor.row != 0);
    check_command(fixture.fixture.history.undo.size() == 2);
    // The chart's first bar line cannot be removed.
    fixture.compose_state->cursor = {document.charts.front().measures.front().id, 0};
    static_cast<void>(fixture.invoke(application_command_kind_t::measures_split_at_cursor));
    check_command(document.charts.front().measures.size() == 2);
    check_command(fixture.fixture.history.undo.size() == 2);
}

TEST_CASE("Registered measure insert shares Split guards and retains one Undo", "[sys][gesture-verbs]") {
    TimingInsertFixture f;
    const auto before = wormedit::write_native_project(f.fixture.history.document).value;
    require_command(invoke_selection_command(f, "measures.insert_before").value.is_invoked());
    check_command(f.fixture.history.document.charts.front().measures.size() == 3);
    check_command(f.fixture.history.undo.size() == 1);
    require_command(wormedit::undo_document_command(f.fixture.history));
    check_command(wormedit::write_native_project(f.fixture.history.document).value == before);
}
