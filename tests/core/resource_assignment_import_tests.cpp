#include "resource_assignment_scenarios.h"
#include <wormedit/core/resource_assignment.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::resource_assignment_fixture;

TEST_CASE("resource import registers decoded asset and catalog entry in one history command",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto imported =
        apply_resource_asset_import(history,
                                    {.source_path = TEST_ROOT "/new-audio.wav",
                                     .role = resource_role_t::sample,
                                     .name = "New audio",
                                     .allocate_bms_identifier = true,
                                     .audio_stream = audio_stream_info_t{48'000, 2, 48'000, true}});
    REQUIRE(imported);
    REQUIRE(history.document.audio_assets.size() == 4);
    REQUIRE(history.document.resources.size() == 6);
    CHECK(history.document.resources.back().asset == history.document.audio_assets.back().id);
    CHECK(history.document.resources.back().target_identities.front().identifier == "01");
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.audio_assets.size() == 3);
    CHECK(history.document.resources.size() == 5);
    REQUIRE(redo_document_command(history));
    CHECK(history.document.resources.size() == 6);

    const auto reused =
        apply_resource_asset_import(history,
                                    {.source_path = TEST_ROOT "/new-audio.wav",
                                     .role = resource_role_t::bgm,
                                     .audio_stream = audio_stream_info_t{48'000, 2, 48'000, true}});
    REQUIRE(reused);
    CHECK(history.document.audio_assets.size() == 4);
    CHECK(history.document.resources.back().asset == history.document.audio_assets.back().id);
}

namespace {

void check_import_extent(bool value) { CHECK(value); }

} // namespace

TEST_CASE("BGM import extends unanchored chart measures in the same undo command",
          "[core][resources][audio-extent]") {
    auto song = assignment_song();
    song.charts.front().source_family = GENERATE(format_family_t::native_project,
        format_family_t::osu_mania, format_family_t::stepmania);
    auto history = document_history_t::from(song);
    REQUIRE(apply_resource_asset_import(history,
        {.source_path = TEST_ROOT "/track.mp3", .role = resource_role_t::bgm,
         .audio_stream = audio_stream_info_t{44'100, 2, 44'100 * 13, true}}));
    REQUIRE(history.document.charts.front().measures.size() == 7);
    check_import_extent(history.document.charts.front().measures.front().notes.front().position ==
          song.charts.front().measures.front().notes.front().position);
    check_import_extent(history.undo.size() == 1);
    check_import_extent(validate_document(history.document).empty());
    REQUIRE(undo_document_command(history));
    check_import_extent(history.document.charts.front().measures.size() == 1);
    REQUIRE(redo_document_command(history));
    check_import_extent(history.document.charts.front().measures.size() == 7);
}

TEST_CASE("BGM import preserves already anchored imported chart geometry",
          "[core][resources][audio-extent]") {
    auto song = assignment_song();
    song.charts.front().source_family = format_family_t::osu_mania;
    song.audio_assets.front().stream = {44'100, 2, 44'100, true};
    auto history = document_history_t::from(std::move(song));
    REQUIRE(apply_resource_asset_import(history,
        {.source_path = TEST_ROOT "/track.mp3", .role = resource_role_t::bgm,
         .audio_stream = audio_stream_info_t{44'100, 2, 44'100 * 13, true}}));
    CHECK(history.document.charts.front().measures.size() == 1);
}

namespace {

auto music_resources(const song_document_t& song) -> std::size_t {
    return static_cast<std::size_t>(std::ranges::count_if(song.resources, [](const auto& r) {
        return std::ranges::find(r.roles, resource_role_t::music) != r.roles.end();
    }));
}

} // namespace

TEST_CASE("setting song audio without a music resource imports one Music+BGM resource",
          "[unit][core][resources][song-audio]") {
    auto history = document_history_t::from(assignment_song());
    REQUIRE(apply_primary_music_set(history,
        {.source_path = TEST_ROOT "/song.mp3", .name = "song.mp3",
         .audio_stream = audio_stream_info_t{44'100, 2, 44'100 * 3, true}}));
    CHECK(music_resources(history.document) == 1);
    const auto& added = history.document.resources.back();
    CHECK(std::ranges::find(added.roles, resource_role_t::bgm) != added.roles.end());
    CHECK(history.document.audio_assets.back().source_path == TEST_ROOT "/song.mp3");
    CHECK(history.undo.size() == 1);
}

TEST_CASE("setting song audio again repoints the music asset instead of adding another",
          "[unit][core][resources][song-audio]") {
    auto song = assignment_song();
    song.charts.front().source_family = format_family_t::native_project;
    song.resources.front().roles.push_back(resource_role_t::music);
    auto history = document_history_t::from(song);
    const auto assets = history.document.audio_assets.size();
    const auto resources = history.document.resources.size();
    REQUIRE(apply_primary_music_set(history,
        {.source_path = TEST_ROOT "/replacement.mp3", .name = "replacement.mp3",
         .audio_stream = audio_stream_info_t{44'100, 2, 44'100 * 13, true}}));
    CHECK(history.document.audio_assets.size() == assets);
    CHECK(history.document.resources.size() == resources);
    CHECK(music_resources(history.document) == 1);
    const auto& music = history.document.resources.front();
    const auto asset = std::ranges::find(history.document.audio_assets, music.asset,
                                         &audio_asset_t::id);
    REQUIRE(asset != history.document.audio_assets.end());
    CHECK(asset->source_path == TEST_ROOT "/replacement.mp3");
    CHECK(asset->stream.frame_count == 44'100U * 13U);
    CHECK(music.name == "replacement.mp3");
    CHECK(history.document.charts.front().measures.size() == 7);
    CHECK(validate_document(history.document).empty());

    CHECK_FALSE(apply_primary_music_set(history,
        {.source_path = TEST_ROOT "/replacement.mp3",
         .audio_stream = audio_stream_info_t{44'100, 2, 44'100 * 13, true}}));
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(std::ranges::find(history.document.audio_assets, music.asset, &audio_asset_t::id)
              ->source_path == "one.wav");
}

TEST_CASE("setting song audio rejects missing stream geometry",
          "[unit][core][resources][song-audio]") {
    auto history = document_history_t::from(assignment_song());
    CHECK(has_code(apply_primary_music_set(history, {.source_path = TEST_ROOT "/song.mp3"}),
                   diagnostic_code_t::invalid_id));
    CHECK(history.undo.empty());
}

TEST_CASE("resource import rejects path and decoded-type errors without partial assets",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    CHECK(has_code(apply_resource_asset_import(history,
                                               {.source_path = "relative.png",
                                                .role = resource_role_t::bga,
                                                .image_geometry = std::pair{640U, 480U}}),
                   diagnostic_code_t::invalid_id));
    CHECK(has_code(
        apply_resource_asset_import(history,
                                    {.source_path = TEST_ROOT "/new.png",
                                     .role = resource_role_t::bga,
                                     .audio_stream = audio_stream_info_t{48'000, 2, 100, true}}),
        diagnostic_code_t::unsupported_feature));
    CHECK(history.document.visual_assets.size() == 2);
    CHECK(history.document.resources.size() == 5);
    CHECK(history.undo.empty());
}

TEST_CASE("copied resource import binds a reserved project path in one undo command",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto reserved = next_resource_asset_id(history.document);
    REQUIRE(reserved);
    const auto relative =
        std::filesystem::path{"assets"} / (std::to_string(reserved->value) + "-new-audio.wav");
    const import_resource_asset_action_t action{.source_path = TEST_ROOT "/new-audio.wav",
                                                .copied_project_relative_path = relative,
                                                .expected_new_asset_id = *reserved,
                                                .role = resource_role_t::bgm,
                                                .name = "Copied audio",
                                                .audio_stream =
                                                    audio_stream_info_t{48'000, 2, 48'000, true}};
    const auto imported = apply_resource_asset_import(history, action);
    REQUIRE(imported);
    CHECK(history.document.audio_assets.back().id == *reserved);
    CHECK(history.document.audio_assets.back().source_path == relative);
    CHECK(history.document.resources.back().asset == *reserved);
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.audio_assets.size() == 3);
    CHECK(history.document.resources.size() == 5);
    REQUIRE(redo_document_command(history));
    CHECK(history.document.audio_assets.back().source_path == relative);

    auto invalid = action;
    invalid.copied_project_relative_path = "assets/../outside.wav";
    CHECK(has_code(apply_resource_asset_import(history, invalid),
                   diagnostic_code_t::invalid_id));
    invalid = action;
    invalid.expected_new_asset_id = asset_id_t{reserved->value + 8};
    CHECK(has_code(apply_resource_asset_import(history, invalid),
                   diagnostic_code_t::invalid_id));
}

TEST_CASE("export-staged import reserves a new asset while retaining its external source",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto reserved = next_resource_asset_id(history.document);
    REQUIRE(reserved);
    const import_resource_asset_action_t action{.source_path = TEST_ROOT "/export-audio.ogg",
                                                .expected_new_asset_id = *reserved,
                                                .role = resource_role_t::bgm,
                                                .audio_stream =
                                                    audio_stream_info_t{44'100, 2, 22'050, true}};
    REQUIRE(apply_resource_asset_import(history, action));
    CHECK(history.document.audio_assets.back().id == *reserved);
    CHECK(history.document.audio_assets.back().source_path == action.source_path);
    CHECK(history.undo.size() == 1);
    CHECK(has_code(apply_resource_asset_import(history, action),
                   diagnostic_code_t::invalid_id));
}

TEST_CASE("visual resource import records decoded geometry and BMP identity",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto imported = apply_resource_asset_import(
        history,
        {.source_path = TEST_ROOT "/new-background.png",
         .role = resource_role_t::bga,
         .allocate_bms_identifier = true,
         .image_geometry = std::pair{640U, 480U}});
    REQUIRE(imported);
    REQUIRE(history.document.visual_assets.size() == 3);
    REQUIRE(history.document.resources.size() == 6);
    const auto& asset = history.document.visual_assets.back();
    CHECK(asset.kind == asset_kind_t::image);
    CHECK(asset.width == 640);
    CHECK(asset.height == 480);
    CHECK(history.document.resources.back().asset == asset.id);
    CHECK(history.document.resources.back().target_identities.front().namespace_name == "BMP");
    REQUIRE(undo_document_command(history));
    CHECK(history.document.visual_assets.size() == 2);
}

TEST_CASE("resource asset relink preserves IDs and rejects escaping relative paths",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto relinked = apply_resource_asset_relink(
        history, {.asset = asset_id_t{1},
                     .source_path = "assets/drums/one.wav"});
    REQUIRE(relinked);
    CHECK(history.document.audio_assets.front().source_path ==
          std::filesystem::path{"assets/drums/one.wav"});
    CHECK(history.document.resources.front().asset == asset_id_t{1});
    CHECK(history.document.charts.front().measures.front().notes.front().sound ==
          resource_id_t{1});
    CHECK(has_code(apply_resource_asset_relink(
                       history, {.asset = asset_id_t{1},
                                    .source_path = "../outside.wav"}),
                   diagnostic_code_t::invalid_id));
    const auto no_op = apply_resource_asset_relink(
        history, {.asset = asset_id_t{1},
                     .source_path = "assets/drums/one.wav"});
    CHECK_FALSE(no_op);
    CHECK(no_op.diagnostics.empty());
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.audio_assets.front().source_path ==
          std::filesystem::path{"one.wav"});

    const auto visual = apply_resource_asset_relink(
        history,
        {.asset = asset_id_t{4}, .source_path = "assets/background.png"});
    REQUIRE(visual);
    CHECK(history.document.visual_assets.front().source_path ==
          std::filesystem::path{"assets/background.png"});
}
