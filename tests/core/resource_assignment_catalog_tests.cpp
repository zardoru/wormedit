#include "resource_assignment_scenarios.h"
#include <wormedit/core/resource_assignment.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::resource_assignment_fixture;

TEST_CASE("resource creation assigns stable IDs and independent BMS namespaces",
          "[unit][core][resources]") {
    auto song = assignment_song();
    song.resources.front().target_identities = {
        {.family = format_family_t::bms, .identifier = "01", .namespace_name = "WAV"}};
    song.resources[1].target_identities = {
        {.family = format_family_t::bms, .identifier = "02", .namespace_name = "WAV"}};
    auto history = document_history_t::from(std::move(song));
    const auto created = apply_resource_creation(
        history, {.asset = asset_id_t{2}, .role = resource_role_t::sample,
                     .name = "New sample", .allocate_bms_identifier = true});
    REQUIRE(created);
    REQUIRE(history.document.resources.size() == 6);
    const auto& sample = history.document.resources.back();
    CHECK(sample.id == resource_id_t{6});
    CHECK(sample.asset == asset_id_t{2});
    CHECK(sample.target_identities.front().identifier == "03");
    CHECK(sample.target_identities.front().namespace_name == "WAV");
    const auto visual = apply_resource_creation(
        history, {.asset = asset_id_t{4}, .role = resource_role_t::bga,
                     .allocate_bms_identifier = true});
    REQUIRE(visual);
    CHECK(history.document.resources.back().id == resource_id_t{7});
    CHECK(history.document.resources.back().name == "one.png");
    CHECK(history.document.resources.back().target_identities.front().identifier == "01");
    CHECK(history.document.resources.back().target_identities.front().namespace_name == "BMP");
    REQUIRE(undo_document_command(history));
    CHECK(history.document.resources.size() == 6);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.resources.size() == 5);
}

TEST_CASE("resource creation rejects wrong asset types atomically",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    CHECK(has_code(apply_resource_creation(
                       history, {.asset = asset_id_t{4}, .role = resource_role_t::sample}),
                   diagnostic_code_t::dangling_asset));
    CHECK(has_code(apply_resource_creation(
                       history, {.asset = asset_id_t{1}, .role = resource_role_t::bga}),
                   diagnostic_code_t::dangling_asset));
    CHECK(has_code(apply_resource_creation(
                       history, {.asset = asset_id_t{1}, .role = resource_role_t::music}),
                   diagnostic_code_t::unsupported_feature));
    CHECK(history.document.resources.size() == 5);
    CHECK(history.undo.empty());
}

TEST_CASE("sound metadata sets kind and normalized tags in one undoable step",
          "[unit][core][resources][sounds]") {
    auto history = document_history_t::from(assignment_song());
    const auto result = apply_resource_sound_metadata(
        history,
        {.resource = resource_id_t{1},
         .kind = sound_kind_t::stem,
         .tags = {"  Drums ", "drums", "VOX", "vox lead"}});
    REQUIRE(result);
    const auto& resource = history.document.resources.front();
    CHECK(resource.sound_kind == sound_kind_t::stem);
    CHECK(resource.tags == std::vector<std::string>{"Drums", "VOX", "vox lead"});
    REQUIRE(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.resources.front().sound_kind == sound_kind_t::unspecified);
    CHECK(history.document.resources.front().tags.empty());
}

TEST_CASE("sound metadata rejects invalid input without changing the document",
          "[unit][core][resources][sounds]") {
    auto history = document_history_t::from(assignment_song());
    const auto revision = history.document.revision;
    const auto rejected = [&](set_resource_sound_metadata_action_t action) {
        const auto result = apply_resource_sound_metadata(history, action);
        CHECK_FALSE(result);
        CHECK(history.document.revision == revision);
        CHECK(history.undo.empty());
    };
    rejected({.resource = resource_id_t{1}, .tags = {"   "}});
    rejected({.resource = resource_id_t{1}, .tags = {std::string(65, 'a')}});
    rejected({.resource = resource_id_t{1}, .tags = {"bad\ntag"}});
    rejected({.resource = resource_id_t{1}, .tags = {"\xc0\x80"}});
    rejected({.resource = resource_id_t{1}, .name = "\xc0\x80"});
    rejected({.resource = resource_id_t{99}, .tags = {"x"}});
    rejected({.resource = resource_id_t{1}, .kind = static_cast<sound_kind_t>(9)});
    set_resource_sound_metadata_action_t too_many{.resource = resource_id_t{1}};
    for (int index = 0; index < 33; ++index) too_many.tags.push_back("tag" + std::to_string(index));
    rejected(too_many);
}

TEST_CASE("sound metadata that changes nothing creates no history entry",
          "[unit][core][resources][sounds]") {
    auto history = document_history_t::from(assignment_song());
    const auto result = apply_resource_sound_metadata(history, {.resource = resource_id_t{1}});
    CHECK_FALSE(result);
    CHECK(result.diagnostics.empty());
    CHECK(history.undo.empty());
    CHECK(history.document.revision == 4);
}

TEST_CASE("unused resource deletion leaves its asset intact",
          "[unit][core][resources][delete]") {
    auto history = document_history_t::from(assignment_song());
    const auto deleted = apply_resource_deletion(history, resource_id_t{4});
    REQUIRE(deleted);
    CHECK(history.document.resources.size() == 4);
    CHECK((history.document.visual_assets.size() == 2 &&
          history.document.visual_assets.back().source_path == "two.png" &&
          history.document.visual_assets.back().id == asset_id_t{5}));
}

TEST_CASE("undo restores a deleted resource without renumbering BMS identities",
          "[unit][core][resources][delete]") {
    auto song = assignment_song();
    song.resources[2].target_identities = {
        {.family = format_family_t::bms, .identifier = "03", .namespace_name = "BMP"}};
    song.resources[3].target_identities = {
        {.family = format_family_t::bms, .identifier = "04", .namespace_name = "BMP"}};
    auto history = document_history_t::from(std::move(song));
    REQUIRE(apply_resource_deletion(history, resource_id_t{4}));
    REQUIRE(undo_document_command(history));
    CHECK((history.document.resources.size() == 5 &&
          history.document.resources[2].id == resource_id_t{3} &&
          history.document.resources[2].target_identities.front().identifier == "03" &&
          history.document.resources[3].id == resource_id_t{4} &&
          history.document.resources[3].target_identities.front().identifier == "04" &&
          history.document.visual_assets.back().source_path == "two.png"));
}

TEST_CASE("resource deletion counts direct and retained sound references across charts",
          "[unit][core][resources][delete]") {
    auto history = document_history_t::from(deletion_reference_song());
    const auto note_and_bgm = apply_resource_deletion(history, resource_id_t{1});
    CHECK_FALSE(note_and_bgm);
    REQUIRE(note_and_bgm.diagnostics.size() == 1);
    CHECK(note_and_bgm.diagnostics.front().message ==
          "resource is still referenced by 4 stored event(s)");
    CHECK(history.document.revision == 4);
    CHECK(history.undo.empty());
}

TEST_CASE("resource deletion counts BGA references across charts",
          "[unit][core][resources][delete]") {
    auto history = document_history_t::from(deletion_reference_song());
    const auto bga = apply_resource_deletion(history, resource_id_t{3});
    CHECK_FALSE(bga);
    REQUIRE(bga.diagnostics.size() == 1);
    CHECK(bga.diagnostics.front().message == "resource is still referenced by 3 stored event(s)");
}

TEST_CASE("retained channel references conservatively protect resource aliases",
          "[unit][core][resources][delete]") {
    auto song = deletion_reference_song();
    song.charts.front().measures.front().notes.front().sound_channel_event.reset();
    song.resources.push_back({.id = resource_id_t{6}, .name = "Alias",
                              .asset = asset_id_t{1}, .roles = {resource_role_t::sample}});
    auto history = document_history_t::from(std::move(song));
    const auto rejected = apply_resource_deletion(history, resource_id_t{6});
    CHECK_FALSE(rejected);
    REQUIRE(rejected.diagnostics.size() == 1);
    CHECK(rejected.diagnostics.front().message ==
          "resource is still referenced by 1 stored event(s)");
    CHECK(history.document.resources.size() == 6);
    CHECK(history.document.audio_assets.front().id == asset_id_t{1});
    CHECK(history.undo.empty());
}

TEST_CASE("resource deletion rejects missing IDs atomically",
          "[unit][core][resources][delete]") {
    auto history = document_history_t::from(assignment_song());
    const auto unknown = apply_resource_deletion(history, resource_id_t{99});
    CHECK_FALSE(unknown);
    CHECK(unknown.diagnostics.front().message ==
          "resource deletion refers to an unknown catalog resource");
    CHECK(history.document.revision == 4);
    CHECK(history.undo.empty());
}

TEST_CASE("resource deletion rejects the reserved zero ID atomically",
          "[unit][core][resources][delete]") {
    auto history = document_history_t::from(assignment_song());
    const auto zero = apply_resource_deletion(history, resource_id_t{});
    CHECK_FALSE(zero);
    CHECK(zero.diagnostics.front().message ==
          "resource deletion refers to an unknown catalog resource");
    CHECK(history.document.revision == 4);
    CHECK(history.document.resources.size() == 5);
    CHECK(history.undo.empty());
}

TEST_CASE("resource deletion preserves remaining BMS IDs before undo",
          "[unit][core][resources][delete]") {
    auto song = assignment_song();
    song.resources[0].target_identities = {
        {.family = format_family_t::bms, .identifier = "01", .namespace_name = "WAV"}};
    song.resources[1].target_identities = {
        {.family = format_family_t::bms, .identifier = "02", .namespace_name = "WAV"}};
    auto history = document_history_t::from(std::move(song));
    REQUIRE(apply_resource_deletion(history, resource_id_t{2}));
    CHECK(history.document.resources.front().id == resource_id_t{1});
    CHECK(history.document.resources.front().target_identities.front().identifier == "01");
    CHECK(history.document.audio_assets.size() == 3);
    CHECK(history.document.audio_assets[1].source_path == "two.wav");
}

TEST_CASE("batch resource deletion removes unused sounds in one undo step",
          "[unit][core][resources][delete]") {
    auto history = document_history_t::from(layered_sound_song());
    REQUIRE(apply_sound_layer_defaults(history, {.chart = chart_id_t{2},
                                                 .resources = {resource_id_t{2}, resource_id_t{5}},
                                                 .layers = {layer_id_t{7}}}));
    const auto doomed = std::vector<resource_id_t>{resource_id_t{2}, resource_id_t{5}};
    const auto deleted = apply_resource_deletions(history, doomed);
    REQUIRE(deleted);
    CHECK(history.document.resources.size() == 3);
    CHECK(history.document.charts.front().sound_layer_defaults.empty());
    CHECK(history.undo.size() == 2);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.resources.size() == 5);
    CHECK(history.document.charts.front().sound_layer_defaults.size() == 2);
}

TEST_CASE("batch resource deletion is all-or-nothing and names the referenced sound",
          "[unit][core][resources][delete]") {
    auto song = assignment_song();
    song.resources[0].name = "kick";
    auto history = document_history_t::from(std::move(song));
    // Resource 1 is used by a note and a BGM event; resource 2 is free.
    const auto mixed = std::vector<resource_id_t>{resource_id_t{2}, resource_id_t{1}};
    const auto rejected = apply_resource_deletions(history, mixed);
    CHECK_FALSE(rejected);
    REQUIRE_FALSE(rejected.diagnostics.empty());
    CHECK(rejected.diagnostics.front().message.find("kick") != std::string::npos);
    CHECK(history.document.resources.size() == 5);
    CHECK(history.undo.empty());

    const auto repeated = std::vector<resource_id_t>{resource_id_t{2}, resource_id_t{2}};
    CHECK(has_code(apply_resource_deletions(history, repeated), diagnostic_code_t::invalid_id));
    CHECK(has_code(apply_resource_deletions(history, {}), diagnostic_code_t::invalid_resolution));
    CHECK(history.document.resources.size() == 5);
}

namespace {

void check_sound_workflow(bool value) { CHECK(value); }

void require_sound_workflow(bool value) { REQUIRE(value); }

} // namespace

TEST_CASE("Shared resource usage matches protected deletion across charts and retained aliases",
          "[core][resources][sound-workflow]") {
    auto song = deletion_reference_song();
    song.resources.push_back({.id = resource_id_t{6}, .name = "Alias",
                              .asset = asset_id_t{1}, .roles = {resource_role_t::sample}});
    const auto counts = count_resource_references(song);
    for (const auto [id, expected] : std::array<std::pair<std::uint64_t, std::uint64_t>, 3>{{{1, 4}, {3, 3}, {6, 1}}}) {
        const auto found = counts.find(id);
        require_sound_workflow(found != counts.end());
        check_sound_workflow(found->second == expected);
        auto history = document_history_t::from(song);
        const auto result = apply_resource_deletion(history, resource_id_t{id});
        require_sound_workflow(!result.diagnostics.empty());
        check_sound_workflow(result.diagnostics.front().message ==
            "resource is still referenced by " + std::to_string(expected) + " stored event(s)");
        check_sound_workflow(history.undo.empty());
    }
    check_sound_workflow(!counts.contains(2));
}

TEST_CASE("Sound name and kind edit atomically preserve supplied tags and undo once",
          "[core][resources][sound-workflow]") {
    auto song = assignment_song();
    song.resources[0].name = "Old";
    song.resources[0].tags = {"Keep"};
    auto history = document_history_t::from(song);
    const set_resource_sound_metadata_action_t action{.resource = resource_id_t{1},
        .kind = sound_kind_t::sample, .tags = {"Keep"}, .name = "  新 kick  "};
    require_sound_workflow(static_cast<bool>(apply_resource_sound_metadata(history, action)));
    check_sound_workflow(history.document.resources[0].name == "新 kick");
    check_sound_workflow(history.document.resources[0].sound_kind == sound_kind_t::sample);
    check_sound_workflow(history.document.resources[0].tags == std::vector<std::string>{"Keep"});
    check_sound_workflow(history.undo.size() == 1);
    const auto no_op = apply_resource_sound_metadata(history, action);
    check_sound_workflow(!no_op.applied && no_op.diagnostics.empty());
    check_sound_workflow(history.undo.size() == 1);
    require_sound_workflow(static_cast<bool>(undo_document_command(history)));
    check_sound_workflow(history.document.resources[0].name == "Old");
    check_sound_workflow(history.document.resources[0].sound_kind == sound_kind_t::unspecified);
    check_sound_workflow(history.document.resources[0].tags == std::vector<std::string>{"Keep"});
}

TEST_CASE("Invalid sound names reject every field without history",
          "[core][resources][sound-workflow]") {
    for (const auto& name : {std::string{}, std::string{" \t "}, std::string{"bad\nname"}, std::string(257, 'x')}) {
        auto history = document_history_t::from(assignment_song());
        const auto result = apply_resource_sound_metadata(history,
            {.resource = resource_id_t{1}, .kind = sound_kind_t::stem, .tags = {"New"}, .name = name});
        check_sound_workflow(!result.applied && !result.diagnostics.empty());
        check_sound_workflow(history.document.resources[0].name.empty());
        check_sound_workflow(history.document.resources[0].sound_kind == sound_kind_t::unspecified);
        check_sound_workflow(history.document.resources[0].tags.empty());
        check_sound_workflow(history.document.revision == 4 && history.undo.empty());
    }
}

TEST_CASE("resource creation rejects malformed UTF-8 names atomically", "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto result = apply_resource_creation(history,
        {.asset = asset_id_t{1}, .role = resource_role_t::sample, .name = "\xc0\x80"});
    CHECK_FALSE(result);
    CHECK(history.document.revision == 4);
    CHECK(history.undo.empty());
}

TEST_CASE("resource creation preserves exhausted-ID feedback without publication",
          "[core][resources][id-ceiling]") {
    auto song = assignment_song();
    song.resources.back().id = resource_id_t{std::numeric_limits<std::uint64_t>::max()};
    auto history = document_history_t::from(std::move(song));
    const auto before = write_native_project(history.document).value;
    REQUIRE(before.has_value());
    const auto result = apply_resource_creation(history,
        {.asset = asset_id_t{1}, .role = resource_role_t::sample, .name = "New resource"});
    REQUIRE(result.diagnostics.size() == 1);
    CHECK((!result.applied && result.diagnostics.front().code == diagnostic_code_t::invalid_id &&
           result.diagnostics.front().message == "resource ID space is exhausted"));
    CHECK((history.undo.empty() && history.document.revision == 4 &&
           write_native_project(history.document).value == before));
}

TEST_CASE("resource asset allocation applies one cap to all three catalogs",
          "[core][resources][id-ceiling]") {
    // The fixed production cap requires 100,000 declarations; invalid duplicate
    // zero IDs are sufficient because this query counts declarations, not validation.
    song_document_t song;
    song.midi_assets.resize(99'998);
    song.audio_assets.push_back({.id = asset_id_t{11}});
    CHECK(next_resource_asset_id(song) == asset_id_t{12});
    song.visual_assets.push_back({.id = asset_id_t{17}});
    CHECK_FALSE(next_resource_asset_id(song));
}
