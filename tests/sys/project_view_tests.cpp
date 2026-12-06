#include "sys/project/project_view.h"
#include "ui/frontend/project.h"
#include "ui/frontend/file_jobs.h"
#include "ui/frontend/setup_view.h"
#include "sys/app/application_defaults.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <latch>
#include <semaphore>
#include <thread>
#include <wormedit/core/chart_editor.h>
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/lane_profiles.h>

using namespace wormedit;
using namespace wormedit::sys;
namespace {
void expect_project(bool value) { CHECK(value); }
void require_project(bool value) { REQUIRE(value); }
void refill_setup(project_chart_runtime_t& runtime, const song_document_t& document, ui::setup_view_t& view) {
    runtime.collect_output_preview(document);
    runtime.prepare_setup(document);
    view.refill(runtime, document);
}
auto project_song() -> song_document_t {
    song_document_t song{.id = song_id_t{1}, .revision = 4};
    auto history = document_history_t::from(std::move(song));
    const auto created = apply_new_chart_command(history);
    require_project(static_cast<bool>(created));
    history.document.charts[0].metadata = {.name = "Normal", .author = "Author", .rating = signed_rational_t{7, 2}};
    const auto& chart = history.document.charts[0];
    history.document.output_groups = {{.name = "SSC", .charts = {chart.id}}};
    return history.document;
}
}

TEST_CASE("Project chart table projects metadata layout groups notes and timing", "[unit][project-view]") {
    auto song = project_song();
    const auto table = project_chart_table_view_t::from(song);
    require_project(table.rows.size() == 1);
    const auto& row = table.rows[0];
    expect_project(row.chart == song.charts[0].id && row.name == "Normal" && row.author == "Author");
    expect_project(row.rating == "3.50" && row.key_count == 7);
    expect_project(row.output_groups == "SSC" && row.output_group_count == 1);
    expect_project(row.note_count == 0 && row.length == "2.00 s" && row.diagnostic.empty());
}

TEST_CASE("Project view projects family compatibility reasons and layout suggestions",
          "[unit][project-view][output-groups][output-compatibility]") {
    auto song = project_song();
    song.output_groups.clear();
    const auto profile = *make_osu_mania_profile(4);
    song.charts.push_back(song.charts.front());
    song.charts.back().id = chart_id_t{999};
    song.charts.back().lane_layouts.front().layout = profile.layout;
    song.charts.back().input_profile = profile.input;
    project_chart_runtime_t runtime;
    wormedit::ui::setup_view_t view{.visible = true, .selected_chart_id = song.charts.back().id};
    refill_setup(runtime, song, view);
    REQUIRE(view.charts.size() == 2);
    const auto& row = view.charts[1];
    CHECK(row.compatible_output_families &
          (std::uint32_t{1} << static_cast<std::uint8_t>(format_family_t::osu_mania)));
    CHECK_FALSE(row.compatible_output_families &
                (std::uint32_t{1} << static_cast<std::uint8_t>(format_family_t::bms)));
    CHECK(std::string_view{row.output_incompatibility_reasons[
              static_cast<std::uint8_t>(format_family_t::bms)]}
              .find("BMS channel profile") != std::string_view::npos);
    REQUIRE_FALSE(view.output_suggestions.empty());
    CHECK(view.output_suggestions.front().family ==
          format_family_t::osu_mania);
}

TEST_CASE("Project output action reports incompatible membership without changing the target",
          "[unit][project-view][output-groups][output-compatibility]") {
    auto history = document_history_t::from(project_song());
    project_chart_runtime_t runtime;
    task_scheduler_t scheduler{1, 1};
    const auto before_name = history.document.output_groups.front().name;
    const auto before_charts = history.document.output_groups.front().charts;
    wormedit::ui::project_output_group_action_t action{
        .kind = WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE,
        .project_id = history.document.id,
        .document_revision = history.document.revision,
        .session_generation = runtime.session_generation,
        .name = "osu", .path = "exports/osu",
        .family = format_family_t::osu_mania,
        .destination_kind = output_destination_kind_t::directory,
        .existing_files = existing_files_policy_t::ask};
    action.chart_ids = {history.document.charts.front().id};
    const auto result = apply_project_output_group_ui_action(runtime, history, action, scheduler);
    CHECK_FALSE(result.applied);
    CHECK(result.status.find("osu!mania requires") != std::string::npos);
    REQUIRE(history.document.output_groups.size() == 1);
    CHECK(history.document.output_groups.front().name == before_name);
    CHECK(history.document.output_groups.front().charts == before_charts);
    CHECK(history.undo.empty());
}

TEST_CASE("Setup projects invalid export choices on their own row", "[unit][project-view][output-groups]") {
    auto song = project_song();
    auto& group = song.output_groups.front();
    group.family = format_family_t::stepmania;
    group.stepmania = stepmania_export_policy_t{};
    project_chart_runtime_t runtime;
    wormedit::ui::setup_view_t view{.visible = true};
    refill_setup(runtime, song, view);
    REQUIRE(view.output_groups.size() == 1);
    CHECK(view.output_groups.front().policy_problem.empty());

    group.stepmania->file_profile = static_cast<stepmania_profile_t>(99);
    refill_setup(runtime, song, view);
    CHECK_FALSE(view.output_groups.front().policy_problem.empty());
    CHECK_FALSE(view.output_groups.front().stepmania);
    group.stepmania.reset();
    refill_setup(runtime, song, view);
    CHECK_FALSE(view.output_groups.front().policy_problem.empty());
    CHECK(view.charts.front().chart_id == song.charts.front().id);
}

TEST_CASE("Project chart projection retains every row without limiting the document", "[unit][project-view]") {
    auto song = project_song();
    song.charts.resize(257, song.charts[0]);
    const auto table = project_chart_table_view_t::from(song);
    expect_project(table.rows.size() == 257 && table.total_charts == 257);
    expect_project(song.charts.size() == 257);
    song.charts.back().id = {};
    CHECK(project_chart_table_view_t::from(song).rows.size() == 256);
    song.charts[0].metadata.name = std::string(5000, 'N');
    const auto bounded = project_chart_table_view_t::from(song);
    expect_project(bounded.rows[0].name.size() == 4096);
}

TEST_CASE("Project chart table cache refreshes revisions and reopened sessions", "[unit][project-view]") {
    auto song = project_song();
    project_chart_table_cache_t cache;
    expect_project(project_chart_table_view_t::from(cache, song, 1).rows[0].name == "Normal");
    song.charts[0].metadata.name = "Unpublished";
    expect_project(project_chart_table_view_t::from(cache, song, 1).rows[0].name == "Normal");
    ++song.revision;
    expect_project(project_chart_table_view_t::from(cache, song, 1).rows[0].name == "Unpublished");
    song.charts[0].metadata.name = "Reopened";
    expect_project(project_chart_table_view_t::from(cache, song, 2).rows[0].name == "Reopened");
}

TEST_CASE("Project chart commands preserve atomic rejection and open newly created charts", "[unit][project-view]") {
    auto history = document_history_t::from(project_song());
    auto created = apply_project_chart_command(history, {.kind = project_chart_command_kind_t::create,
        .expected_revision = history.document.revision, .chart = history.document.charts[0].id});
    require_project(static_cast<bool>(created.command));
    expect_project(created.open_chart == history.document.charts.back().id);
    const auto revision = history.document.revision;
    const auto count = history.document.charts.size();
    const auto stale =
        apply_project_chart_command(history, {.kind = project_chart_command_kind_t::erase,
                                              .expected_revision = revision - 1,
                                              .chart = history.document.charts[0].id});
    expect_project(!stale.command && !stale.command.diagnostics.empty());
    require_project(!stale.command.diagnostics.empty());
    expect_project(stale.command.diagnostics.front().message == stale_action_message("Project chart action"));
    expect_project(history.document.revision == revision && history.document.charts.size() == count);
    const auto opened =
        apply_project_chart_command(history, {.kind = project_chart_command_kind_t::open,
                                              .expected_revision = revision,
                                              .chart = *created.open_chart});
    expect_project(opened.open_chart == created.open_chart && !opened.command.applied);
    require_project(static_cast<bool>(
        apply_project_chart_command(history, {.kind = project_chart_command_kind_t::move_up,
                                              .expected_revision = revision,
                                              .chart = *created.open_chart})
            .command));
    expect_project(history.document.charts.front().id == *created.open_chart);
}

TEST_CASE("Project chart UI rejects closed sessions stale delete and malformed batch ratings", "[unit][project-view]") {
    auto history = document_history_t::from(project_song());
    project_chart_runtime_t runtime;
    wormedit::ui::project_chart_action_t action{.kind = WORM_UI_PROJECT_CHART_DELETE,
        .document_revision = history.document.revision, .session_generation = 0,
        .chart_id = history.document.charts[0].id};
    auto result = apply_project_chart_ui_action(runtime, history, action);
    expect_project(!result.applied && !result.status.empty());
    expect_project(result.severity == notification_severity_t::warning);
    expect_project(result.status == stale_action_message("Project chart action"));
    action.session_generation = runtime.session_generation;
    --action.document_revision;
    result = apply_project_chart_ui_action(runtime, history, action);
    expect_project(!result.applied && !result.status.empty());
    expect_project(result.severity == notification_severity_t::error);
    expect_project(runtime.row_errors.contains(action.chart_id.value));
    action = {.kind = WORM_UI_PROJECT_CHART_BATCH_METADATA, .document_revision = history.document.revision,
        .session_generation = runtime.session_generation, .edit_rating = true,
        .rating_numerator = "3", .rating_denominator = "0"};
    action.selected_chart_ids = {history.document.charts[0].id};
    result = apply_project_chart_ui_action(runtime, history, action);
    expect_project(!result.applied && !result.status.empty());
    expect_project(history.undo.empty() && history.document.charts.size() == 1);
    action.edit_rating = false;
    result = apply_project_chart_ui_action(runtime, history, action);
    expect_project(!result.applied && runtime.row_errors.empty());
    expect_project(result.severity == notification_severity_t::info);
}

TEST_CASE("Project chart scalar projection exposes row rejection and refreshes after mutations", "[unit][project-view]") {
    auto history = document_history_t::from(project_song());
    project_chart_runtime_t runtime;
    wormedit::ui::setup_view_t view{.visible = true};
    refill_setup(runtime, history.document, view);
    expect_project(view.charts.size() == 1 && view.document_revision == history.document.revision);
    expect_project(view.song_id == history.document.id && view.session_generation == 1);
    runtime.row_errors[history.document.charts[0].id.value] = "Cannot delete the last chart";
    refill_setup(runtime, history.document, view);
    expect_project(std::string_view{view.charts[0].diagnostic} == "Cannot delete the last chart");
    const auto result = apply_project_chart_ui_action(runtime, history,
        {.kind = WORM_UI_PROJECT_CHART_DUPLICATE, .document_revision = history.document.revision,
         .session_generation = 1, .chart_id = history.document.charts[0].id});
    require_project(result.applied);
    refill_setup(runtime, history.document, view);
    expect_project(view.charts.size() == 2 && std::string_view{view.charts[0].diagnostic}.empty());
}

TEST_CASE("Project New templates the selected four-key chart instead of the first chart or default profile", "[unit][project-view]") {
    auto history = document_history_t::from(project_song());
    lane_input_profile_t profile{.layout = {.profile_id = "stepmania:dance-single", .display_name = "4K",
        .lanes = {{.id = lane_id_t{1}, .name = "Left", .display_order = 0, .glyph = lane_glyph_t::arrow_left},
                  {.id = lane_id_t{2}, .name = "Down", .display_order = 1, .glyph = lane_glyph_t::arrow_down},
                  {.id = lane_id_t{3}, .name = "Up", .display_order = 2, .glyph = lane_glyph_t::arrow_up},
                  {.id = lane_id_t{4}, .name = "Right", .display_order = 3, .glyph = lane_glyph_t::arrow_right}}}};
    profile.input = *make_default_input_profile_for(profile.layout);
    const auto active = apply_new_chart_command(history, std::move(profile), format_family_t::stepmania);
    require_project(static_cast<bool>(active));
    auto& selected = history.document.charts.back();
    selected.divisions_per_standard_measure = 3840;
    selected.beat_zero_audio_offset_seconds = {-7, 20};
    project_chart_runtime_t runtime;
    const auto added = apply_project_chart_ui_action(runtime, history,
        {.kind = WORM_UI_PROJECT_CHART_NEW, .document_revision = history.document.revision,
         .session_generation = runtime.session_generation}, *active.payload.chart);
    require_project(added.applied && added.open_chart.has_value());
    const auto& chart = history.document.charts.back();
    expect_project(chart.id == *added.open_chart && chart.id != *active.payload.chart);
    expect_project(chart.source_family == format_family_t::stepmania && chart.divisions_per_standard_measure == 3840);
    expect_project(chart.beat_zero_audio_offset_seconds == signed_rational_t{-7, 20});
    expect_project(chart.lane_layouts[0].layout.lanes.size() == 4 && chart.measures[0].notes.empty());
    const auto table = project_chart_table_view_t::from(history.document);
    expect_project(table.rows[0].key_count == 7 && table.rows.back().key_count == 4);
    expect_project(table.rows.back().mode == "4K");
    expect_project(validate_document(history.document).empty());
}

TEST_CASE("Project New allows an empty document fallback and rejects a missing active template otherwise", "[unit][project-view]") {
    auto empty = document_history_t::from(song_document_t{.id = song_id_t{1}, .revision = 4});
    const auto fallback = apply_project_chart_command(empty, {.kind = project_chart_command_kind_t::create,
        .expected_revision = 4});
    require_project(static_cast<bool>(fallback.command));
    expect_project(empty.document.charts.back().lane_layouts[0].layout.profile_id == make_bms_7k_profile().layout.profile_id);
    const auto before = empty.document.revision;
    const auto rejected =
        apply_project_chart_command(empty, {.kind = project_chart_command_kind_t::create,
                                            .expected_revision = before,
                                            .chart = chart_id_t{9999}});
    expect_project(!rejected.command.applied && !rejected.command.diagnostics.empty());
    expect_project(empty.document.charts.size() == 1 && empty.document.revision == before);
}

TEST_CASE("Project New chart follows the new audio project's measure extent",
          "[unit][project-view][audio-extent]") {
    const auto layout = GENERATE("osu-mania-7k", "osu-mania-11k",
                                 "stepmania:pump-single", "bme-7k-outside-scratch");
    auto document = make_audio_project_document(song_id_t{123}, "/tmp/track.ogg", "Track", "Artist",
                                               layout, {48'000, 2, 48'000 * 13, true});
    require_project(document.has_value());
    const auto expected_measures = document->read_charts().front()->measures.size();
    expect_project(expected_measures == 7);
    const auto source_id = document->read_charts().front()->id;
    auto history = document_history_t::from(std::move(*document));
    require_project(apply_measure_edit(history, insert_measure_action_t{
        .chart = source_id, .before_index = expected_measures}).applied);
    project_chart_runtime_t runtime;
    const auto added = apply_project_chart_ui_action(runtime, history,
        {.kind = WORM_UI_PROJECT_CHART_NEW, .document_revision = history.document.revision,
         .session_generation = runtime.session_generation}, source_id);
    require_project(added.applied && added.open_chart.has_value());
    const auto& chart = *history.document.read_charts().back();
    expect_project(chart.id == *added.open_chart);
    expect_project(chart.measures.size() == expected_measures);
    expect_project(chart.measures.back().notes.empty() && chart.measures.back().bgm_events.empty());
    expect_project(history.document.read_charts().front()->measures.size() == expected_measures + 1);
    expect_project(validate_document(history.document).empty());
}

namespace {
auto reorder_history() -> document_history_t {
    auto history = document_history_t::from(project_song());
    const auto first = history.document.charts.front().id;
    require_project(static_cast<bool>(apply_duplicate_chart_command(history, first)));
    require_project(static_cast<bool>(apply_duplicate_chart_command(history, first)));
    history.undo.clear();
    return history;
}
auto chart_ids(const document_history_t& history) -> std::vector<chart_id_t> {
    std::vector<chart_id_t> ids;
    for (const auto& chart : history.document.charts) ids.push_back(chart.id);
    return ids;
}
}

TEST_CASE("Project grip reorder resolves stable destination and creates one atomic Undo", "[project-view][chart-reorder]") {
    auto history = reorder_history();
    const auto original = chart_ids(history);
    project_chart_runtime_t runtime;
    const auto result = apply_project_chart_ui_action(runtime, history,
        {.kind = WORM_UI_PROJECT_CHART_REORDER, .document_revision = history.document.revision,
         .session_generation = runtime.session_generation, .chart_id = original[0],
         .target_chart_id = original[2], .insert_after = true});
    require_project(result.applied);
    expect_project((chart_ids(history) == std::vector{original[1], original[2], original[0]}));
    expect_project(history.undo.size() == 1);
    require_project(static_cast<bool>(undo_document_command(history)));
    expect_project(chart_ids(history) == original);
    const auto moved_back = apply_project_chart_ui_action(runtime, history,
        {.kind = WORM_UI_PROJECT_CHART_REORDER, .document_revision = history.document.revision,
         .session_generation = runtime.session_generation, .chart_id = original[2],
         .target_chart_id = original[0], .insert_after = false});
    require_project(moved_back.applied);
    expect_project((chart_ids(history) == std::vector{original[2], original[0], original[1]}));
}

TEST_CASE("Project chart arrow actions move one row and undo in one step", "[project-view][chart-reorder]") {
    const bool up = GENERATE(false, true);
    auto history = reorder_history();
    const auto original = chart_ids(history);
    auto expected = original;
    std::swap(expected[1], expected[up ? 0 : 2]);
    project_chart_runtime_t runtime;
    const auto result = apply_project_chart_ui_action(runtime, history,
        {.kind = up ? WORM_UI_PROJECT_CHART_UP : WORM_UI_PROJECT_CHART_DOWN,
         .document_revision = history.document.revision, .session_generation = runtime.session_generation,
         .chart_id = original[1]});
    require_project(result.applied);
    expect_project(chart_ids(history) == expected);
    expect_project(history.undo.size() == 1);
    require_project(static_cast<bool>(undo_document_command(history)));
    expect_project(chart_ids(history) == original);
}

TEST_CASE("Project grip reorder rejects stale or missing targets and leaves adjacent drops unchanged", "[project-view][chart-reorder]") {
    auto history = reorder_history();
    const auto original = chart_ids(history);
    project_chart_runtime_t runtime;
    wormedit::ui::project_chart_action_t action{.kind = WORM_UI_PROJECT_CHART_REORDER,
        .document_revision = history.document.revision, .session_generation = runtime.session_generation,
        .chart_id = original[0], .target_chart_id = original[1]};
    expect_project(!apply_project_chart_ui_action(runtime, history, action).applied);
    expect_project(history.undo.empty());
    action.insert_after = true;
    --action.document_revision;
    const auto stale_reorder = apply_project_chart_ui_action(runtime, history, action);
    expect_project(!stale_reorder.applied);
    expect_project(stale_reorder.status == stale_action_message("Chart reorder"));
    action.document_revision = history.document.revision;
    ++action.session_generation;
    expect_project(!apply_project_chart_ui_action(runtime, history, action).applied);
    action.session_generation = runtime.session_generation;
    action.target_chart_id = chart_id_t{99999};
    expect_project(!apply_project_chart_ui_action(runtime, history, action).applied);
    expect_project(chart_ids(history) == original && history.undo.empty());
}

TEST_CASE("Project output group actions project complete editable membership and reject foreign sessions", "[unit][project-view][output-groups]") {
    auto history = document_history_t::from(project_song());
    project_chart_runtime_t runtime;
    task_scheduler_t scheduler{1, 1};
    wormedit::ui::setup_view_t view{.visible = true};
    refill_setup(runtime, history.document, view);
    require_project(view.output_groups.size() == 1);
    expect_project(view.output_groups[0].chart_ids[0] == history.document.charts[0].id);
    expect_project(view.output_groups[0].existing_files == existing_files_policy_t::ask);
    wormedit::ui::project_output_group_action_t action{.kind = WORM_UI_PROJECT_OUTPUT_GROUP_CREATE,
                                          .project_id = history.document.id,
                                          .document_revision = history.document.revision,
                                          .session_generation = runtime.session_generation,
                                          .name = "BMSON",
                                          .path = "exports/chart.bmson",
                                          .family = format_family_t::bmson,
                                          .existing_files = existing_files_policy_t::replace,
};
    action.chart_ids = {history.document.charts[0].id};
    action.audio = {.codec = export_audio_codec_t::ogg, .ogg_quality = 0.7F};
    ++action.session_generation;
    const auto wrong_session = apply_project_output_group_ui_action(runtime, history, action, scheduler);
    expect_project(!wrong_session.applied);
    expect_project(wrong_session.status == stale_action_message("Output group action"));
    --action.session_generation;
    require_project(apply_project_output_group_ui_action(runtime, history, action, scheduler).applied);
    refill_setup(runtime, history.document, view);
    require_project(view.output_groups.size() == 2);
    expect_project(std::string_view{view.output_groups[1].path} == "exports/chart.bmson");
    expect_project(view.output_groups[1].family == format_family_t::bmson);
    CHECK(view.output_groups[1].audio == action.audio);
    CHECK(history.document.output_groups[1].audio == action.audio);
    expect_project(history.document.output_groups[1].existing_files ==
                   existing_files_policy_t::replace);
    expect_project(!apply_project_output_group_ui_action(runtime, history, action, scheduler).applied);
    action.document_revision = history.document.revision;
    ++action.project_id.value;
    expect_project(!apply_project_output_group_ui_action(runtime, history, action, scheduler).applied);
}

namespace {
void check_independent_stepmania_views(const wormedit::ui::setup_view_t& view) {
    REQUIRE(view.output_groups.size() == 2);
    CHECK(view.output_groups[0].stepmania->file_profile == stepmania_profile_t::sm);
    CHECK(view.output_groups[0].stepmania->timing_syntax ==
          stepmania_timing_syntax_t::legacy_negative_stop);
    CHECK(view.output_groups[1].stepmania->file_profile == stepmania_profile_t::ssc);
    CHECK(view.output_groups[1].stepmania->implementation_profile ==
          stepmania_implementation_profile_t::etterna_0_75_1);
}

void check_undone_stepmania_policy(const document_history_t& history) {
    REQUIRE(history.document.output_groups[0].stepmania);
    CHECK(history.document.output_groups[0].stepmania->file_profile == stepmania_profile_t::sm);
    CHECK(history.document.output_groups[1].stepmania->implementation_profile ==
          stepmania_implementation_profile_t::etterna_0_75_1);
}
} // namespace

TEST_CASE("Project StepMania targets keep independent policies and undo policy edits",
          "[unit][project-view][output-groups][stepmania]") {
    auto history = document_history_t::from(project_song());
    project_chart_runtime_t runtime;
    task_scheduler_t scheduler{1, 1};
    const auto chart = history.document.charts.front().id;
    wormedit::ui::project_output_group_action_t action{
        .kind = WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE,
        .project_id = history.document.id,
        .document_revision = history.document.revision,
        .session_generation = runtime.session_generation,
        .name = "Legacy SM",
        .path = "sm",
        .family = format_family_t::stepmania,
        .destination_kind = output_destination_kind_t::file,
        .existing_files = existing_files_policy_t::ask,
        .stepmania = stepmania_export_policy_t{stepmania_profile_t::sm,
            stepmania_timing_syntax_t::legacy_negative_stop, stepmania_implementation_profile_t::unspecified}};
    action.chart_ids = {chart};
    REQUIRE(apply_project_output_group_ui_action(runtime, history, action, scheduler).applied);

    action.kind = WORM_UI_PROJECT_OUTPUT_GROUP_CREATE;
    action.document_revision = history.document.revision;
    action.name = "Etterna SSC";
    action.path = "ssc";
    action.stepmania->file_profile = stepmania_profile_t::ssc;
    action.stepmania->timing_syntax = stepmania_timing_syntax_t::native_warps;
    action.stepmania->implementation_profile = stepmania_implementation_profile_t::etterna_0_75_1;
    REQUIRE(apply_project_output_group_ui_action(runtime, history, action, scheduler).applied);

    wormedit::ui::setup_view_t view{.visible = true};
    refill_setup(runtime, history.document, view);
    check_independent_stepmania_views(view);

    action.kind = WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE;
    action.group_index = 0;
    action.document_revision = history.document.revision;
    action.name = "Updated SSC";
    action.stepmania->implementation_profile = stepmania_implementation_profile_t::unspecified;
    REQUIRE(apply_project_output_group_ui_action(runtime, history, action, scheduler).applied);
    REQUIRE(undo_document_command(history));
    check_undone_stepmania_policy(history);
}

TEST_CASE("Project conversion preview runs through the worker service and retires on document changes", "[unit][project-view][output-groups]") {
    auto history = document_history_t::from(project_song());
    history.document.output_groups[0].family = format_family_t::native_project;
    history.document.output_groups[0].destination_kind = output_destination_kind_t::file;
    history.document.output_groups[0].relative_output_path = "exports/song.wormedit";
    project_chart_runtime_t runtime;
    task_scheduler_t scheduler{1, 1};
    wormedit::ui::setup_view_t view{.visible = true};
    refill_setup(runtime, history.document, view);
    wormedit::ui::project_output_group_action_t action{.kind = WORM_UI_PROJECT_OUTPUT_GROUP_PREVIEW,
        .project_id = history.document.id, .document_revision = history.document.revision,
        .session_generation = runtime.session_generation};
    const auto before = history.document.revision;
    (void)apply_project_output_group_ui_action(runtime, history, action, scheduler, std::filesystem::temp_directory_path());
    require_project(runtime.preview_view().active);
    view.visible = false;
    for (int attempt = 0; attempt < 1000 && runtime.preview_view().active; ++attempt) {
        runtime.collect_output_preview(history.document);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    CHECK_FALSE(runtime.preview_view().active);
    view.visible = true;
    runtime.prepare_setup(history.document);
    view.refill(runtime, history.document);
    expect_project(std::string_view{view.output_groups[0].preview_status}.starts_with("Preview: 1 file"));
    require_project(view.output_groups[0].plan_rows.size() == 1);
    expect_project(view.output_groups[0].plan_rows[0].action == WORM_UI_OUTPUT_PLAN_NEW);
    expect_project(view.output_groups[0].plan_rows[0].bytes > 0);
    expect_project(std::string_view{view.output_groups[0].plan_rows[0].path} ==
                   "exports/song.wormedit");
    expect_project(history.document.revision == before);
    expect_project(history.undo.empty());
    (void)apply_project_output_group_ui_action(runtime, history, action, scheduler, std::filesystem::temp_directory_path());
    ++history.document.revision;
    runtime.collect_output_preview(history.document);
    runtime.prepare_setup(history.document);
    view.refill(runtime, history.document);
    expect_project(!runtime.preview_view().active);
    expect_project(std::string_view{view.output_groups[0].preview_status} == "Preview not run");
}

TEST_CASE("Project preview session reset releases queued work without cancellation or waiting",
          "[unit][project-view][output-groups]") {
    auto history = document_history_t::from(project_song());
    history.document.output_groups[0].family = format_family_t::native_project;
    history.document.output_groups[0].destination_kind = output_destination_kind_t::file;
    history.document.output_groups[0].relative_output_path = "exports/song.wormedit";
    project_chart_runtime_t runtime;
    std::latch started{1}, release{1};
    task_scheduler_t scheduler{1, 2};
    task_graph_t blocker{1};
    const auto task = blocker.create_task(
        {}, [&started, &release](std::span<const task_outcome_t>, std::stop_token) {
            started.count_down();
            release.wait();
            return task_outcome_t{};
        });
    require_project(static_cast<bool>(task));
    auto submitted = scheduler.begin(std::move(blocker));
    require_project(static_cast<bool>(submitted));
    started.wait();
    const wormedit::ui::project_output_group_action_t action{.kind = WORM_UI_PROJECT_OUTPUT_GROUP_PREVIEW,
                                                .project_id = history.document.id,
                                                .document_revision = history.document.revision,
                                                .session_generation = runtime.session_generation};
    const auto result = apply_project_output_group_ui_action(
        runtime, history, action, scheduler, std::filesystem::temp_directory_path());
    const auto before_reset = scheduler.outstanding_tasks();
    std::binary_semaphore reset_done{0};
    std::jthread resetter([&runtime, &reset_done] {
        runtime = {};
        reset_done.release();
    });
    const auto reset_without_waiting = reset_done.try_acquire_for(std::chrono::seconds{1});
    const auto after_reset = scheduler.outstanding_tasks();
    release.count_down();
    resetter.join();
    scheduler.shutdown();
    expect_project(result.status == "Conversion preview started.");
    expect_project(before_reset == 2);
    expect_project(reset_without_waiting);
    expect_project(after_reset == 2);
}

TEST_CASE("Conversion preview Cancel retains busy state and discards its result", "[unit][project-view][output-groups]") {
    auto history = document_history_t::from(project_song());
    history.document.output_groups[0].family = format_family_t::native_project;
    history.document.output_groups[0].destination_kind = output_destination_kind_t::file;
    project_chart_runtime_t runtime;
    task_scheduler_t scheduler{1, 1};
    wormedit::ui::setup_view_t view{.visible = true};
    refill_setup(runtime, history.document, view);
    const wormedit::ui::project_output_group_action_t action{.kind = WORM_UI_PROJECT_OUTPUT_GROUP_PREVIEW,
        .project_id = history.document.id, .document_revision = history.document.revision,
        .session_generation = runtime.session_generation};
    require_project(apply_project_output_group_ui_action(runtime, history, action, scheduler, std::filesystem::temp_directory_path()).status ==
            "Conversion preview started.");
    runtime.request_cancel_preview();
    require_project(runtime.preview_view().active);
    require_project(runtime.preview_view().cancelling);
    scheduler.shutdown();
    view.refill(runtime, history.document);
    expect_project(runtime.preview_view().active);
    expect_project(std::string_view(view.output_groups[0].preview_status) == "Preview running…");
    runtime.collect_output_preview(history.document);
    runtime.prepare_setup(history.document);
    view.refill(runtime, history.document);
    require_project(!runtime.preview_view().active);
    expect_project(!runtime.preview_view().cancelling);
    require_project(std::string_view(view.output_groups[0].preview_status) == "Conversion preview cancelled.");
    require_project(history.undo.empty());
}

TEST_CASE("Selection-bar chart actions route the complete selected IDs atomically", "[project-view][project-selection]") {
    const auto erase = GENERATE(false, true);
    auto history = document_history_t::from(project_song());
    const auto original = history.document.charts.front().id;
    require_project(static_cast<bool>(apply_duplicate_chart_command(history, original)));
    require_project(static_cast<bool>(apply_duplicate_chart_command(history, original)));
    history = document_history_t::from(history.document);
    project_chart_runtime_t runtime;
    ui::project_chart_action_t action{.kind = erase ? WORM_UI_PROJECT_CHART_DELETE : WORM_UI_PROJECT_CHART_DUPLICATE,
        .document_revision = history.document.revision, .session_generation = runtime.session_generation,
        .selected_chart_ids = {original, history.document.charts[1].id}};
    const auto result = apply_project_chart_ui_action(runtime, history, action);
    expect_project(result.applied);
    expect_project(history.document.charts.size() == (erase ? 1 : 5));
    expect_project(history.undo.size() == 1);
}
TEST_CASE("Project chart creation carries stable timing sources and the selected template", "[unit][project-view][timing-links]") {
    auto song = project_song();
    const auto source = song.charts.front().id;
    ui::project_chart_action_t action{.kind = WORM_UI_PROJECT_CHART_NEW, .document_revision = song.revision,
        .chart_id = source};
    action.timing_sources.sources[static_cast<std::size_t>(timing_category_t::bpm)] = source;
    const auto command = project_chart_command_t::from(action, chart_id_t{999});
    require_project(command.has_value());
    expect_project(command->chart == source);
    expect_project(command->timing_sources == action.timing_sources);
    auto history = document_history_t::from(std::move(song));
    const auto result = apply_project_chart_command(history, *command);
    require_project(result.command.applied);
    expect_project(history.document.charts.back().timing_links.value(timing_category_t::bpm)->source == source);
}
TEST_CASE("Project chart creation projects the exhaustive timing category choices", "[unit][project-view][timing-links]") {
    auto song = project_song();
    project_chart_runtime_t runtime{17};
    ui::setup_view_t view{.visible = true};
    refill_setup(runtime, song, view);
    require_project(view.timing_categories.size() == timing_category_count);
    expect_project(view.timing_categories.front().category == timing_category_t::bpm);
    expect_project(view.timing_categories.back().category == timing_category_t::measures);
    expect_project(view.session_generation == 17);
}
