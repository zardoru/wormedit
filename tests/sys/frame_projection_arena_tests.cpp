#include "frame_projection_arena_fixture.h"
#include "sys/app/frame_timing.h"
#include "sys/commands/shortcut_rows.h"
#include "sys/notifications/notification_history_runtime.h"
#include "sys/preferences/options_runtime.h"
#include "sys/project/project_view.h"
#include "sys/project/workspace_view.h"
#include "sys/timing/timing_view.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/options_view.h"
#include "ui/frontend/setup_view.h"
#include <wormedit/persistence/recovery_controller.h>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <utility>

using namespace wormedit::sys;
using namespace wormedit::test::frame_arena;

TEST_CASE("Production debug heap hook counts scalar array aligned and nothrow new",
          "[sys][frame-arena][allocation]") {
#if defined(WORMEDIT_FRAME_ALLOCATION_HOOK) && !defined(NDEBUG)
    const auto before = frame_heap_allocation_snapshot();
    auto* scalar = ::operator new(17);
    auto* array = ::operator new[](31);
    auto* aligned = ::operator new(128, std::align_val_t{64});
    auto* optional = ::operator new(13, std::nothrow);
    auto* aligned_optional = ::operator new[](64, std::align_val_t{64}, std::nothrow);
    const auto after = frame_heap_allocation_snapshot();
    const auto address = reinterpret_cast<std::uintptr_t>(aligned);
    const auto optional_address = reinterpret_cast<std::uintptr_t>(aligned_optional);
    ::operator delete(scalar);
    ::operator delete[](array);
    ::operator delete(aligned, std::align_val_t{64});
    ::operator delete(optional, std::nothrow);
    ::operator delete[](aligned_optional, std::align_val_t{64}, std::nothrow);
    CHECK(after.count - before.count == 5);
    CHECK(after.bytes - before.bytes == 253);
    CHECK(address % 64 == 0);
    CHECK(optional_address % 64 == 0);
#else
    CHECK(frame_heap_allocation_snapshot().count == 0);
#endif
}

namespace {
auto frame_summary_model() -> wormedit::workspace_view_t {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::compose;
    model.tab_view = wormedit::workspace_compose_view_t{
        .chart = wormedit::chart_id_t{1}, .measure_count = 1042, .note_count = 50000,
        .layout_segment_count = 1, .lane_count = 4, .layer_count = 0};
    return model;
}
} // namespace

TEST_CASE("Workspace summary retains owned text and zero warmed allocations",
          "[sys][frame-arena][projection]") {
    const auto model = frame_summary_model();
    const wormedit::song_document_t document;
    const std::string status = "ready";
    frontend_workspace_view_t second{};
    second.refill(model, document, status, {}, false);
    const auto* first_text = second.view.summary_lines[0].data();
    const auto before = frame_heap_allocation_snapshot();
    second.refill(model, document, status, {}, false);
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(second.view.summary_lines.size() == 5);
    check_frame_storage(std::strcmp(second.view.summary_lines[0].c_str(), "Measures: 1042") == 0);
    check_frame_storage(std::strcmp(second.view.summary_lines[1].c_str(), "Notes: 50000") == 0);
    check_frame_storage(std::strcmp(second.view.summary_lines[3].c_str(), "Visible lane definitions: 4") == 0);
    check_frame_storage(first_text == second.view.summary_lines[0].data());
}

TEST_CASE("Persistent workspace refill retains converted capacity without warmed allocations",
          "[sys][projection][steady-state]") {
    const auto model = frame_summary_model();
    const wormedit::song_document_t document;
    const std::string status = "ready";
    frontend_workspace_view_t projection{};
    projection.refill(model, document, status, {}, false);
    projection.view.compose.measure_lane.selected_bar_lines.reserve(8);
    projection.view.compose.measure_lane.selected_bar_lines.push_back(wormedit::measure_id_t{5});
    const auto capacity = projection.view.compose.measure_lane.selected_bar_lines.capacity();
    projection.view.compare.visible = true;
    const auto before = frame_heap_allocation_snapshot();
    projection.refill(model, document, status, {}, false);
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(projection.view.compose.measure_lane.selected_bar_lines.capacity() == capacity);
    check_frame_storage(projection.view.compose.measure_lane.selected_bar_lines.empty());
    check_frame_storage(!projection.view.compare.visible);
    check_frame_storage(projection.view.summary_lines.size() == 5);
}

TEST_CASE("Workspace summary retains owned text after a move",
          "[sys][frame-arena][projection]") {
    const auto model = frame_summary_model();
    const wormedit::song_document_t document;
    const std::string status = "ready";
    auto projection = frontend_workspace_view_t::from(model, document, status, {}, false);
    auto retained = std::move(projection);

    check_frame_storage(std::strcmp(retained.view.summary_lines[1].c_str(), "Notes: 50000") == 0);
}

TEST_CASE("Audio Slices projects every asset ID",
          "[sys][frame-arena][projection]") {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::audio_slices;
    model.tab_view = wormedit::workspace_audio_slices_view_t{
        .audio_assets = {wormedit::asset_id_t{7}, wormedit::asset_id_t{9}}};
    const wormedit::song_document_t document;
    const std::string status = "ready";
    auto projection = frontend_workspace_view_t::from(model, document, status, {}, false);

    REQUIRE(!projection.view.audio_slices->asset_ids.empty());
    check_frame_storage(projection.view.audio_slices->asset_ids.size() == 2);
    check_frame_storage(projection.view.audio_slices->asset_ids[0] == wormedit::asset_id_t{7});
    check_frame_storage(projection.view.audio_slices->asset_ids[1] == wormedit::asset_id_t{9});
    check_frame_storage(projection.view.audio_slices->visible);
}

namespace {
auto setup_arena_model() -> wormedit::workspace_view_t {
    wormedit::workspace_view_t model;
    model.active_tab = wormedit::workspace_tab_t::setup;
    model.tab_view = wormedit::workspace_setup_view_t{};
    return model;
}

auto recovery_arena_model() -> wormedit::native_project_recovery_controller_view_t {
    using action = wormedit::native_project_recovery_action_t;
    wormedit::native_project_recovery_controller_view_t recovery;
    recovery.rows.push_back({.target = {.scan_generation = 9, .row_index = 4, .candidate_index = 3},
        .path_label = "/tmp/a-long-inactive-recovery-path.wormedit",
        .status = wormedit::native_project_recovery_candidate_status_t::invalid,
        .comparison = wormedit::native_project_recovery_comparison_t::older_revision,
        .version = wormedit::native_project_document_version_t{.revision = 42},
        .recovery_session_sequence = 0});
    recovery.rows.push_back({.target = {.scan_generation = 9, .row_index = 2, .candidate_index = 8},
        .path_label = "/tmp/a-long-actionable-recovery-path.wormedit",
        .status = wormedit::native_project_recovery_candidate_status_t::valid,
        .comparison = wormedit::native_project_recovery_comparison_t::newer_revision,
        .available_actions = {action::inspect_read_only, action::recover_into_session,
            action::save_as_new_project, action::discard, action::quarantine}});
    recovery.preferred_recovery_row = 0;
    recovery.diagnostics.push_back({.severity = wormedit::diagnostic_severity_t::warning,
        .message = "First retained recovery diagnostic", .path = "recovery/candidate.wormedit"});
    recovery.diagnostics.push_back({.message = "Second retained recovery diagnostic"});
    return recovery;
}

auto project_setup_recovery(const wormedit::native_project_recovery_controller_view_t& recovery) -> frontend_workspace_view_t {
    return frontend_workspace_view_t::from(setup_arena_model(), {}, "ready", recovery, true);
}

void check_recovery_arena_rows(const wormedit::ui::workspace_view_t& view) {
    REQUIRE(view.recovery_candidates.size() == 2);
    const auto& active = view.recovery_candidates[0];
    check_frame_storage(active.path_label == "/tmp/a-long-actionable-recovery-path.wormedit");
    check_frame_storage(active.file_name() == "a-long-actionable-recovery-path.wormedit");
    check_frame_storage(active.status == "valid" && !active.problem);
    check_frame_storage(active.summary == "newer");
    check_frame_storage(active.disabled_reason.empty());
    using action_t = wormedit::native_project_recovery_action_t;
    for (const auto action : {action_t::inspect_read_only, action_t::recover_into_session,
                              action_t::save_as_new_project, action_t::discard, action_t::quarantine})
        check_frame_storage(active.can(action));
    check_frame_storage(active.scan_generation == 9 && active.row_index == 2 && active.candidate_index == 8);
    const auto& inactive = view.recovery_candidates[1];
    check_frame_storage(inactive.status == "invalid" && inactive.problem);
    check_frame_storage(inactive.summary ==
        "older · revision 42 · session 0 · recommended recovery");
    check_frame_storage(inactive.disabled_reason == "No safe action is available for this candidate.");
    check_frame_storage(inactive.actions.empty());
    check_frame_storage(inactive.scan_generation == 9 && inactive.row_index == 4 && inactive.candidate_index == 3);
}
} // namespace

TEST_CASE("Setup and Recovery preserves source-independent ordering and action tokens",
          "[sys][frame-arena][setup-recovery]") {
    auto recovery = recovery_arena_model();
    auto frame = project_setup_recovery(recovery);
    recovery.rows.clear();
    recovery.diagnostics.clear();
    auto moved = std::move(frame);

    check_recovery_arena_rows(moved.view);
    check_frame_storage(moved.view.recovery_has_actionable_candidate);
    check_frame_storage(moved.view.recovery_panel_visible);
    check_frame_storage(!moved.view.recovery_rows_truncated);
    REQUIRE(moved.view.recovery_diagnostics.size() == 2);
    check_frame_storage(std::strcmp(moved.view.recovery_diagnostics[0].c_str(),
        "First retained recovery diagnostic (recovery/candidate.wormedit)") == 0);
    check_frame_storage(std::strcmp(moved.view.recovery_diagnostics[1].c_str(),
        "Second retained recovery diagnostic") == 0);
}

TEST_CASE("Recovery summaries retain maximum numeric values and disabled action reasons",
          "[sys][frame-arena][setup-recovery]") {
    auto recovery = recovery_arena_model();
    auto& active = recovery.rows[1];
    active.version = wormedit::native_project_document_version_t{
        .revision = std::numeric_limits<std::uint64_t>::max()};
    active.recovery_session_sequence = std::numeric_limits<std::uint64_t>::max();
    active.available_actions = {wormedit::native_project_recovery_action_t::inspect_read_only};
    const auto frame = project_setup_recovery(recovery);
    check_frame_storage(frame.view.recovery_candidates[0].summary ==
        "newer · revision 18446744073709551615 · session 18446744073709551615");
    check_frame_storage(frame.view.recovery_candidates[0].disabled_reason.empty());
    check_frame_storage(frame.view.recovery_candidates[0].can(
        wormedit::native_project_recovery_action_t::inspect_read_only));
    recovery.rows.resize(5, active);
    recovery.diagnostics.resize(5, recovery.diagnostics.front());
    const auto bounded = project_setup_recovery(recovery);
    check_frame_storage(bounded.view.recovery_candidates.size() == 5);
    check_frame_storage(!bounded.view.recovery_rows_truncated);
    check_frame_storage(bounded.view.recovery_diagnostics.size() == 5);
}

TEST_CASE("Recovery retains long path labels",
          "[sys][frame-arena][setup-recovery]") {
    auto long_model = recovery_arena_model();
    long_model.rows[0].path_label.assign(4096, 'p');
    const auto long_rows = project_setup_recovery(long_model);
    REQUIRE(long_rows.view.recovery_candidates.size() == 2);
    check_frame_storage(!long_rows.view.recovery_rows_truncated);
    check_frame_storage(long_rows.view.recovery_candidates[1].path_label.size() == 4096);
}

TEST_CASE("Warmed Setup and Recovery refill allocates no heap across repeated projections",
          "[sys][frame-arena][setup-recovery]") {
    auto recovery = recovery_arena_model();
    const auto model = setup_arena_model();
    const wormedit::song_document_t document;
    const std::string status = "ready";
    frontend_workspace_view_t frame{};
    auto project = [&] { frame.refill(model, document, status, recovery, true); };
    project();
    bool stable = true;
    bool zero_new = true;
    for (int iteration = 0; iteration < 3; ++iteration) {
        const auto start = frame_heap_allocation_snapshot();
        project();
        const auto finish = frame_heap_allocation_snapshot();
        zero_new = zero_new && finish.count == start.count;
        stable = stable && frame.view.recovery_candidates.size() == 2;
    }
    check_frame_storage(zero_new);
    check_frame_storage(stable);
}

TEST_CASE("notification views refill retained storage without warm allocations",
          "[notifications][frontend][allocation]") {
    wormedit::notification_center_t center;
    center.post(wormedit::notification_severity_t::error, wormedit::notification_source_t::system,
                std::string(180, 'E'));
    center.drain_inbox(std::chrono::nanoseconds{0});
    wormedit::sys::notification_history_runtime_t runtime;
    runtime.visible = true;
    wormedit::song_document_t document;
    wormedit::ui::notification_view_t view;
    view.refill(center, std::chrono::nanoseconds{0});
    view.history.refill(runtime, center, document, std::chrono::nanoseconds{0});
    const auto before = frame_heap_allocation_snapshot();
    view.reset();
    view.refill(center, std::chrono::nanoseconds{0});
    view.history.refill(runtime, center, document, std::chrono::nanoseconds{0});
    const auto after = frame_heap_allocation_snapshot();
    CHECK(after.count == before.count);
    CHECK(after.bytes == before.bytes);
    REQUIRE(view.toasts.size() == 1);
    REQUIRE(view.history.rows.size() == 1);
    CHECK(view.toasts.front().message == view.history.rows.front().message);
}

TEST_CASE("Warmed retained timing projection preserves storage without heap allocations",
          "[sys][timing-projection][allocation]") {
    auto document = metadata_arena_document();
    document.id = wormedit::song_id_t{1};
    auto& chart = document.charts.front();
    chart.divisions_per_standard_measure = 960;
    chart.measures.push_back({.id = wormedit::measure_id_t{1},
                              .definition = {{1, 1}, wormedit::meter_t{4, 4}}});
    auto history = wormedit::document_history_t::from(std::move(document));
    wormedit::workspace_controller_t workspace;
    workspace.selected_chart = wormedit::chart_id_t{1};
    frontend_workspace_view_t flattened;
    timing_scene_cache_t cache;
    timing_grid_state_t grid{.supported_denominators = {1, 2, 4, 8}, .active_denominator = 4};
    populate_timing_view_for_compose(flattened, history, workspace, cache,
                                    1280, 980, grid, nullptr);
    const auto* denominators = flattened.view.timing.supported_snap_denominators.data();
    const auto before = frame_heap_allocation_snapshot();
    flattened.view.timing.reset();
    populate_timing_view_for_compose(flattened, history, workspace, cache,
                                    1280, 980, grid, nullptr);
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(after.bytes == before.bytes);
    check_frame_storage(flattened.view.timing.supported_snap_denominators.data() == denominators);
    check_frame_storage(flattened.view.timing.supported_snap_denominators == grid.supported_denominators);
}

TEST_CASE("Project options and shortcut projections reuse warmed nested storage",
          "[sys][project-options][allocation]") {
    auto document = metadata_arena_document();
    document.id = wormedit::song_id_t{1};
    document.output_groups.push_back({.name = std::string(180, 'g'),
        .family = wormedit::format_family_t::bms, .charts = {wormedit::chart_id_t{1}},
        .destination_kind = wormedit::output_destination_kind_t::file,
        .relative_output_path = "exports/a-long-retained-output-chart.bms"});
    project_chart_runtime_t project;
    frontend_workspace_view_t frame;
    frame.view.setup->visible = true;
    project.collect_output_preview(document);
    project.prepare_setup(document);
    auto preview = std::make_shared<output_group_export_preparation_t>();
    preview->files.push_back({.path = std::string(180, 'p'), .bytes = 123});
    preview->converted.diagnostics.push_back({
        .severity = wormedit::diagnostic_severity_t::warning, .message = std::string(180, 'w')});
    project.output_previews.front().accept(std::move(preview));
    frame.view.setup->refill(project, document);
    options_runtime_t options;
    open_options(options, wormedit::program_preferences_t{});
    options.draft.audio.osu_skin_directory = std::string(180, 's');
    frame.view.options->refill(options);
    wormedit::command_registry_t registry;
    for (const auto* id : {"test.first", "test.second"}) {
        REQUIRE(wormedit::register_command(registry, {.definition = {
            .id = {id}, .display_name = id, .localization_key = id,
            .category = wormedit::command_category_t::edit,
            .focus_scope = wormedit::command_focus_scope_t::global,
            .default_shortcuts = {{.key = wormedit::shortcut_key_t::s}},
            .enabled = true,
            .invoke = [](const wormedit::command_invocation_context_t&) {
                return wormedit::dispatch_outcome_t{.value = true};
            }}}).value);
    }
    shortcut_rows_projection_t shortcuts;
    shortcuts.refill(registry, wormedit::shortcut_primary_modifier_t::control);
    frame.view.options->shortcut_rows.assign(shortcuts.rows().begin(), shortcuts.rows().end());
    const auto* plans = frame.view.setup->output_groups.front().plan_rows.data();
    const auto before = frame_heap_allocation_snapshot();
    frame.reset();
    frame.view.setup->visible = true;
    frame.view.setup->refill(project, document);
    frame.view.options->refill(options);
    shortcuts.refill(registry, wormedit::shortcut_primary_modifier_t::control);
    frame.view.options->shortcut_rows.assign(shortcuts.rows().begin(), shortcuts.rows().end());
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(after.count == before.count);
    check_frame_storage(after.bytes == before.bytes);
    REQUIRE(frame.view.setup->output_groups.front().plan_rows.size() == 1);
    check_frame_storage(frame.view.setup->output_groups.front().plan_rows.data() == plans);
    check_frame_storage(frame.view.setup->output_groups.front().plan_rows.front().path.size() == 180);
    check_frame_storage(frame.view.setup->output_groups.front().diagnostics.front().message.size() == 180);
    REQUIRE(frame.view.options->shortcut_rows.size() == 2);
    check_frame_storage(frame.view.options->shortcut_rows.front().conflict);
}

TEST_CASE("Output suggestions query long profile identities without copying text",
          "[sys][project-options][allocation]") {
    wormedit::chart_document_t chart;
    chart.lane_layouts.emplace_back();
    chart.lane_layouts.front().layout.profile_id.assign(180, 'p');
    const auto before = frame_heap_allocation_snapshot();
    const auto suggestions = wormedit::suggested_output_groups(chart);
    const auto after = frame_heap_allocation_snapshot();
    check_frame_storage(suggestions.empty());
    check_frame_storage(after.count == before.count);
    check_frame_storage(after.bytes == before.bytes);
}
