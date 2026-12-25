#include "sys/app/project_transition.h"
#include "sys/project/project_save_paths.h"
#include "ui/frontend/session_requests.h"
#include "../support/temporary_directory.h"

#include <wormedit/formats/bms_encoding_guess.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>

namespace {
using namespace wormedit;
using namespace wormedit::sys;

auto close_request(const project_transition_t& transition, WormUiCloseDecision decision)
    -> ui::close_request_t {
    const auto view = transition.close_view(false);
    REQUIRE(view.visible);
    return {.decision = decision, .project_id = view.project_id, .revision = view.revision};
}

void check_no_project_dialog(const project_transition_t& transition) {
    CHECK_FALSE(transition.close_view(false).visible);
    CHECK_FALSE(transition.import_options());
}

auto collect_open(project_open_runtime_t& runtime, project_transition_t& transition,
                  project_open_identity_t current) -> project_open_result_t {
    auto completed = runtime.wait();
    REQUIRE(completed);
    REQUIRE(completed->has_value());
    auto& result = **completed->value().payload;
    REQUIRE(transition.complete_open(completed->value().identity, current, &result));
    return std::move(result);
}

auto run_open(project_transition_t& transition, project_transition_t::decision_t decision)
    -> project_open_result_t {
    const auto& intent = std::get<open_project_t>(decision.intent);
    task_scheduler_t scheduler{1, 1};
    project_open_runtime_t runtime{scheduler};
    const auto encoding = intent.encoding == text_encoding_t::unknown
        ? std::optional<text_encoding_t>{} : std::optional{intent.encoding};
    const auto profile = intent.lane_profile_id.empty()
        ? std::optional<std::string>{} : std::optional{intent.lane_profile_id};
    REQUIRE(runtime.start(intent.path, encoding, decision.origin, project_open_runtime_t::open, profile));
    transition.open_started(intent, decision.origin);
    check_no_project_dialog(transition);
    return collect_open(runtime, transition, decision.origin);
}

void choose_save(project_transition_t& transition, project_open_identity_t origin) {
    REQUIRE(transition.respond(close_request(transition, WORM_UI_CLOSE_SAVE), origin) ==
            project_transition_t::response_t::proceed);
    REQUIRE(transition.is_choosing_save_path());
}

void check_saved_new_project(const project_transition_t::decision_t* decision, project_open_identity_t origin) {
    REQUIRE(decision);
    CHECK(decision->origin == origin);
    CHECK(std::get<new_project_t>(decision->intent).layout_id == "bme-7k-outside-scratch");
}

auto discard_to_open(project_transition_t& transition, open_project_t intent, project_open_identity_t origin)
    -> project_open_result_t {
    transition.begin(std::move(intent), origin);
    REQUIRE(transition.respond(close_request(transition, WORM_UI_CLOSE_DISCARD), origin) ==
            project_transition_t::response_t::discard);
    REQUIRE(transition.decision());
    return run_open(transition, *transition.decision());
}

auto retry_open(project_transition_t& transition, const open_project_t& choices, project_open_identity_t origin)
    -> project_open_result_t {
    const auto retry = transition.retry(choices, origin);
    REQUIRE(retry);
    CHECK(retry->origin == origin);
    return run_open(transition, *retry);
}

void check_import_options(const project_transition_t& transition, bool require_profile, text_encoding_t encoding) {
    const auto* options = transition.import_options();
    REQUIRE(options);
    CHECK_FALSE(transition.close_view(false).visible);
    CHECK(options->profile_required == require_profile);
    CHECK(options->intent.encoding == encoding);
}
} // namespace

TEST_CASE("Saving the captured revision resumes the requested New project",
          "[project-transition][project-save]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    auto history = document_history_t::from({.id = song_id_t{15}, .revision = 4}, 128, false);
    const project_open_identity_t origin{.document = document_stamp_t::from(history.document), .session_generation = 2};
    project_transition_t transition;
    transition.begin(new_project_t{.layout_id = "bme-7k-outside-scratch"}, origin);
    choose_save(transition, origin);
    transition.save_started(origin.document);
    CHECK(transition.close_view(false).visible);

    const auto destination = directory->path() / "saved.wormedit";
    const auto saved = create_project_save({.document = history.document, .destination = destination});
    REQUIRE(saved.storage.value);
    saved.publish_paths(history, {});
    history.mark_saved_at(origin.document.revision);
    check_saved_new_project(transition.save_completed(origin.document, is_document_dirty(history)), origin);
    CHECK(open_project_file(destination).is_success());
}

TEST_CASE("Failed save retains the confirmation and Cancel releases its intent", "[project-transition]") {
    const project_open_identity_t origin{.document = {.project = song_id_t{4}, .revision = 7}};
    project_transition_t transition;
    transition.begin(close_project_t{}, origin);
    (void)transition.respond(close_request(transition, WORM_UI_CLOSE_SAVE), origin);
    transition.save_started(origin.document);
    transition.save_failed(origin.document, "Disk is full.");
    CHECK(transition.close_view(false).status_text == "Save failed: Disk is full.");
    REQUIRE(transition.decision());
    CHECK(transition.decision()->origin == origin);

    (void)transition.respond(close_request(transition, WORM_UI_CLOSE_CANCEL), origin);
    CHECK_FALSE(transition.close_view(false).visible);
    CHECK_FALSE(transition.save_completed(origin.document, false));
}

TEST_CASE("Discard opens a BMS chart and option retries retain the original approval", "[project-transition][project-open]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto source = directory->path() / "chart.bms";
    std::ofstream(source, std::ios::binary) << "#PLAYER 1\n#TITLE Caf\xC3\xA9\n#BPM 120\n#WAV01 key.wav\n#00111:01\n";
    const project_open_identity_t origin{.document = {.project = song_id_t{7}, .revision = 8}, .session_generation = 5};
    project_transition_t transition;
    REQUIRE(discard_to_open(transition, {.path = source.string()}, origin).needs_encoding_choice);
    // The bytes are valid UTF-8, so that is where the dialog starts.
    check_import_options(transition, false, text_encoding_t::utf8);
    const auto& samples = transition.import_options()->encoding_guess->samples;
    CHECK(std::ranges::contains(samples, bms_encoding_sample_t{text_encoding_t::utf8, "#TITLE Caf\xC3\xA9"}));

    open_project_t choices{.path = source.string(), .encoding = text_encoding_t::utf8};
    REQUIRE(retry_open(transition, choices, origin).needs_profile_choice);
    check_import_options(transition, true, text_encoding_t::utf8);

    choices.lane_profile_id = "bme-7k-outside-scratch";
    const auto opened = retry_open(transition, choices, origin);
    REQUIRE(opened.document);
    CHECK(opened.document->metadata.title == "Caf\xC3\xA9");
    check_no_project_dialog(transition);
}

TEST_CASE("Failed Open dismisses its confirmation", "[project-transition][project-open]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const project_open_identity_t origin{.document = {.project = song_id_t{3}, .revision = 8}, .session_generation = 5};
    project_transition_t transition;
    const auto path = directory->path() / "missing.bms";
    const auto failed = discard_to_open(transition, {.path = path.string()}, origin);
    CHECK_FALSE(failed.is_success());
    check_no_project_dialog(transition);
}

TEST_CASE("Cancel drops the BMS retry", "[project-transition][project-open]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const project_open_identity_t origin{.document = {.project = song_id_t{3}, .revision = 8}, .session_generation = 5};
    project_transition_t transition;
    const auto source = directory->path() / "chart.bms";
    std::ofstream(source) << "#BPM 120\n#WAV01 key.wav\n#00111:01\n";
    const open_project_t intent{.path = source.string()};
    REQUIRE(discard_to_open(transition, intent, origin).needs_profile_choice);
    check_import_options(transition, true, text_encoding_t::unknown);

    transition.cancel();
    CHECK_FALSE(transition.retry(intent, origin));
    check_no_project_dialog(transition);
}

TEST_CASE("Canceling a quit confirmation resumes the interrupted import options", "[project-transition]") {
    const project_open_identity_t origin{.document = {.project = song_id_t{3}, .revision = 8}, .session_generation = 5};
    project_transition_t transition;
    transition.open_started({.path = "chart.bms"}, origin);
    const project_open_result_t options{.source_path = "chart.bms", .needs_profile_choice = true};
    REQUIRE(transition.complete_open(origin, origin, &options));
    REQUIRE(transition.import_options());
    transition.begin(close_application_t{}, origin);
    CHECK_FALSE(transition.import_options());
    (void)transition.respond(close_request(transition, WORM_UI_CLOSE_CANCEL), origin);
    CHECK_FALSE(transition.close_view(false).visible);
    CHECK(transition.retry({.path = "chart.bms", .lane_profile_id = "bme-7k-outside-scratch"}, origin));
}

TEST_CASE("Session replacement clears import dialogs and preserves the queued chart drop", "[project-transition]") {
    const project_open_identity_t origin{.document = {.project = song_id_t{3}, .revision = 8}, .session_generation = 5};
    project_transition_t transition;
    transition.open_started({.path = "chart.bms"}, origin);
    const project_open_result_t options{.source_path = "chart.bms", .needs_encoding_choice = true};
    REQUIRE(transition.complete_open(origin, origin, &options));
    transition.audio_drop_path() = "audio.wav";
    transition.chart_drop_path() = "dropped.osu";
    transition.reset_session();
    CHECK_FALSE(transition.import_options());
    CHECK(transition.audio_drop_path().empty());
    CHECK(transition.chart_drop_path() == "dropped.osu");
}
