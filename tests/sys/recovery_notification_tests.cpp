#include "sys/project/recovery_notification_feedback.h"
#include "sys/project/project_open.h"
#include "session_window_overloads.h"
#include <catch2/catch_test_macros.hpp>
#include <fstream>
using namespace wormedit;
using namespace wormedit::sys;
namespace {
void expect_recovery(bool value) { REQUIRE(value); }
inline auto dispatch_recovery_ui_action(const wormedit::ui::workspace_action_t& action,
    native_project_recovery_controller_t& controller, document_history_t& history,
    workspace_controller_t& workspace,
    const project_identity_t& current, native_project_autosave_loop_t& autosave_loop,
    std::optional<project_identity_t>& recovered, const notification_sink_t& notifications) -> std::string {
    return wormedit::sys::dispatch_recovery_ui_action(action.kind, action.recovery, controller, history, workspace,
                                       current, autosave_loop, recovered, notifications);
}

struct recovery_fixture_t {
    notification_center_t center;
    notification_sink_t sink{center};
    task_scheduler_t scheduler{1, 16};
    native_project_autosave_loop_t autosave{native_project_autosave_loop_t::clock_t::now(), scheduler};
    std::filesystem::path directory = std::filesystem::temp_directory_path() /
        ("wormedit-recovery-notification-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    document_history_t history = document_history_t::from({.schema_version = 2, .id = song_id_t{417}, .revision = 5});
    workspace_controller_t workspace;
    native_project_recovery_controller_t controller;
    std::optional<project_identity_t> recovered;
    explicit recovery_fixture_t(std::uint64_t primary_revision = 5) {
        std::filesystem::create_directories(directory);
        const auto binding = workspace_controller_t::from(history);
        expect_recovery(static_cast<bool>((binding.value && binding.diagnostics.empty())));
        workspace = *binding.value;
        const auto primary = directory / "chart.wormedit";
        auto primary_document = history.document;
        primary_document.revision = primary_revision;
        expect_recovery(create_native_project_file(primary, primary_document).value);
        history = document_history_t::from(primary_document, 128, true);
        auto backup = history.document;
        backup.revision = 6;
        expect_recovery(create_native_project_recovery_file(native_project_adjacent_backup_path(primary),
            backup, {.session_sequence = 2}).value);
        (void)controller.replace_scan(scan_native_project_recovery_candidates(
            {.primary_path = primary, .discover_stale_temporaries = false}));
    }
    ~recovery_fixture_t() {
        std::error_code error;
        std::filesystem::remove_all(directory, error);
    }
    auto action(WormUiWorkspaceActionKind kind) -> wormedit::ui::workspace_action_t {
        const auto target = controller.view().rows.at(1).target;
        wormedit::ui::workspace_action_t value{};
        value.kind = kind;
        value.recovery.scan_generation = target.scan_generation;
        value.recovery.row_index = target.row_index;
        value.recovery.candidate_index = target.candidate_index;
        return value;
    }
    auto dispatch(const wormedit::ui::workspace_action_t& action, std::uint64_t primary_revision = 5) -> std::string {
        const project_identity_t current{.session_loaded = true, .native_project_loaded = true,
            .active_project_path = directory / "chart.wormedit", .asset_base = directory,
            .scanned_primary_version = native_project_document_version_t{song_id_t{417}, primary_revision}};
        return dispatch_recovery_ui_action(action, controller, history, workspace, current, autosave,
                                           recovered, sink);
    }
    auto entries() -> std::vector<notification_entry_t> {
        center.drain_inbox(notification_time_t{0});
        return center.snapshot(notification_capacity);
    }
};
}
TEST_CASE("Recovery retains revision-zero disk identity after clean history initialization", "[unit][sys][recovery-notification]") {
    recovery_fixture_t fixture{0};
    expect_recovery(fixture.history.document.revision == 1);
    SECTION("clean session") {
        expect_recovery(fixture.dispatch(fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER), 0) ==
            "Recovery loaded into the current session. Review it and save explicitly.");
        expect_recovery(fixture.recovered.has_value());
        expect_recovery(fixture.history.document.revision == 6);
    }
    SECTION("different session revision") {
        fixture.history.document.revision = 2;
        expect_recovery(fixture.dispatch(fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER), 0).find(
            "current session no longer matches") != std::string::npos);
        expect_recovery(!fixture.recovered);
    }
}
TEST_CASE("Recovery inspection is read-only info and loading is explicit success", "[unit][sys][recovery-notification]") {
    recovery_fixture_t fixture;
    expect_recovery(fixture.dispatch(fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_INSPECT)) ==
        "Inspected recovery candidate read-only:  (revision 6).");
    expect_recovery(fixture.history.document.revision == 5);
    auto entries = fixture.entries();
    expect_recovery(entries.size() == 1);
    expect_recovery(entries[0].severity == notification_severity_t::info);
    expect_recovery(entries[0].source == notification_source_t::recovery);
    expect_recovery(fixture.dispatch(fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER)) ==
        "Recovery loaded into the current session. Review it and save explicitly.");
    expect_recovery(fixture.history.document.revision == 6);
    expect_recovery(fixture.recovered.has_value());
    entries = fixture.entries();
    expect_recovery(entries.size() == 2);
    expect_recovery(entries[0].severity == notification_severity_t::success);
}
TEST_CASE("Recovery binds the native project folder and refreshes relative audio",
          "[unit][sys][recovery-notification]") {
    recovery_fixture_t fixture;
    const auto primary = fixture.directory / "chart.wormedit";
    auto backup = fixture.history.document;
    backup.revision = 6;
    backup.audio_assets = {{.id = asset_id_t{1}, .source_path = "present.wav"},
                           {.id = asset_id_t{2}, .source_path = "missing.wav"}};
    backup.resources = {{.id = resource_id_t{1}, .asset = asset_id_t{1},
                         .roles = {resource_role_t::sample}, .missing = true},
                        {.id = resource_id_t{2}, .asset = asset_id_t{2},
                         .roles = {resource_role_t::sample}, .missing = false}};
    std::ofstream(fixture.directory / "present.wav") << "present";
    expect_recovery(create_native_project_recovery_file(native_project_adjacent_backup_path(primary),
        backup, {.last_explicit_save_revision = 5, .session_sequence = 9}).value);
    (void)fixture.controller.replace_scan(scan_native_project_recovery_candidates(
        {.primary_path = primary, .discover_stale_temporaries = false}));

    expect_recovery(fixture.dispatch(fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER)) ==
        "Recovery loaded into the current session. Review it and save explicitly.");
    expect_recovery(fixture.recovered.has_value());
    REQUIRE(fixture.history.document.resources.size() == 2);
    CHECK_FALSE(fixture.history.document.resources[0].missing);
    CHECK(fixture.history.document.resources[1].missing);
    CHECK(fixture.history.document.revision == 6);
    CHECK(is_document_dirty(fixture.history));
    CHECK(fixture.autosave.session_sequence() == 9);
}

TEST_CASE("Recovery validation warns and stale controller diagnostics retain actual severity", "[unit][sys][recovery-notification]") {
    recovery_fixture_t fixture;
    expect_recovery(fixture.dispatch(fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_SAVE_AS)) ==
        "Choose a new project path before using Save as.");
    auto entries = fixture.entries();
    expect_recovery(entries.size() == 1);
    expect_recovery(entries[0].severity == notification_severity_t::warning);
    auto stale = fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_INSPECT);
    stale.recovery.scan_generation -= 1;
    expect_recovery(fixture.dispatch(stale) == "recovery action belongs to a stale scan generation");
    entries = fixture.entries();
    expect_recovery(entries.size() == 2);
    expect_recovery(entries[0].severity == notification_severity_t::error);
    expect_recovery(entries[0].source == notification_source_t::recovery);
    expect_recovery(fixture.history.document.revision == 5);
    expect_recovery(!fixture.recovered);
}
TEST_CASE("Owned recovery destinations retain the input bound", "[unit][sys][recovery-notification]") {
    recovery_fixture_t fixture;
    auto action = fixture.action(WORM_UI_WORKSPACE_ACTION_RECOVERY_SAVE_AS);
    SECTION("overlength") {
        action.recovery.save_as_destination.assign(maximum_recovery_destination_bytes + 1, 'x');
    }
    SECTION("embedded null") {
        action.recovery.save_as_destination = std::string{"a\0b", 3};
    }
    expect_recovery(fixture.dispatch(action) ==
        "The recovery destination is too long or contains a null byte.");
    expect_recovery(fixture.history.document.revision == 5);
    expect_recovery(!fixture.recovered);
    const auto entries = fixture.entries();
    REQUIRE(entries.size() == 1);
    expect_recovery(entries.front().severity == notification_severity_t::warning);
}
TEST_CASE("Recovery scan diagnostics post once per actual generation", "[unit][sys][recovery-notification]") {
    recovery_fixture_t fixture;
    const auto broken = fixture.directory / "broken.wormedit";
    { std::ofstream file(broken); file << "broken recovery bytes"; }
    auto scan = [&] { return scan_native_project_recovery_candidates(
        {.primary_path = broken, .discover_stale_temporaries = false}); };
    (void)fixture.controller.replace_scan(scan());
    expect_recovery(!fixture.controller.view().diagnostics.empty());
    const auto diagnostic = fixture.controller.view().diagnostics.front();
    recovery_scan_notification_publisher_t publisher;
    publisher.publish(fixture.controller.view(), fixture.sink);
    const auto first = fixture.entries();
    expect_recovery(!first.empty());
    expect_recovery(first[0].source == notification_source_t::recovery);
    expect_recovery(first.back().message == diagnostic.message + " (" + diagnostic.path.generic_string() + ")");
    const auto posted = fixture.center.statistics().posted;
    publisher.publish(fixture.controller.view(), fixture.sink);
    expect_recovery(fixture.entries().size() == first.size());
    expect_recovery(fixture.center.statistics().posted == posted);
    (void)fixture.controller.replace_scan(scan());
    publisher.publish(fixture.controller.view(), fixture.sink);
    (void)fixture.entries();
    expect_recovery(fixture.center.statistics().posted == posted * 2);
    expect_recovery(fixture.center.snapshot(notification_capacity).front().count == 2);
}
