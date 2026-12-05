#include <wormedit/core/resource_assignment.h>

#include "resource_assignment_fixtures.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

using namespace wormedit;
using wormedit::resource_assignment_fixture::assignment_song;
using wormedit::resource_assignment_fixture::has_code;

// Windows only treats a path with a drive letter as absolute.
#if defined(_WIN32)
#define TEST_ROOT "C:/tmp"
#else
#define TEST_ROOT "/tmp"
#endif

TEST_CASE("resource paths reject a lone dot component and control bytes",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    CHECK(has_code(apply_resource_asset_relink(history, {.asset = asset_id_t{1}, .source_path = "."}),
                   diagnostic_code_t::invalid_id));
    CHECK(has_code(apply_resource_asset_relink(
                       history, {.asset = asset_id_t{1}, .source_path = "assets/bad\x01.wav"}),
                   diagnostic_code_t::invalid_id));
    CHECK(history.undo.empty());

    const auto reserved = next_resource_asset_id(history.document);
    REQUIRE(reserved);
    const import_resource_asset_action_t action{
        .source_path = TEST_ROOT "/new-audio.wav",
        .copied_project_relative_path = std::filesystem::path{"assets"} /
                                        (std::to_string(reserved->value) + "-bad\x01.wav"),
        .expected_new_asset_id = *reserved,
        .role = resource_role_t::bgm,
        .name = "Copied audio",
        .audio_stream = audio_stream_info_t{48'000, 2, 48'000, true}};
    CHECK(has_code(apply_resource_asset_import(history, action), diagnostic_code_t::invalid_id));
    CHECK(history.undo.empty());
}
