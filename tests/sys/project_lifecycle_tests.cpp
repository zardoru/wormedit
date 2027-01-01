#include "sys/app/application_command_state.h"
#include "sys/app/application_editor_views.h"
#include "sys/app/application_jobs.h"
#include "sys/app/project_lifecycle.h"
#include "sys/app/project_session.h"
#include "sys/preferences/preferences_runtime.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/session_requests.h"
#include "ui/frontend/workspace.h"
#include "../support/temporary_directory.h"

#include <wormedit/core/command.h>
#include <wormedit/formats/bms_encoding_guess.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
int frontend_sessions_begun{};
}
// The lifecycle's only frontend call. Counting it here keeps the UI out of this test binary.
void worm_ui_frontend_begin_project_session() { ++frontend_sessions_begun; }

namespace {
using namespace wormedit;
using namespace wormedit::sys;

const ui::project_open_request_t four_keys{.layout_id = "osu-mania-4k"};

auto create_project_file(const std::filesystem::path& folder, std::string_view name, std::uint64_t id)
    -> std::filesystem::path {
    auto path = folder / (std::string{name} + ".wormedit");
    song_document_t song{.id = song_id_t{id}, .revision = 1,
                         .charts = {{.id = chart_id_t{id + 1}, .measures = {{.id = measure_id_t{id + 2}}}}}};
    song.metadata.title = name;
    REQUIRE(create_native_project_file(path, song).value);
    return path;
}

// What the audio owner could observe each time it was told to reconcile.
struct reconciled_project_t {
    std::string title;
    bool dirty{};
    bool remembered{};
    auto operator==(const reconciled_project_t&) const -> bool = default;
};

struct lifecycle_fixture_t {
    notification_center_t center;
    notification_sink_t sink{center};
    project_session_t session{sink, {}};
    application_jobs_t jobs{sink};
    application_command_state_t commands;
    editor_views_t views;
    program_preferences_runtime_t preferences;
    int quits{};
    std::vector<reconciled_project_t> reconciled;
    project_lifecycle_t lifecycle{session, jobs, commands, views, preferences, sink,
        {.request_quit = [this] { ++quits; }, .reconcile_audio_sources = [this] { record_reconcile(); }}};

    explicit lifecycle_fixture_t(const std::filesystem::path& folder) {
        preferences.path = folder / "preferences.json";
        lifecycle.bind_recovery_storage(folder);
    }

    void record_reconcile() {
        reconciled.push_back({.title = session.history.document.metadata.title,
                              .dirty = is_document_dirty(session.history),
                              .remembered = !preferences.recent_files.empty()});
    }

    [[nodiscard]] auto title() const -> const std::string& { return session.history.document.metadata.title; }

    [[nodiscard]] auto input_profile() const -> const input_profile_t& {
        return session.history.document.charts.front().input_profile;
    }

    void request(WormUiWorkspaceActionKind kind, const ui::project_open_request_t& project = {}) {
        REQUIRE(lifecycle.dispatch_transition(kind, project, {}, true));
    }

    void answer(WormUiCloseDecision decision, const std::filesystem::path& save_path = {}) {
        const auto prompt = lifecycle.close_confirmation();
        REQUIRE(prompt.visible);
        REQUIRE(lifecycle.dispatch_transition(
            decision == WORM_UI_CLOSE_SAVE ? WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT : WORM_UI_WORKSPACE_ACTION_NONE,
            {.path = save_path.string()},
            {.decision = decision, .project_id = prompt.project_id, .revision = prompt.revision}, true));
    }

    // A file job stays busy until a poll publishes its result, so this ends exactly when the work is done.
    void finish_file_jobs() {
        while (jobs.is_file_job_busy(application_jobs_t::file_job_scope_t::project_save)) {
            lifecycle.poll_file_jobs();
            std::this_thread::yield();
        }
    }

    void open(const std::filesystem::path& path) {
        request(WORM_UI_WORKSPACE_ACTION_OPEN_FILE, {.path = path.string()});
        finish_file_jobs();
        REQUIRE(session.project_identity.active_project_path == path);
    }

    void submit_title(std::string title) {
        document_command_transaction_t change(session.history);
        change.document().metadata.title = std::move(title);
        REQUIRE(change.commit("Change title"));
    }

    void edit_title(std::string title) {
        submit_title(std::move(title));
        // The edit's journal write counts as autosave work until it is durable.
        REQUIRE(session.autosave_loop().flush_journal(session.history.document));
    }

    void start_autosave() {
        REQUIRE(session.autosave_loop().set_interval(std::chrono::nanoseconds{1}));
        lifecycle.tick_autosave();
        // Busy until the next tick collects it, however quickly the worker finishes.
        REQUIRE(session.is_autosave_busy());
    }

    auto has_posted(std::string_view message) -> bool {
        center.drain_inbox({});
        return std::ranges::contains(center.borrowed_snapshot(notification_capacity), message,
                                     &notification_entry_t::message);
    }
};

auto make_directory() -> test::temporary_directory_t {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    return std::move(*directory);
}

void check_still_closing(const lifecycle_fixture_t& fixture, std::string_view title) {
    CHECK(fixture.lifecycle.close_confirmation().visible);
    CHECK(fixture.session.project_identity.is_loaded());
    CHECK(fixture.title() == title);
}

void check_closed(const lifecycle_fixture_t& fixture) {
    CHECK_FALSE(fixture.lifecycle.close_confirmation().visible);
    CHECK_FALSE(fixture.session.project_identity.is_loaded());
}

void check_refused_save(lifecycle_fixture_t& fixture, const std::filesystem::path& path, std::string_view reason) {
    fixture.answer(WORM_UI_CLOSE_SAVE, path);
    CHECK(fixture.lifecycle.close_confirmation().status_text == "Save failed: " + std::string{reason});
}

TEST_CASE("Saving from the close prompt closes the project only after the save finishes", "[project-lifecycle]") {
    const auto directory = make_directory();
    const auto path = create_project_file(directory.path(), "Song", 701);
    lifecycle_fixture_t fixture{directory.path()};
    fixture.open(path);
    fixture.edit_title("Edited");
    fixture.request(WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT);
    check_still_closing(fixture, "Edited");
    fixture.answer(WORM_UI_CLOSE_SAVE);
    check_still_closing(fixture, "Edited");
    fixture.finish_file_jobs();
    check_closed(fixture);
    fixture.open(path);
    CHECK(fixture.title() == "Edited");
}

TEST_CASE("Audio reconciles with the saved project before the close replaces it", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    fixture.open(create_project_file(directory.path(), "Song", 701));
    fixture.edit_title("Edited");
    fixture.request(WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT);
    fixture.reconciled.clear();
    fixture.preferences.recent_files.clear();
    const auto sessions_before = frontend_sessions_begun;
    fixture.answer(WORM_UI_CLOSE_SAVE);
    CHECK(frontend_sessions_begun == sessions_before);
    fixture.finish_file_jobs();
    CHECK(frontend_sessions_begun == sessions_before + 1);
    CHECK(fixture.reconciled == std::vector<reconciled_project_t>{
        {.title = "Edited", .dirty = false, .remembered = true},
        {.title = fixture.title(), .dirty = false, .remembered = true}});
}

TEST_CASE("Quitting waits for the save the prompt started", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    fixture.open(create_project_file(directory.path(), "Song", 701));
    fixture.edit_title("Edited");
    fixture.request(WORM_UI_WORKSPACE_ACTION_QUIT);
    fixture.answer(WORM_UI_CLOSE_SAVE);
    CHECK(fixture.quits == 0);
    fixture.finish_file_jobs();
    CHECK(fixture.quits == 1);
    CHECK(fixture.session.project_identity.is_loaded());
}

TEST_CASE("A refused save keeps the close prompt open and says why", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    fixture.request(WORM_UI_WORKSPACE_ACTION_NEW_PROJECT, four_keys);
    REQUIRE(fixture.session.project_identity.is_fresh_blank_project());
    fixture.edit_title("Edited");
    fixture.request(WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT);

    check_refused_save(fixture, directory.path() / "song.txt", "Choose a .wormedit project filename.");
    CHECK(fixture.has_posted("Choose a .wormedit project filename."));
    check_refused_save(fixture, {}, "Choose a native project path to save.");
    check_still_closing(fixture, "Edited");

    fixture.answer(WORM_UI_CLOSE_SAVE, directory.path() / "song");
    fixture.finish_file_jobs();
    check_closed(fixture);
    CHECK(std::filesystem::exists(directory.path() / "song.wormedit"));
}

TEST_CASE("An opened file is discarded when the current document changed meanwhile", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    const auto current = create_project_file(directory.path(), "Current", 701);
    const auto other = create_project_file(directory.path(), "Other", 801);
    fixture.open(current);
    fixture.request(WORM_UI_WORKSPACE_ACTION_OPEN_FILE, {.path = other.string()});
    fixture.edit_title("Edited while opening");
    fixture.finish_file_jobs();
    CHECK(fixture.title() == "Edited while opening");
    CHECK(fixture.session.project_identity.active_project_path == current);
    CHECK(fixture.has_posted("Opening discarded because the current project changed."));
}

TEST_CASE("A project is not replaced while an explicit save needs it", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    fixture.open(create_project_file(directory.path(), "Song", 701));
    fixture.edit_title("Edited");
    REQUIRE(fixture.lifecycle.dispatch_session_action(WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT, {}));
    fixture.request(WORM_UI_WORKSPACE_ACTION_NEW_PROJECT, four_keys);
    CHECK_FALSE(fixture.lifecycle.close_confirmation().visible);
    CHECK(fixture.title() == "Edited");
    CHECK(fixture.has_posted("Wait for the current file operation before closing the project."));
}

TEST_CASE("Close immediately after an edit offers to save while the journal is writing", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    const auto path = create_project_file(directory.path(), "Song", 701);
    fixture.open(path);
    fixture.submit_title("Latest");
    REQUIRE(fixture.session.is_autosave_busy());
    fixture.request(WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT);
    fixture.answer(WORM_UI_CLOSE_SAVE);
    fixture.finish_file_jobs();
    check_closed(fixture);
    fixture.open(path);
    CHECK(fixture.title() == "Latest");
}

TEST_CASE("Closing without confirmation drains the journal without opening a prompt", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    fixture.open(create_project_file(directory.path(), "Song", 701));
    fixture.submit_title("Edited");
    REQUIRE(fixture.session.is_autosave_busy());
    fixture.lifecycle.request_transition(close_project_t{}, false);
    CHECK_FALSE(fixture.lifecycle.close_confirmation().visible);
    REQUIRE(fixture.session.project_identity.is_loaded());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (fixture.session.is_autosave_busy() && std::chrono::steady_clock::now() < deadline) {
        fixture.lifecycle.tick_autosave();
        std::this_thread::yield();
    }
    check_closed(fixture);
}

void request_discard_during_autosave(lifecycle_fixture_t& fixture, const std::filesystem::path& directory) {
    fixture.open(create_project_file(directory, "Song", 701));
    fixture.edit_title("Edited");
    fixture.request(WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT);
    fixture.start_autosave();
    fixture.answer(WORM_UI_CLOSE_DISCARD);
    REQUIRE(fixture.lifecycle.close_confirmation().status_text == "Waiting for autosave…");
    REQUIRE(fixture.session.project_identity.is_loaded());
}

TEST_CASE("A confirmed discard resumes when autosave finishes unless cancelled", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    request_discard_during_autosave(fixture, directory.path());
    SECTION("discard completes without a second click") {
        fixture.session.autosave_loop().flush_journal();
        fixture.lifecycle.tick_autosave();
        check_closed(fixture);
    }
    SECTION("cancel revokes the approval") {
        fixture.answer(WORM_UI_CLOSE_CANCEL);
        fixture.session.autosave_loop().flush_journal();
        fixture.lifecycle.tick_autosave();
        CHECK_FALSE(fixture.lifecycle.close_confirmation().visible);
        CHECK(fixture.title() == "Edited");
    }
}

TEST_CASE("An edit during autosave needs fresh confirmation before discard", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    request_discard_during_autosave(fixture, directory.path());
    REQUIRE(fixture.session.autosave_loop().set_interval(std::chrono::minutes{5}));
    fixture.edit_title("Newer");
    fixture.lifecycle.tick_autosave();
    check_still_closing(fixture, "Newer");
    CHECK(fixture.lifecycle.close_confirmation().revision == fixture.session.history.document.revision);
}

TEST_CASE("Autosave starts only when no file is being opened", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    fixture.open(create_project_file(directory.path(), "Song", 701));
    fixture.edit_title("Edited");
    REQUIRE(fixture.session.autosave_loop().set_interval(std::chrono::nanoseconds{1}));
    fixture.request(WORM_UI_WORKSPACE_ACTION_OPEN_FILE,
                    {.path = create_project_file(directory.path(), "Other", 801).string()});
    fixture.answer(WORM_UI_CLOSE_DISCARD);
    fixture.lifecycle.tick_autosave();
    CHECK_FALSE(fixture.session.is_autosave_busy());
    fixture.finish_file_jobs();
    CHECK(fixture.title() == "Other");
}

TEST_CASE("Default lane keys reach new projects but never an opened native project", "[project-lifecycle]") {
    const auto directory = make_directory();
    lifecycle_fixture_t fixture{directory.path()};
    fixture.request(WORM_UI_WORKSPACE_ACTION_NEW_PROJECT, four_keys);
    const input_profile_t built_in = fixture.input_profile();
    const auto path = directory.path() / "four.wormedit";
    REQUIRE(fixture.lifecycle.dispatch_session_action(WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT, {.path = path.string()}));
    fixture.finish_file_jobs();

    fixture.preferences.preferences.default_lane_keys.bindings[4] = lane_key_bindings_t::dfjk();
    fixture.request(WORM_UI_WORKSPACE_ACTION_NEW_PROJECT, four_keys);
    CHECK(fixture.input_profile() != built_in);
    fixture.open(path);
    CHECK(fixture.input_profile() == built_in);
}

} // namespace

namespace {
// An opened BMS file whose text encoding the user still has to choose.
auto unanswered_import() -> project_transition_t {
    const project_open_identity_t origin{.document = {.project = song_id_t{7}, .revision = 8}};
    const project_open_result_t unreadable{
        .source_path = "chart.bms", .needs_encoding_choice = true, .bms_encoding = text_encoding_t::cp932,
        .encoding_guess = std::make_shared<const bms_encoding_guess_t>(
            bms_encoding_guess_t{.samples = {{text_encoding_t::cp932, "#TITLE song"}}})};
    project_transition_t transition;
    transition.open_started({.path = "chart.bms"}, origin);
    REQUIRE(transition.complete_open(origin, origin, &unreadable));
    return transition;
}
} // namespace

TEST_CASE("The import dialog shows a file's unanswered choices", "[project-lifecycle]") {
    const auto transition = unanswered_import();
    ui::workspace_view_t view;
    transition.fill_view(view);
    CHECK(view.pending_bms_encoding_path == "chart.bms");
    CHECK(view.pending_bms_encoding == text_encoding_t::cp932);
    CHECK_FALSE(view.pending_bms_profile_required);
    REQUIRE(view.pending_bms_encoding_samples.size() == 1);
    CHECK(view.pending_bms_encoding_samples.front().label == "#TITLE song");
}

TEST_CASE("Answering the import dialog clears it and keeps the dropped song", "[project-lifecycle]") {
    auto transition = unanswered_import();
    transition.audio_drop_path() = "song.ogg";
    ui::workspace_view_t view;
    transition.fill_view(view);
    transition.cancel();
    transition.fill_view(view);
    CHECK(view.pending_bms_encoding_path.empty());
    CHECK(view.pending_bms_encoding_samples.empty());
    CHECK(view.pending_new_project_audio_path == "song.ogg");
}
