#include "bmson_sound_channel_editor_fixture.h"
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/formats/bmson.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace wormedit::bmson_sound_channel_test;

namespace {

auto packed_song() -> wormedit::song_document_t {
    auto song = fixture();
    for (auto& resource : song.resources) resource.missing = false;
    auto& chart = song.charts.front();
    const auto lane_id = wormedit::object_id_t{900'001};
    chart.bgm_source_lanes.push_back({.id = lane_id, .name = "Packed lane"});
    auto asset = song.audio_assets.front();
    asset.id = wormedit::asset_id_t{900'002};
    asset.stream = {48'000, 2, 144'000, true};
    song.audio_assets.push_back(asset);
    auto resource = song.resources.front();
    resource.id = wormedit::resource_id_t{900'003};
    resource.name = "packed.wav";
    resource.asset = asset.id;
    resource.roles = {wormedit::resource_role_t::sample};
    resource.target_identities.clear();
    resource.sound_kind = wormedit::sound_kind_t::keysound;
    resource.missing = false;
    song.resources.push_back(std::move(resource));
    return song;
}

auto packed_insert_matches(wormedit::song_document_t song, std::uint64_t row,
                           std::size_t expected_channels) -> bool {
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto chart_id = history.document.charts.front().id;
    const auto lane = history.document.charts.front().bgm_source_lanes.back().id;
    const auto resource = history.document.resources.back().id;
    const auto position = first_measure_position(history.document, row);
    const auto result = wormedit::insert_bmson_packed_one_shot(
        history, chart_id, lane, resource, position);
    require_t463_applied(result);
    if (!result || history.document.charts.front().sound_channels.size() != expected_channels)
        return false;
    const auto& changed = history.document.charts.front();
    const auto& source = changed.sound_channels.back().events.back();
    const auto linked = std::ranges::any_of(changed.measures, [&](const auto& measure) {
        return std::ranges::any_of(measure.bgm_events, [&](const auto& bgm) {
            return bgm.sound_channel_event == source.id && bgm.source_lane == lane &&
                   bgm.sound == resource;
        });
    });
    return !source.playable && !source.continuation && linked &&
           wormedit::validate_document(history.document).empty();
}

auto packed_reuse_preserves_clip(wormedit::song_document_t song) -> bool {
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto chart_id = history.document.charts.front().id;
    const auto lane = history.document.charts.front().bgm_source_lanes.back().id;
    const auto resource = history.document.resources.back().id;
    const auto count = history.document.charts.front().sound_channels.size();
    const auto first = wormedit::insert_bmson_packed_one_shot(
        history, chart_id, lane, resource,
        first_measure_position(history.document, 90));
    require_t463_applied(first);
    if (!first) return false;
    const auto channel_id = history.document.charts.front().sound_channels.back().id;
    const auto clip = history.document.charts.front().sound_channels.back().source_clip;
    const auto second = wormedit::insert_bmson_packed_one_shot(
        history, chart_id, lane, resource,
        first_measure_position(history.document, 120));
    if (!second) return false;
    const auto& channel = history.document.charts.front().sound_channels.back();
    if (history.document.charts.front().sound_channels.size() != count + 1 ||
        channel.id != channel_id || channel.source_clip.id != clip.id ||
        channel.source_clip.source != clip.source ||
        channel.source_clip.begin_frame != clip.begin_frame ||
        channel.source_clip.end_frame != clip.end_frame ||
        channel.events.size() != 2 || !wormedit::validate_document(history.document).empty())
        return false;
    return wormedit::undo_document_command(history) &&
           history.document.charts.front().sound_channels.back().events.size() == 1;
}

auto packed_rejections_are_atomic() -> bool {
    auto history = wormedit::document_history_t::from(packed_song());
    const auto chart = history.document.charts.front().id;
    const auto lane = history.document.charts.front().bgm_source_lanes.back().id;
    history.document.resources.front().sound_kind = wormedit::sound_kind_t::stem;
    const auto stem_resource = history.document.resources.front().id;
    const auto revision = history.document.revision;
    const auto stem_rejected = wormedit::insert_bmson_packed_one_shot(
        history, chart, lane, stem_resource,
        first_measure_position(history.document, 100));
    if (stem_rejected || history.document.revision != revision ||
        stem_rejected.diagnostics.empty() ||
        stem_rejected.diagnostics.front().message.find("resource") == std::string::npos)
        return false;
    const auto resource = history.document.resources.back().id;
    const auto position = first_measure_position(history.document, 90);
    if (!wormedit::insert_bmson_packed_one_shot(history, chart, lane, resource, position))
        return false;
    const auto changed_revision = history.document.revision;
    const auto collision = wormedit::insert_bmson_packed_one_shot(
        history, chart, lane, resource, position);
    return !collision && !collision.diagnostics.empty() &&
           collision.diagnostics.front().code == wormedit::diagnostic_code_t::collision &&
           history.document.revision == changed_revision && wormedit::undo_document_command(history);
}

} // namespace

TEST_CASE("Packed BMSON one-shot creates, reuses, and atomically links an unstemmed channel",
          "[unit][core][bmson][packed]") {
    expect_bmson_core(packed_insert_matches(packed_song(), 90, 2));
    expect_bmson_core(packed_reuse_preserves_clip(packed_song()));
}

TEST_CASE("Packed BMSON insertion rejects stem resources and collisions without mutation",
          "[unit][core][bmson][packed]") {
    expect_bmson_core(packed_rejections_are_atomic());
}

namespace {

auto total_channel_events(const wormedit::chart_document_t& chart) -> std::size_t {
    std::size_t total{};
    for (const auto& channel : chart.sound_channels) total += channel.events.size();
    return total;
}

auto packed_lane_bgm_count(const wormedit::chart_document_t& chart, wormedit::object_id_t lane)
    -> std::size_t {
    std::size_t total{};
    for (const auto& measure : chart.measures)
        total += static_cast<std::size_t>(std::ranges::count(measure.bgm_events, lane,
                                                             &wormedit::bgm_event_t::source_lane));
    return total;
}

struct packed_stroke_fixture_t {
    wormedit::document_history_t history = wormedit::document_history_t::from(packed_song());
    wormedit::chart_id_t chart = history.document.charts.front().id;
    wormedit::object_id_t lane = history.document.charts.front().bgm_source_lanes.back().id;
    wormedit::resource_id_t resource = history.document.resources.back().id;
    std::vector<wormedit::local_position_t> cells;
    explicit packed_stroke_fixture_t(std::initializer_list<std::uint64_t> rows) {
        for (const auto row : rows) cells.push_back(first_measure_position(history.document, row));
    }
    auto draw(bool erase = false) {
        return wormedit::apply_bmson_packed_stroke(history, chart, lane,
                                                   erase ? std::nullopt : std::optional{resource},
                                                   cells, erase);
    }
};

} // namespace

TEST_CASE("Packed BMSON stroke places three cells in one undo step and exports",
          "[unit][core][bmson][packed-stroke]") {
    packed_stroke_fixture_t f{90, 120, 150, 120};
    const auto channels = f.history.document.charts.front().sound_channels.size();
    const auto events = total_channel_events(f.history.document.charts.front());
    const auto undo = f.history.undo.size();
    REQUIRE(f.draw());
    const auto& chart = f.history.document.charts.front();
    CHECK(f.history.undo.size() == undo + 1);
    CHECK(chart.sound_channels.size() == channels + 1);
    CHECK(total_channel_events(chart) == events + 3);
    CHECK(packed_lane_bgm_count(chart, f.lane) == 3);
    CHECK(wormedit::validate_document(f.history.document).empty());
    const auto written = wormedit::write_bmson(f.history.document);
    INFO((written.diagnostics.empty() ? "no diagnostic" : written.diagnostics.front().message));
    REQUIRE(written.value);
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    REQUIRE(reparsed.value);
    CHECK(total_channel_events(reparsed.value->charts.front()) == total_channel_events(chart));
    REQUIRE(wormedit::undo_document_command(f.history));
    CHECK(f.history.document.charts.front().sound_channels.size() == channels);
    CHECK(total_channel_events(f.history.document.charts.front()) == events);
}

TEST_CASE("Packed BMSON stroke skips rows already showing the sound and reuses the channel",
          "[unit][core][bmson][packed-stroke]") {
    packed_stroke_fixture_t f{90, 120};
    REQUIRE(f.draw());
    const auto revision = f.history.document.revision;
    const auto again = f.draw();
    CHECK_FALSE(again.applied);
    CHECK(again.diagnostics.empty());
    CHECK(f.history.document.revision == revision);
    f.cells = {first_measure_position(f.history.document, 120),
               first_measure_position(f.history.document, 150)};
    const auto channels = f.history.document.charts.front().sound_channels.size();
    REQUIRE(f.draw());
    const auto& chart = f.history.document.charts.front();
    CHECK(chart.sound_channels.size() == channels);
    CHECK(chart.sound_channels.back().events.size() == 3);
    CHECK(packed_lane_bgm_count(chart, f.lane) == 3);
}

TEST_CASE("Packed BMSON right-drag erase removes the column's events in one step",
          "[unit][core][bmson][packed-stroke]") {
    packed_stroke_fixture_t f{90, 120, 150};
    REQUIRE(f.draw());
    const auto undo = f.history.undo.size();
    f.cells = {first_measure_position(f.history.document, 90),
               first_measure_position(f.history.document, 120),
               first_measure_position(f.history.document, 180)};
    REQUIRE(f.draw(true));
    const auto& chart = f.history.document.charts.front();
    CHECK(f.history.undo.size() == undo + 1);
    CHECK(packed_lane_bgm_count(chart, f.lane) == 1);
    CHECK(chart.sound_channels.back().events.size() == 1);
    CHECK(wormedit::validate_document(f.history.document).empty());
    const auto empty = f.draw(true);
    CHECK(empty.diagnostics.empty());
    REQUIRE(wormedit::undo_document_command(f.history));
    CHECK(packed_lane_bgm_count(f.history.document.charts.front(), f.lane) == 3);
}

TEST_CASE("Packed BMSON stroke rejects stem lanes and invalid input atomically",
          "[unit][core][bmson][packed-stroke]") {
    packed_stroke_fixture_t f{90, 120};
    const auto revision = f.history.document.revision;
    const auto stem_lane = f.history.document.charts.front().bgm_source_lanes.front().id;
    REQUIRE(f.history.document.charts.front().bgm_source_lanes.front().stem_channel);
    const auto stem = wormedit::apply_bmson_packed_stroke(f.history, f.chart, stem_lane,
                                                          f.resource, f.cells);
    REQUIRE_FALSE(stem.diagnostics.empty());
    CHECK(stem.diagnostics.front().message.find("stem lanes are not drawable") != std::string::npos);
    CHECK_FALSE(wormedit::apply_bmson_packed_stroke(f.history, f.chart, f.lane,
                                                    wormedit::resource_id_t{1}, f.cells)
                    .diagnostics.empty());
    CHECK_FALSE(wormedit::apply_bmson_packed_stroke(f.history, f.chart, f.lane,
                                                    std::nullopt, f.cells).diagnostics.empty());
    f.history.document.resources.front().sound_kind = wormedit::sound_kind_t::stem;
    CHECK_FALSE(wormedit::apply_bmson_packed_stroke(f.history, f.chart, f.lane,
                                                    f.history.document.resources.front().id,
                                                    f.cells).diagnostics.empty());
    CHECK(f.history.document.revision == revision);
    CHECK(f.history.undo.empty());
    const std::vector<wormedit::local_position_t> capped(50'001, f.cells.front());
    CHECK_FALSE(wormedit::apply_bmson_packed_stroke(f.history, f.chart, f.lane,
                                                    f.resource, capped).diagnostics.empty());
}

TEST_CASE("Packed BMSON single-click channel exports and reparses without duplicate events",
          "[unit][core][bmson][packed][t486]") {
    auto history = wormedit::document_history_t::from(packed_song());
    const auto chart = history.document.charts.front().id;
    const auto lane = history.document.charts.front().bgm_source_lanes.back().id;
    const auto resource = history.document.resources.back().id;
    const auto before = total_channel_events(history.document.charts.front());
    expect_bmson_core(wormedit::insert_bmson_packed_one_shot(history, chart, lane, resource,
        first_measure_position(history.document, 90)));
    const auto written = wormedit::write_bmson(history.document);
    INFO((written.diagnostics.empty() ? "no diagnostic" : written.diagnostics.front().message));
    expect_bmson_core(written.value);
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    expect_bmson_core(reparsed.value);
    CHECK(total_channel_events(reparsed.value->charts.front()) == before + 1);
    CHECK(reparsed.value->charts.front().sound_channels.back().events.front().position.row == 90);
    expect_bmson_core(wormedit::undo_document_command(history));
    CHECK(total_channel_events(history.document.charts.front()) == before);
    expect_bmson_core(wormedit::redo_document_command(history));
    expect_bmson_core(wormedit::write_bmson(history.document).value);
}
