#include <wormedit/core/command.h>
#include <wormedit/core/sound_cuts.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <source_location>
#include <string>
#include <vector>

using namespace wormedit;

namespace {
using cuts_t = std::vector<std::uint64_t>;

void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}

auto stem_song() -> song_document_t {
    return {.id = song_id_t{1},
            .audio_assets = {{.id = asset_id_t{1}, .source_path = "stem.wav"}},
            .resources = {{.id = resource_id_t{1}, .name = "stem", .asset = asset_id_t{1},
                           .roles = {resource_role_t::sample}}}};
}
} // namespace

TEST_CASE("Cuts on a sound are kept in order and undo as one step", "[unit][core][sound-cuts]") {
    auto history = document_history_t::from(stem_song());
    const auto stored = [&] { return history.document.resources.front().cut_frames; };
    check(static_cast<bool>(apply_sound_cuts(history, {.sound = resource_id_t{1}, .cut_frames = {900, 0, 300, 900}})));
    check(stored() == cuts_t{300, 900});
    // The same cuts again change nothing and leave no Undo step.
    check(!apply_sound_cuts(history, {.sound = resource_id_t{1}, .cut_frames = {900, 300}}).applied);
    check(static_cast<bool>(apply_sound_cuts(history, {.sound = resource_id_t{1}, .cut_frames = {}})));
    check(stored().empty());
    check(static_cast<bool>(undo_document_command(history)));
    check(stored() == cuts_t{300, 900});
    check(static_cast<bool>(undo_document_command(history)));
    check(stored().empty());
}

TEST_CASE("Cuts are refused on an unknown sound or in excess", "[unit][core][sound-cuts]") {
    auto history = document_history_t::from(stem_song());
    CHECK_FALSE(apply_sound_cuts(history, {.sound = resource_id_t{9}, .cut_frames = {300}}).diagnostics.empty());
    cuts_t many(maximum_sound_cuts + 1);
    for (std::size_t index = 0; index < many.size(); ++index) many[index] = index + 1;
    CHECK_FALSE(apply_sound_cuts(history, {.sound = resource_id_t{1}, .cut_frames = many}).applied);
}

TEST_CASE("Moving where a sound's slices start drops the cuts in front of it", "[unit][core][sound-cuts]") {
    auto history = document_history_t::from(stem_song());
    const auto& resources = history.document.resources;
    const auto edit = [&](cuts_t cuts, std::optional<std::uint64_t> start) {
        return apply_sound_cuts(history, {.sound = resource_id_t{1}, .cut_frames = std::move(cuts), .start_frame = start}).applied;
    };
    check(edit({300, 900}, 300));
    check(resources.front().start_frame == 300 && resources.front().cut_frames == cuts_t{900});
    // Cuts alone leave the start in place.
    check(edit({}, std::nullopt));
    check(resources.front().start_frame == 300);
    check(!edit({}, 300));

    const auto written = write_native_project(history.document);
    REQUIRE(written.value);
    const auto parsed = parse_native_project(*written.value);
    REQUIRE(parsed.value);
    check(parsed.value->resources == history.document.resources);
    check(undo_document_command(history) && undo_document_command(history) && resources.front().start_frame == 0);

    auto song = stem_song();
    song.resources.front().start_frame = 300;
    song.resources.front().cut_frames = {300};
    check(!validate_document(song).empty());
}

TEST_CASE("Projects save the cuts of a sound and nothing for an uncut one", "[unit][core][sound-cuts][native-project]") {
    auto song = stem_song();
    const auto uncut = write_native_project(song);
    REQUIRE(uncut.value);
    CHECK(uncut.value->find("\"cuts\"") == std::string::npos);
    song.resources.front().cut_frames = {300, 900};
    const auto written = write_native_project(song);
    REQUIRE(written.value);
    const auto parsed = parse_native_project(*written.value);
    REQUIRE(parsed.value);
    CHECK(parsed.value->resources == song.resources);

    song.resources.front().cut_frames = {900, 300};
    CHECK_FALSE(validate_document(song).empty());
}
