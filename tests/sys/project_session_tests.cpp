#include "sys/app/project_session.h"
#include "sys/project/project_view.h"
#include "../support/temporary_directory.h"

#include <wormedit/persistence/startup_session.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

namespace {
using namespace wormedit;
using namespace wormedit::sys;

auto primary_song() -> song_document_t {
    return {.id = song_id_t{701}, .revision = 1,
            .charts = {{.id = chart_id_t{702}, .measures = {{.id = measure_id_t{703}}}}}};
}

auto older_branch() -> song_document_t {
    auto song = primary_song();
    song.revision = 10;
    song.metadata.title = "Older branch";
    return song;
}

struct session_fixture_t {
    notification_sink_t sink = notification_sink_t::muted();
    project_session_t session{sink, {}};
    project_chart_runtime_t charts;

    void open(const std::filesystem::path& primary) {
        task_scheduler_t scheduler{1, 1};
        project_open_runtime_t runtime{scheduler};
        REQUIRE(runtime.start(primary, {}, {}));
        auto completion = runtime.wait();
        REQUIRE(completion);
        REQUIRE(*completion);
        auto& opened = **completion->value().payload;
        REQUIRE(opened.document);
        auto identity = opened.session_identity();
        REQUIRE(session.replace(std::move(*opened.document), std::move(identity), charts,
                                std::move(opened.recovery_scan)) == project_session_t::replace_result_t::installed);
        session.bind_journal({});
    }

    void edit(std::string title) {
        document_command_transaction_t change(session.history);
        change.document().metadata.title = std::move(title);
        REQUIRE(change.commit("Change title"));
        REQUIRE(session.autosave_loop().flush_journal(session.history.document));
    }
};

auto create_primary(const std::filesystem::path& folder) -> std::filesystem::path {
    const auto primary = folder / "song.wormedit";
    REQUIRE(create_native_project_file(primary, primary_song()).value);
    return primary;
}

void write_older_journal(const std::filesystem::path& primary) {
    const auto position = native_project_journal_position_t::from(native_project_adjacent_backup_path(primary), 50);
    REQUIRE(command_journal_t{position.path}.append({.sequence = 50, .before_revision = 1, .command = "Title",
        .snapshot = {.song = older_branch(), .metadata = {.last_explicit_save_revision = 1, .journal_position = position}}}));
}

void check_preferred_edit(const std::filesystem::path& primary, std::string_view title, std::uint64_t sequence) {
    const auto scan = scan_native_project_recovery_candidates({.primary_path = primary});
    REQUIRE(scan.value.preferred_recovery_candidate);
    const auto& preferred = scan.value.candidates[*scan.value.preferred_recovery_candidate];
    REQUIRE(preferred.document);
    CHECK(preferred.document->metadata.title == title);
    REQUIRE(preferred.recovery_metadata);
    CHECK(preferred.recovery_metadata->session_sequence == sequence);
}

void check_autosave_branches(const std::filesystem::path& primary, const std::filesystem::path& backup) {
    const auto scan = scan_native_project_recovery_candidates({.primary_path = primary});
    bool kept_backup = false;
    bool checkpointed = false;
    for (const auto& candidate : scan.value.candidates) {
        if (!candidate.document || candidate.is_command_journal) continue;
        if (candidate.path == backup) kept_backup = candidate.document->metadata.title == "Older branch";
        else if (candidate.document->metadata.title == "New branch") checkpointed = true;
    }
    CHECK(kept_backup);
    CHECK(checkpointed);
}

TEST_CASE("Opening a native project continues recovery ordering across branches", "[project-session]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto primary = create_primary(directory->path());
    write_older_journal(primary);
    session_fixture_t fixture;
    auto& session = fixture.session;
    SECTION("startup") {
        auto startup = prepare_native_project_startup({}, {.primary_path = primary});
        REQUIRE(session.bind_startup(startup, primary));
        session.bind_journal({});
    }
    SECTION("open in the editor") {
        fixture.open(primary);
    }
    CHECK(session.recovery_controller.view().banner_visible);
    CHECK(session.recovery_controller.view().preferred_recovery_row);
    CHECK(session.autosave_loop().session_sequence() == 50);
    fixture.edit("New branch");
    check_preferred_edit(primary, "New branch", 51);
}

TEST_CASE("An autosave keeps the unresolved adjacent backup recoverable", "[project-session]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto primary = create_primary(directory->path());
    const auto backup = native_project_adjacent_backup_path(primary);
    REQUIRE(create_native_project_recovery_file(backup, older_branch(),
        {.last_explicit_save_revision = 1, .session_sequence = 50}).value);
    session_fixture_t fixture;
    fixture.open(primary);
    fixture.edit("New branch");
    auto& session = fixture.session;
    REQUIRE(session.autosave_loop().set_interval(std::chrono::nanoseconds{1}));
    session.tick_autosave({});
    session.autosave_loop().flush_journal();
    check_autosave_branches(primary, backup);
}

void save_clean_session(const std::filesystem::path& primary, std::string title) {
    session_fixture_t fixture;
    fixture.open(primary);
    fixture.edit(std::move(title));
    auto& session = fixture.session;
    const auto& saved = session.history.document;
    const auto result = create_native_project_file(primary, saved);
    REQUIRE(result.value);
    session.finish_save(primary, {saved.id, saved.revision}, result);
    CHECK_FALSE(session.is_autosave_busy());
}

TEST_CASE("Forty clean project sessions leave no journal generations behind", "[project-session]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto primary = create_primary(directory->path());
    for (int iteration = 0; iteration < 40; ++iteration)
        save_clean_session(primary, "Saved " + std::to_string(iteration));
    for (const auto& entry : std::filesystem::directory_iterator(directory->path()))
        CHECK(entry.path() == primary);
}

TEST_CASE("Explicit save retires only the edits covered by the primary", "[project-session]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto primary = create_primary(directory->path());
    session_fixture_t fixture;
    fixture.open(primary);
    fixture.edit("Saved");
    auto& session = fixture.session;
    const auto saved = session.history.document;
    const auto result = create_native_project_file(primary, saved);
    REQUIRE(result.value);
    fixture.edit("Later");
    session.finish_save(primary, {saved.id, saved.revision}, result);
    session.autosave_loop().flush_journal();
    check_preferred_edit(primary, "Later", 3);
}
TEST_CASE("A save with a directory sync warning retains the session journal", "[project-session]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto primary = create_primary(directory->path());
    session_fixture_t fixture;
    fixture.open(primary);
    fixture.edit("Keep this");
    auto& session = fixture.session;
    const auto& saved = session.history.document;
    const auto result = create_native_project_file(primary, saved, {.allow_stage = [](auto stage, const auto&) {
        return stage != native_project_storage_stage_t::sync_destination_directory;
    }});
    REQUIRE(result.value);
    REQUIRE_FALSE(result.diagnostics.empty());
    session.finish_save(primary, {saved.id, saved.revision}, result);
    session.autosave_loop().flush_journal();
    const auto scan = scan_native_project_recovery_candidates({.primary_path = primary});
    CHECK(std::ranges::any_of(scan.value.candidates, &native_project_recovery_candidate_t::is_command_journal));
}
} // namespace
