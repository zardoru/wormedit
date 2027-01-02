#include "resource_assignment_scenarios.h"
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::resource_assignment_fixture;

namespace {

void check_bga_stroke(bool condition) { CHECK(condition); }

void require_bga_stroke(bool condition) { REQUIRE(condition); }

auto same_bga_events(std::span<const bga_event_t> left,
                     std::span<const bga_event_t> right) -> bool {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index)
        if (left[index].id != right[index].id || left[index].position != right[index].position ||
            left[index].resource != right[index].resource || left[index].kind != right[index].kind)
            return false;
    return true;
}

} // namespace

TEST_CASE("BGA draw stroke preserves occupied cells and commits deduplicated targets once",
          "[unit][core][resources][bga][stroke]") {
    auto history = document_history_t::from(assignment_song());
    const std::array targets{
        bga_stroke_target_t{{measure_id_t{3}, 360}, visual_event_kind_t::background},
        bga_stroke_target_t{{measure_id_t{3}, 240}, visual_event_kind_t::layer},
        bga_stroke_target_t{{measure_id_t{3}, 240}, visual_event_kind_t::layer},
        bga_stroke_target_t{{measure_id_t{3}, 480}, visual_event_kind_t::layer2},
    };
    const auto applied = apply_bga_stroke(history, chart_id_t{2},
                                          resource_id_t{3}, targets);
    require_bga_stroke(static_cast<bool>(applied));
    check_bga_stroke(history.document.charts.front().bga_events.size() == 3);
    const auto& events = history.document.charts.front().bga_events;
    check_bga_stroke(events.front().id == object_id_t{12} &&
                     events.front().resource == resource_id_t{3} &&
                     events.front().kind == visual_event_kind_t::background);
    check_bga_stroke(events[1].position.row == 240 &&
                     events[1].kind == visual_event_kind_t::layer);
    check_bga_stroke(events[2].position.row == 480 &&
                     events[2].kind == visual_event_kind_t::layer2);
    check_bga_stroke(history.undo.size() == 1);
    require_bga_stroke(undo_document_command(history));
    check_bga_stroke(history.document.charts.front().bga_events.size() == 1);
    check_bga_stroke(history.document.charts.front().bga_events.front().id == object_id_t{12});
}

TEST_CASE("BGA erase stroke removes video base lane without touching other layers",
          "[unit][core][resources][bga][stroke]") {
    auto song = assignment_song();
    song.visual_assets.front().kind = asset_kind_t::video;
    auto& events = song.charts.front().bga_events;
    events.front().kind = visual_event_kind_t::video;
    events.push_back({.id = object_id_t{13}, .position = {measure_id_t{3}, 360},
                      .resource = resource_id_t{4}, .kind = visual_event_kind_t::layer});
    events.push_back({.id = object_id_t{14}, .position = {measure_id_t{3}, 480},
                      .resource = resource_id_t{3}, .kind = visual_event_kind_t::video});
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    const std::array targets{
        bga_stroke_target_t{{measure_id_t{3}, 360}, visual_event_kind_t::background},
    };
    const auto erased = apply_bga_stroke(history, chart_id_t{2},
                                         std::nullopt, targets, true);
    require_bga_stroke(static_cast<bool>(erased));
    const auto& after = history.document.charts.front().bga_events;
    check_bga_stroke(after.size() == 2);
    check_bga_stroke(std::ranges::any_of(after, [](const auto& event) {
        return event.id == object_id_t{13} && event.kind == visual_event_kind_t::layer;
    }));
    check_bga_stroke(std::ranges::any_of(after, [](const auto& event) {
        return event.id == object_id_t{14} && event.position.row == 480;
    }));
    check_bga_stroke(history.undo.size() == 1);
    require_bga_stroke(undo_document_command(history));
    check_bga_stroke(history.document.charts.front().bga_events.size() == 3);
}

TEST_CASE("BGA draw on an occupied cell and erase on an empty cell are no-ops",
          "[unit][core][resources][bga][stroke]") {
    auto history = document_history_t::from(assignment_song());
    const auto revision = history.document.revision;
    const std::array occupied{
        bga_stroke_target_t{{measure_id_t{3}, 360}, visual_event_kind_t::background}};
    const auto draw = apply_bga_stroke(history, chart_id_t{2}, resource_id_t{3}, occupied);
    check_bga_stroke(!draw.applied && draw.diagnostics.empty());
    const std::array empty{
        bga_stroke_target_t{{measure_id_t{3}, 600}, visual_event_kind_t::layer2}};
    const auto erase = apply_bga_stroke(history, chart_id_t{2}, std::nullopt, empty, true);
    check_bga_stroke(!erase.applied && erase.diagnostics.empty());
    check_bga_stroke(history.document.revision == revision && history.undo.empty());
    check_bga_stroke(history.document.charts.front().bga_events.front().id == object_id_t{12});
}

TEST_CASE("BGA strokes reject invalid video and over-cap batches atomically",
          "[unit][core][resources][bga][stroke]") {
    auto history = document_history_t::from(assignment_song());
    const auto original = history.document.charts.front().bga_events;
    const auto revision = history.document.revision;
    const std::array valid_target{
        bga_stroke_target_t{{measure_id_t{3}, 600}, visual_event_kind_t::layer},
    };
    check_bga_stroke(has_code(apply_bga_stroke(history, chart_id_t{2},
        resource_id_t{99}, valid_target), diagnostic_code_t::invalid_id));
    check_bga_stroke(apply_bga_stroke(history, chart_id_t{2}, resource_id_t{3},
        std::span<const bga_stroke_target_t>{}).diagnostics.empty());
    auto video_song = assignment_song();
    video_song.visual_assets.front().kind = asset_kind_t::video;
    auto video_history = document_history_t::from(std::move(video_song));
    const auto video_layer = std::array{
        bga_stroke_target_t{{measure_id_t{3}, 600}, visual_event_kind_t::layer}};
    check_bga_stroke(has_code(apply_bga_stroke(video_history,
        chart_id_t{2}, resource_id_t{3}, video_layer),
        diagnostic_code_t::unsupported_feature));
    const auto storyboard = std::array{
        bga_stroke_target_t{{measure_id_t{3}, 600}, visual_event_kind_t::storyboard}};
    check_bga_stroke(has_code(apply_bga_stroke(history, chart_id_t{2},
        resource_id_t{3}, storyboard), diagnostic_code_t::unsupported_feature));
    const std::array invalid_row{
        bga_stroke_target_t{{measure_id_t{999}, 0}, visual_event_kind_t::background}};
    check_bga_stroke(has_code(apply_bga_stroke(history, chart_id_t{2},
        resource_id_t{3}, invalid_row), diagnostic_code_t::row_out_of_range));
    std::vector<bga_stroke_target_t> capped(50'001,
        bga_stroke_target_t{{measure_id_t{3}, 600}, visual_event_kind_t::background});
    check_bga_stroke(has_code(apply_bga_stroke(history, chart_id_t{2},
        std::nullopt, capped, true), diagnostic_code_t::invalid_resolution));
    check_bga_stroke(history.document.revision == revision && history.undo.empty());
    check_bga_stroke(same_bga_events(history.document.charts.front().bga_events, original));
    check_bga_stroke(video_history.document.revision == revision && video_history.undo.empty());
}

namespace {

auto bgm_stroke_events(const document_history_t& history) -> const std::vector<bgm_event_t>& {
    return history.document.charts.front().measures.front().bgm_events.read();
}

} // namespace

TEST_CASE("BGM draw stroke places deduplicated cells on one lane as one undo step",
          "[unit][core][resources][bgm][stroke]") {
    auto history = document_history_t::from(assignment_song());
    const std::array targets{local_position_t{measure_id_t{3}, 240}, local_position_t{measure_id_t{3}, 360},
                             local_position_t{measure_id_t{3}, 360}, local_position_t{measure_id_t{3}, 480}};
    const auto applied = apply_bgm_stroke(history, chart_id_t{2},
                                          object_id_t{20}, resource_id_t{1}, targets);
    require_bga_stroke(static_cast<bool>(applied));
    const auto& events = bgm_stroke_events(history);
    check_bga_stroke(events.size() == 3);
    check_bga_stroke(events[1].position.row == 360 && events[1].source_lane == object_id_t{20} &&
                     events[1].sound == resource_id_t{1});
    check_bga_stroke(events[2].position.row == 480 && events[2].id.value > events[1].id.value);
    check_bga_stroke(history.undo.size() == 1);
    require_bga_stroke(undo_document_command(history));
    check_bga_stroke(bgm_stroke_events(history).size() == 1);
}

TEST_CASE("BGM draw stroke over only same-sound cells is a no-op and a different sound rejects",
          "[unit][core][resources][bgm][stroke]") {
    auto history = document_history_t::from(assignment_song());
    const auto revision = history.document.revision;
    const std::array same{local_position_t{measure_id_t{3}, 240}};
    const auto draw = apply_bgm_stroke(history, chart_id_t{2}, object_id_t{20},
                                       resource_id_t{1}, same);
    check_bga_stroke(!draw.applied && draw.diagnostics.empty());
    const std::array mixed{local_position_t{measure_id_t{3}, 360},
                           local_position_t{measure_id_t{3}, 240}};
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2}, object_id_t{20},
        resource_id_t{2}, mixed), diagnostic_code_t::collision));
    check_bga_stroke(history.document.revision == revision && history.undo.empty() &&
                     bgm_stroke_events(history).size() == 1);
}

TEST_CASE("BGM erase stroke removes only the pressed lane's events in one step",
          "[unit][core][resources][bgm][stroke]") {
    auto song = assignment_song();
    song.charts.front().bgm_source_lanes.push_back({.id = object_id_t{23}, .name = "BGM 2",
                                                    .source_order = 1});
    song.charts.front().measures.front().bgm_events.push_back(
        {.id = object_id_t{13}, .position = {measure_id_t{3}, 240},
         .source_lane = object_id_t{23}, .sound = resource_id_t{1}});
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    const std::array targets{local_position_t{measure_id_t{3}, 240},
                             local_position_t{measure_id_t{3}, 600}};
    const auto erased = apply_bgm_stroke(history, chart_id_t{2},
                                         object_id_t{20}, std::nullopt, targets, true);
    require_bga_stroke(static_cast<bool>(erased));
    check_bga_stroke(bgm_stroke_events(history).size() == 1 &&
                     bgm_stroke_events(history).front().id == object_id_t{13});
    check_bga_stroke(history.undo.size() == 1);
    const auto empty = apply_bgm_stroke(history, chart_id_t{2},
                                        object_id_t{20}, std::nullopt, targets, true);
    check_bga_stroke(!empty.applied && empty.diagnostics.empty());
}

TEST_CASE("BGM strokes reject invalid input atomically",
          "[unit][core][resources][bgm][stroke]") {
    auto history = document_history_t::from(assignment_song());
    const auto revision = history.document.revision;
    const std::array target{local_position_t{measure_id_t{3}, 600}};
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2}, object_id_t{99},
        resource_id_t{1}, target), diagnostic_code_t::invalid_id));
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2}, object_id_t{20},
        std::nullopt, target), diagnostic_code_t::invalid_id));
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2}, object_id_t{20},
        resource_id_t{3}, target), diagnostic_code_t::unsupported_feature));
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2}, object_id_t{20},
        resource_id_t{5}, target), diagnostic_code_t::dangling_resource));
    const std::array bad_row{local_position_t{measure_id_t{999}, 0}};
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2}, object_id_t{20},
        resource_id_t{1}, bad_row), diagnostic_code_t::row_out_of_range));
    const std::vector<local_position_t> capped(50'001, target.front());
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2}, object_id_t{20},
        std::nullopt, capped, true), diagnostic_code_t::invalid_resolution));
    check_bga_stroke(history.document.revision == revision && history.undo.empty() &&
                     bgm_stroke_events(history).size() == 1);
}

TEST_CASE("BGM draw stroke rejects a sound that cannot get a BMS ID when IDs are exhausted",
          "[unit][core][resources][bgm][stroke]") {
    auto song = assignment_song();
    song.charts.front().source_family = format_family_t::bms;
    constexpr std::string_view digits = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (std::size_t value = 1; value < 36 * 36; ++value)
        song.resources.push_back({.id = resource_id_t{100 + value}, .asset = asset_id_t{1},
            .roles = {resource_role_t::sample},
            .target_identities = {{format_family_t::bms,
                std::string{digits[value / 36], digits[value % 36]}, "WAV"}}});
    auto history = document_history_t::from(std::move(song));
    const std::array target{local_position_t{measure_id_t{3}, 600}};
    check_bga_stroke(has_code(apply_bgm_stroke(history, chart_id_t{2},
        object_id_t{20}, resource_id_t{2}, target), diagnostic_code_t::invalid_id));
    check_bga_stroke(history.undo.empty() && bgm_stroke_events(history).size() == 1);
}

TEST_CASE("BGA stroke reuses a captured transaction and publishes one undo entry",
          "[core][resources][bga][stroke][transaction]") {
    auto history = document_history_t::from(assignment_song());
    const auto stamp = chart_stamp_t::from(history.document, chart_id_t{2});
    auto transaction = document_command_transaction_t(history, stamp, "BGA Draw stroke");
    const std::array targets{bga_stroke_target_t{{measure_id_t{3}, 600}, visual_event_kind_t::layer}};
    const auto result = apply_bga_stroke(transaction, chart_id_t{2}, resource_id_t{3}, targets);
    check_bga_stroke(result.applied);
    check_bga_stroke(history.undo.size() == 1);
    check_bga_stroke(!transaction.is_ready());
    check_bga_stroke(history.document.charts.front().bga_events.size() == 2);
    REQUIRE(undo_document_command(history));
    check_bga_stroke(history.document.charts.front().bga_events.size() == 1);
}

TEST_CASE("rejected BGA stroke closes its supplied transaction and discards a working copy",
          "[core][resources][bga][stroke][transaction]") {
    auto history = document_history_t::from(assignment_song());
    auto transaction = document_command_transaction_t(history);
    const auto original = history.document.metadata.title;
    transaction.document().metadata.title = "Unpublished";
    const std::array targets{bga_stroke_target_t{{measure_id_t{3}, 600}, visual_event_kind_t::layer}};
    const auto rejected = apply_bga_stroke(transaction, chart_id_t{99}, resource_id_t{3}, targets);
    check_bga_stroke(!rejected.applied);
    check_bga_stroke(!rejected.diagnostics.empty());
    check_bga_stroke(!transaction.is_ready());
    check_bga_stroke(!transaction.has_copy());
    check_bga_stroke(!transaction.commit("Must stay closed").applied);
    check_bga_stroke(history.document.metadata.title == original);
    check_bga_stroke(history.undo.empty());
}

namespace {

auto paint_content(song_document_t song) -> std::string {
    song.revision = 1;
    auto encoded = write_native_project(song);
    REQUIRE(encoded.value);
    return *encoded.value;
}

auto paint_song() -> song_document_t {
    auto song = assignment_song();
    auto& notes = song.charts.front().measures.front().notes;
    const auto prototype = notes.front();
    notes.clear();
    for (std::uint64_t i = 0; i < 10; ++i) {
        auto note = prototype;
        note.id = object_id_t{100 + i};
        note.position.row = i * 60;
        notes.push_back(note);
    }
    return song;
}

auto paint_state(const document_history_t& history) -> editor_interaction_state_t {
    constexpr std::array<std::uint64_t, 1> snaps{4};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{2}, lane_id_t{1},
        {measure_id_t{3}, 0}, snaps, 4, 600);
    REQUIRE(setup.state);
    return std::move(*setup.state);
}

void collect_paint_stroke(document_history_t& history, editor_interaction_state_t& state,
                           std::optional<resource_id_t> resource, std::optional<osu_hitsample_t> hitsample) {
    REQUIRE(dispatch_editor_action(history, state, begin_resource_paint_gesture_action_t{
        .resource = resource, .hitsample = hitsample, .note = object_id_t{100}}).accepted);
    for (std::uint64_t id = 100; id < 110; ++id)
        REQUIRE(dispatch_editor_action(history, state,
            update_resource_paint_gesture_action_t{.note = object_id_t{id}}).accepted);
}

auto release_paint_stroke(document_history_t& history, editor_interaction_state_t& state)
    -> editor_interaction_result_t {
    return dispatch_editor_action(history, state, update_resource_paint_gesture_action_t{
        .operation = proposal_operation_t::apply});
}

} // namespace

TEST_CASE("Keysound paint changes ten deduplicated notes and osu metadata in one Undo",
          "[unit][core][resources][resource-paint]") {
    auto history = document_history_t::from(paint_song());
    auto state = paint_state(history);
    const auto original = paint_content(history.document);
    auto expected = history.document;
    const auto sample = osu_hitsample_t{.clap = true, .normal_set = osu_sample_set_t::soft};
    for (auto& note : expected.charts.front().measures.front().notes) { note.sound = resource_id_t{2}; note.osu_hitsample = sample; }
    collect_paint_stroke(history, state, resource_id_t{2}, sample);
    CHECK(paint_content(history.document) == original);
    REQUIRE(release_paint_stroke(history, state).document_changed);
    CHECK(paint_content(history.document) == paint_content(expected));
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(paint_content(history.document) == original);
}

TEST_CASE("Hitsound-only paint clears osu additions while retaining each note's catalog sample",
          "[unit][core][resources][resource-paint]") {
    auto song = paint_song();
    for (auto& note : song.charts.front().measures.front().notes)
        note.osu_hitsample = osu_hitsample_t{.whistle = true, .finish = true};
    auto history = document_history_t::from(song);
    auto state = paint_state(history);
    auto expected = song;
    for (auto& note : expected.charts.front().measures.front().notes) note.osu_hitsample = osu_hitsample_t{};
    collect_paint_stroke(history, state, std::nullopt, osu_hitsample_t{});
    REQUIRE(release_paint_stroke(history, state).document_changed);
    CHECK(paint_content(history.document) == paint_content(expected));
}

TEST_CASE("Keysound paint skips locked notes and preserves unrelated BGM and BGA",
          "[unit][core][resources][resource-paint]") {
    auto song = paint_song();
    song.charts.front().semantic_layers = {{.id = layer_id_t{70}, .name = "Locked", .locked = true}};
    song.charts.front().measures.front().notes.front().semantic_layers = {layer_id_t{70}};
    auto expected = song;
    auto& expected_notes = expected.charts.front().measures.front().notes;
    for (std::size_t i = 1; i < expected_notes.size(); ++i) expected_notes[i].sound = resource_id_t{2};
    auto history = document_history_t::from(song);
    auto state = paint_state(history);
    collect_paint_stroke(history, state, resource_id_t{2}, std::nullopt);
    REQUIRE(release_paint_stroke(history, state).document_changed);
    CHECK(paint_content(history.document) == paint_content(expected));
}

TEST_CASE("A failed catalog reassignment rolls back a combined hitsound paint stroke",
          "[unit][core][resources][resource-paint]") {
    auto song = deletion_reference_song();
    auto history = document_history_t::from(song);
    auto state = paint_state(history);
    REQUIRE(dispatch_editor_action(history, state, begin_resource_paint_gesture_action_t{
        .resource = resource_id_t{2}, .hitsample = osu_hitsample_t{.clap = true}, .note = object_id_t{10}}).accepted);
    const auto result = release_paint_stroke(history, state);
    CHECK_FALSE(result.document_changed);
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(result.diagnostics.front().code == diagnostic_code_t::unsupported_feature);
    CHECK(paint_content(history.document) == paint_content(song));
    CHECK(history.undo.empty());
}

TEST_CASE("A missing armed sample rejects hitsound painting without dropping the sample request",
          "[unit][core][resources][resource-paint]") {
    auto history = document_history_t::from(paint_song());
    auto state = paint_state(history);
    const auto before = paint_content(history.document);
    const auto result = dispatch_editor_action(history, state, begin_resource_paint_gesture_action_t{
        .resource = resource_id_t{5}, .hitsample = osu_hitsample_t{.clap = true}, .note = object_id_t{100}});
    CHECK_FALSE(result.accepted);
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(result.diagnostics.front().code == diagnostic_code_t::dangling_resource);
    CHECK(paint_content(history.document) == before);
}
