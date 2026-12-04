#include "sys/app/project_transition.h"
#include "sys/project/project_save_paths.h"
#include "../support/temporary_directory.h"

#include <catch2/catch_test_macros.hpp>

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
    CHECK_FALSE(transition.close_view(false).visible);
    CHECK_FALSE(transition.import_options());
    auto completed = runtime.wait();
    REQUIRE(completed);
    REQUIRE(completed->has_value());
    auto& result = **completed->value().payload;
    REQUIRE(transition.complete_open(completed->value().identity, decision.origin, &result));
    return std::move(result);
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
    REQUIRE(transition.respond(close_request(transition, WORM_UI_CLOSE_SAVE), origin) ==
            project_transition_t::response_t::proceed);
    REQUIRE(transition.is_choosing_save_path());

    const auto destination = directory->path() / "saved.wormedit";
    const auto saved = create_project_save({.document = history.document, .destination = destination});
    REQUIRE(saved.storage.value);
    transition.save_started(origin.document);
    CHECK(transition.close_view(false).visible);
    saved.publish_paths(history, {});
    history.mark_saved_at(origin.document.revision);
    const auto* decision = transition.save_completed(origin.document, is_document_dirty(history));
    REQUIRE(decision);
    CHECK(decision->origin == origin);
    CHECK(std::get<new_project_t>(decision->intent).layout_id == "bme-7k-outside-scratch");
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
    transition.begin(open_project_t{.path = source.string()}, origin);
    REQUIRE(transition.respond(close_request(transition, WORM_UI_CLOSE_DISCARD), origin) ==
            project_transition_t::response_t::discard);
    REQUIRE(run_open(transition, *transition.decision()).needs_encoding_choice);
    REQUIRE(transition.import_options());
    CHECK_FALSE(transition.close_view(false).visible);

    const open_project_t encoding{.path = source.string(), .encoding = text_encoding_t::utf8};
    const auto with_encoding = transition.retry(encoding, origin);
    REQUIRE(with_encoding);
    CHECK(with_encoding->origin == origin);
    REQUIRE(run_open(transition, *with_encoding).needs_profile_choice);
    REQUIRE(transition.import_options());
    CHECK(transition.import_options()->intent.encoding == text_encoding_t::utf8);
    auto choices = encoding;
    choices.lane_profile_id = "bme-7k-outside-scratch";
    const auto with_profile = transition.retry(choices, origin);
    REQUIRE(with_profile);
    CHECK(with_profile->origin == origin);
    const auto opened = run_open(transition, *with_profile);
    REQUIRE(opened.document);
    CHECK(opened.document->metadata.title == "Caf\xC3\xA9");
    CHECK_FALSE(transition.import_options());
}

TEST_CASE("Failed Open dismisses its confirmation and Cancel drops the BMS retry", "[project-transition][project-open]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const project_open_identity_t origin{.document = {.project = song_id_t{3}, .revision = 8}, .session_generation = 5};
    project_transition_t transition;
    project_transition_t::decision_t decision{
        .intent = open_project_t{.path = (directory->path() / "chart.bms").string()}, .origin = origin};
    SECTION("missing source leaves no dialog") {
        const auto failed = run_open(transition, decision);
        CHECK_FALSE(failed.is_success());
        CHECK_FALSE(transition.close_view(false).visible);
        CHECK_FALSE(transition.import_options());
    }
    SECTION("BMS options can be canceled before retry") {
        const auto& intent = std::get<open_project_t>(decision.intent);
        std::ofstream(intent.path) << "#BPM 120\n#WAV01 key.wav\n#00111:01\n";
        REQUIRE(run_open(transition, decision).needs_profile_choice);
        REQUIRE(transition.import_options());
        transition.cancel();
        CHECK_FALSE(transition.retry(intent, origin));
    }
}
