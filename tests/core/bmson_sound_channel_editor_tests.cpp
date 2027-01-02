#include "bmson_sound_channel_editor_fixture.h"
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/editor_scene.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/sound_slice.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

using namespace wormedit::bmson_sound_channel_test;

TEST_CASE("BMSON marker moves translate linked hold ends across measures",
          "[unit][core][bmson][marker][hold]") {
    auto song = fixture();
    auto& chart = song.charts.front();
    expect_bmson_core(chart.measures.size() >= 2);
    auto measure = std::ranges::find_if(chart.measures,
        [](const auto& item) { return !item.bgm_events.empty(); });
    expect_bmson_core(measure != chart.measures.end());
    const auto original = measure->bgm_events.front();
    expect_bmson_core(original.sound_channel_event);
    const auto measure_offset = static_cast<std::size_t>(measure - chart.measures.begin());
    expect_bmson_core(measure_offset + 1 < chart.measures.size());
    auto channel = std::ranges::find_if(chart.sound_channels, [&](const auto& item) {
        return std::ranges::any_of(item.events,
            [&](const auto& source) { return source.id == *original.sound_channel_event; });
    });
    expect_bmson_core(channel != chart.sound_channels.end());
    auto source = std::ranges::find(channel->events, *original.sound_channel_event,
                                     &wormedit::sound_channel_event_t::id);
    expect_bmson_core(source != channel->events.end());
    const auto original_end = wormedit::local_position_t{
        original.position.measure, original.position.row + 120};
    measure->bgm_events.front().end = original_end;
    source->end = original_end;
    const auto channel_id = channel->id;
    const auto chart_id = chart.id;
    const auto next_measure = chart.measures[measure_offset + 1].id;
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto destination = wormedit::local_position_t{next_measure, 120};
    expect_bmson_core(wormedit::move_bmson_bgm_marker(history, chart_id,
                                            original.id, destination));
    const auto& moved_chart = history.document.charts.front();
    const auto moved_marker_measure = std::ranges::find_if(moved_chart.measures,
        [&](const auto& item) {
            return std::ranges::any_of(item.bgm_events,
                [&](const auto& value) { return value.id == original.id; });
        });
    expect_bmson_core(moved_marker_measure != moved_chart.measures.end());
    const auto moved = std::ranges::find(moved_marker_measure->bgm_events, original.id,
                                          &wormedit::bgm_event_t::id);
    expect_bmson_core(moved != moved_marker_measure->bgm_events.end());
    expect_bmson_core(moved->position == destination);
    expect_bmson_core(moved->end == (wormedit::local_position_t{next_measure, 240}));
    const auto translated_end = moved->end;
    const auto moved_channel = std::ranges::find_if(moved_chart.sound_channels,
        [&](const auto& item) { return item.id == channel_id; });
    expect_bmson_core(moved_channel != moved_chart.sound_channels.end());
    const auto moved_source = std::ranges::find(moved_channel->events,
        *original.sound_channel_event, &wormedit::sound_channel_event_t::id);
    expect_bmson_core(moved_source != moved_channel->events.end());
    expect_bmson_core(moved_source->position == destination);
    expect_bmson_core(moved_source->end == moved->end);
    const auto moved_revision = history.document.revision;
    const auto tail_overflow = wormedit::local_position_t{moved_chart.measures.back().id, 900};
    const auto built_index = wormedit::measure_index_t::from(moved_chart);
    expect_bmson_core(built_index.has_value());
    const auto& index = built_index.value();
    const auto tail_head_row = index.row_of(tail_overflow);
    const auto moved_head_row = index.row_of(moved->position);
    const auto moved_end_row = index.row_of(*moved->end);
    expect_bmson_core(tail_head_row && moved_head_row && moved_end_row);
    const auto hold_length = *moved_end_row - *moved_head_row;
    expect_bmson_core(*tail_head_row < index.total_rows &&
                      index.total_rows - *tail_head_row < hold_length);
    const auto unchanged = wormedit::write_native_project(history.document);
    expect_bmson_core(unchanged.value.has_value());
    const auto rejected_tail = wormedit::move_bmson_bgm_marker(
        history, chart_id, original.id, tail_overflow);
    expect_bmson_core(!rejected_tail && !rejected_tail.diagnostics.empty() &&
        rejected_tail.diagnostics.front().code == wormedit::diagnostic_code_t::row_out_of_range);
    expect_bmson_core(history.document.revision == moved_revision);
    expect_bmson_core(history.undo.size() == 1);
    const auto after_reject = wormedit::write_native_project(history.document);
    expect_bmson_core(after_reject.value && *after_reject.value == *unchanged.value);
    expect_bmson_core(wormedit::move_bmson_bgm_marker(history, chart_id, original.id,
                                            original.position));
    const auto reversed = std::ranges::find_if(history.document.charts.front().measures,
        [&](const auto& item) {
            return std::ranges::any_of(item.bgm_events,
                [&](const auto& value) { return value.id == original.id; });
        });
    expect_bmson_core(reversed != history.document.charts.front().measures.end());
    expect_bmson_core(std::ranges::find(reversed->bgm_events, original.id,
          &wormedit::bgm_event_t::id)->end == original_end);
    expect_bmson_core(wormedit::undo_document_command(history));
    const auto restored = std::ranges::find_if(history.document.charts.front().measures,
        [&](const auto& item) {
            return std::ranges::any_of(item.bgm_events,
                [&](const auto& value) { return value.id == original.id; });
        });
    expect_bmson_core(restored != history.document.charts.front().measures.end());
    expect_bmson_core(std::ranges::find(restored->bgm_events, original.id,
          &wormedit::bgm_event_t::id)->end == translated_end);
    expect_bmson_core(wormedit::redo_document_command(history));
    const auto redone = std::ranges::find_if(history.document.charts.front().measures,
        [&](const auto& item) {
            return std::ranges::any_of(item.bgm_events,
                [&](const auto& value) { return value.id == original.id; });
        });
    expect_bmson_core(redone != history.document.charts.front().measures.end());
    expect_bmson_core(std::ranges::find(redone->bgm_events, original.id,
          &wormedit::bgm_event_t::id)->end == original_end);
}

TEST_CASE("BMSON restart toggle updates one channel pulse and survives export and undo",
          "[unit][core][bmson][restart]") {
    auto history = wormedit::document_history_t::from(fixture());
    const auto chart_id = history.document.charts.front().id;
    const auto& initial_chart = history.document.charts.front();
    REQUIRE(initial_chart.sound_channels.size() == 1);
    const auto event_id = initial_chart.sound_channels.front().events.back().id;
    REQUIRE_FALSE(initial_chart.sound_channels.front().events.back().playable);
    REQUIRE(initial_chart.sound_channels.front().events.back().continuation);
    const auto revision = history.document.revision;
    const auto before_scene = wormedit::build_editor_field_scene_index(initial_chart, revision);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(before_scene));
    REQUIRE(std::get<wormedit::editor_field_scene_index_t>(before_scene).bgm_events.size() == 1);
    CHECK(std::get<wormedit::editor_field_scene_index_t>(before_scene)
              .bgm_events.front().bmson_restart == false);

    const auto applied = wormedit::toggle_bmson_sound_channel_restart(
        history, chart_id, event_id);
    REQUIRE(applied);
    CHECK_FALSE(history.document.charts.front().sound_channels.front().events.back().continuation);
    const auto after_scene = wormedit::build_editor_field_scene_index(
        history.document.charts.front(), history.document.revision);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(after_scene));
    CHECK(std::get<wormedit::editor_field_scene_index_t>(after_scene)
              .bgm_events.front().bmson_restart == true);
    const auto slices = wormedit::derive_sound_channel_slices(
        history.document.charts.front(), history.document.charts.front().sound_channels.front(),
        48'000, 200'000);
    REQUIRE(slices);
    CHECK(slices.slices.back().restart);
    const auto written = wormedit::write_bmson(history.document);
    REQUIRE(written.value.has_value());
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    REQUIRE(reparsed.value.has_value());
    CHECK_FALSE(reparsed.value->charts.front().sound_channels.front().events.back().continuation);

    REQUIRE(wormedit::undo_document_command(history));
    CHECK(history.document.charts.front().sound_channels.front().events.back().continuation);
}

TEST_CASE("BMSON BGM marker move preserves source link and rejects channel collisions",
          "[unit][core][bmson][marker]") {
    auto song = fixture();
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto& chart = history.document.charts.front();
    const auto chart_id = chart.id;
    const auto source_measure = std::ranges::find_if(chart.measures, [](const auto& measure) {
        return !measure.bgm_events.empty();
    });
    REQUIRE(source_measure != chart.measures.end());
    const auto bgm = source_measure->bgm_events.front();
    REQUIRE(bgm.sound_channel_event.has_value());
    REQUIRE(chart.measures.back().id != bgm.position.measure);
    const auto target = wormedit::local_position_t{chart.measures.back().id, 0};
    const auto revision = history.document.revision;
    const auto applied = wormedit::move_bmson_bgm_marker(
        history, chart_id, bgm.id, target);
    REQUIRE(applied);
    const auto& moved_chart = history.document.charts.front();
    const auto moved_measure = std::ranges::find(moved_chart.measures, target.measure,
                                                 &wormedit::measure_chunk_t::id);
    REQUIRE(moved_measure != moved_chart.measures.end());
    const auto moved_item = std::ranges::find(moved_measure->bgm_events, bgm.id,
                                               &wormedit::bgm_event_t::id);
    REQUIRE(moved_item != moved_measure->bgm_events.end());
    const auto& moved = *moved_item;
    CHECK(moved.id == bgm.id);
    CHECK(moved.position == target);
    CHECK(moved.sound_channel_event == bgm.sound_channel_event);
    CHECK(moved_chart.sound_channels.front().events.back().position == target);
    CHECK(wormedit::validate_document(history.document).empty());
    const auto slices = wormedit::derive_sound_channel_slices(
        moved_chart, moved_chart.sound_channels.front(), 48'000, 200'000);
    REQUIRE(slices);
    CHECK(slices.slices.back().absolute_row > 0);

    const auto written = wormedit::write_bmson(history.document);
    REQUIRE(written.value.has_value());
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    REQUIRE(reparsed.value.has_value());
    CHECK(reparsed.value->charts.front().sound_channels.front().events.back().position == target);

    CHECK_FALSE(wormedit::move_bmson_bgm_marker(
        history, chart_id, bgm.id,
        moved_chart.sound_channels.front().events.front().position));
    CHECK_FALSE(wormedit::move_bmson_bgm_marker(
        history, chart_id, bgm.id, target));
    REQUIRE(wormedit::undo_document_command(history));
    const auto& restored = history.document.charts.front();
    const auto restored_measure = std::ranges::find(restored.measures, bgm.position.measure,
                                                    &wormedit::measure_chunk_t::id);
    REQUIRE(restored_measure != restored.measures.end());
    CHECK(std::ranges::any_of(restored_measure->bgm_events, [&](const auto& event) {
        return event.id == bgm.id && event.position == bgm.position;
    }));
}

TEST_CASE("BMSON BGM marker deletion removes its source event and is undoable",
          "[unit][core][bmson][marker]") {
    auto song = fixture();
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto& chart = history.document.charts.front();
    const auto chart_id = chart.id;
    const auto initial_sound_event_count = chart.sound_channels.front().events.size();
    const auto measure = std::ranges::find_if(chart.measures, [](const auto& item) {
        return !item.bgm_events.empty();
    });
    REQUIRE(measure != chart.measures.end());
    const auto bgm = measure->bgm_events.front();
    REQUIRE(bgm.sound_channel_event.has_value());
    const auto revision = history.document.revision;
    REQUIRE(wormedit::delete_bmson_bgm_marker(history, chart_id, bgm.id));
    const auto& changed = history.document.charts.front();
    CHECK(std::ranges::none_of(changed.measures, [&](const auto& item) {
        return std::ranges::any_of(item.bgm_events, [&](const auto& event) {
            return event.id == bgm.id;
        });
    }));
    CHECK(std::ranges::none_of(changed.sound_channels.front().events, [&](const auto& event) {
        return event.id == *bgm.sound_channel_event;
    }));
    CHECK(wormedit::validate_document(history.document).empty());
    const auto written = wormedit::write_bmson(history.document);
    REQUIRE(written.value.has_value());
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    REQUIRE(reparsed.value.has_value());
    CHECK(reparsed.value->charts.front().sound_channels.front().events.size() ==
          initial_sound_event_count - 1);
    CHECK_FALSE(wormedit::delete_bmson_bgm_marker(history, chart_id, bgm.id));
    REQUIRE(wormedit::undo_document_command(history));
    CHECK(std::ranges::any_of(history.document.charts.front().sound_channels.front().events,
                              [&](const auto& event) {
                                  return event.id == *bgm.sound_channel_event;
                              }));
}

TEST_CASE("BMSON marker insertion links a new source pulse and BGM in one undoable edit",
          "[unit][core][bmson][marker]") {
    auto song = fixture();
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto& original = history.document.charts.front();
    const auto chart_id = original.id;
    const auto source_count = original.sound_channels.front().events.size();
    const auto source_measure = std::ranges::find_if(original.measures, [](const auto& item) {
        return !item.bgm_events.empty();
    });
    REQUIRE(source_measure != original.measures.end());
    const auto reference = source_measure->bgm_events.front();
    const wormedit::local_position_t target{reference.position.measure,
                                             reference.position.row - 120};
    const auto revision = history.document.revision;
    REQUIRE(wormedit::insert_bmson_bgm_marker(
        history, chart_id, reference.id, target, true));
    const auto& changed = history.document.charts.front();
    const auto& source = changed.sound_channels.front().events.back();
    CHECK(source.position == target);
    CHECK_FALSE(source.playable);
    CHECK_FALSE(source.continuation);
    CHECK(source.id != *reference.sound_channel_event);
    CHECK(changed.sound_channels.front().events.size() == source_count + 1);
    const auto changed_measure = std::ranges::find(changed.measures, target.measure,
                                                   &wormedit::measure_chunk_t::id);
    REQUIRE(changed_measure != changed.measures.end());
    const auto semantic = std::ranges::find_if(changed_measure->bgm_events,
        [&](const auto& event) { return event.sound_channel_event == source.id; });
    REQUIRE(semantic != changed_measure->bgm_events.end());
    CHECK(semantic->id != reference.id);
    CHECK(semantic->position == target);
    CHECK(semantic->source_lane == reference.source_lane);
    CHECK(semantic->sound == reference.sound);
    CHECK(wormedit::validate_document(history.document).empty());
    const auto slices = wormedit::derive_sound_channel_slices(
        changed, changed.sound_channels.front(), 48'000, 200'000);
    REQUIRE(slices);
    CHECK(std::ranges::any_of(slices.slices, [&](const auto& slice) {
        return slice.restart && std::ranges::find(slice.events, source.id) != slice.events.end();
    }));
    const auto written = wormedit::write_bmson(history.document);
    REQUIRE(written.value.has_value());
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    REQUIRE(reparsed.value.has_value());
    CHECK(std::ranges::any_of(reparsed.value->charts.front().sound_channels.front().events,
                              [&](const auto& event) {
                                  return event.position == target && !event.playable &&
                                         !event.continuation;
                              }));

    CHECK_FALSE(wormedit::insert_bmson_bgm_marker(
        history, chart_id, reference.id, target, false));
    CHECK_FALSE(wormedit::insert_bmson_bgm_marker(
        history, chart_id, reference.id,
        changed.sound_channels.front().events.front().position, false));
    REQUIRE(wormedit::undo_document_command(history));
    CHECK(history.document.charts.front().sound_channels.front().events.size() == source_count);
    REQUIRE(wormedit::insert_bmson_bgm_marker(
        history, chart_id, reference.id, target, false));
    CHECK(history.document.charts.front().sound_channels.front().events.back().continuation);
}

TEST_CASE("BMSON marker batch validates every pulse and commits one history step",
          "[unit][core][bmson][marker]") {
    auto song = fixture();
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto& chart = history.document.charts.front();
    const auto chart_id = chart.id;
    const auto reference_measure = std::ranges::find_if(chart.measures, [](const auto& measure) {
        return !measure.bgm_events.empty();
    });
    REQUIRE(reference_measure != chart.measures.end());
    const auto reference = reference_measure->bgm_events.front().id;
    const auto reference_measure_id = reference_measure->id;
    const auto source_count = chart.sound_channels.front().events.size();
    const auto bgm_count = chart.measures.front().bgm_events.size() +
                           reference_measure->bgm_events.size();
    const std::vector<wormedit::bmson_sound_marker_insertion_t> markers{
        {{chart.measures.front().id, 480}, false},
        {{reference_measure_id, 600}, true},
        {{reference_measure_id, 840}, false},
    };
    const auto revision = history.document.revision;
    const std::vector<wormedit::bmson_sound_marker_insertion_t> too_many(wormedit::maximum_bmson_sound_markers + 1, markers.front());
    CHECK_FALSE(
        wormedit::insert_bmson_sound_markers(history, chart_id, reference, too_many));
    auto duplicates = markers;
    duplicates.push_back(markers.front());
    CHECK_FALSE(
        wormedit::insert_bmson_sound_markers(history, chart_id, reference, duplicates));
    CHECK(history.document.revision == revision);
    auto outside = markers;
    outside[2].position.row = 999'999;
    CHECK_FALSE(
        wormedit::insert_bmson_sound_markers(history, chart_id, reference, outside));
    CHECK(history.document.revision == revision);
    auto occupied = markers;
    occupied[2].position = chart.sound_channels.front().events.front().position;
    CHECK_FALSE(
        wormedit::insert_bmson_sound_markers(history, chart_id, reference, occupied));
    CHECK(history.document.revision == revision);
    REQUIRE(wormedit::insert_bmson_sound_markers(history, chart_id, reference, markers));
    const auto& changed = history.document.charts.front();
    CHECK(changed.sound_channels.front().events.size() == source_count + markers.size());
    const auto changed_reference = std::ranges::find(changed.measures,
        reference_measure_id, &wormedit::measure_chunk_t::id);
    REQUIRE(changed_reference != changed.measures.end());
    CHECK(changed.measures.front().bgm_events.size() +
          changed_reference->bgm_events.size() == bgm_count + markers.size());
    for (std::size_t index = 0; index < markers.size(); ++index) {
        const auto& source = changed.sound_channels.front().events[source_count + index];
        CHECK(source.position == markers[index].position);
        CHECK(source.continuation == !markers[index].restart);
        CHECK(std::ranges::any_of(changed.measures, [&](const auto& measure) {
            return std::ranges::any_of(measure.bgm_events, [&](const auto& event) {
                return event.position == source.position &&
                       event.sound_channel_event == source.id;
            });
        }));
    }
    CHECK(wormedit::validate_document(history.document).empty());
    const auto written = wormedit::write_bmson(history.document);
    REQUIRE(written.value.has_value());
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    REQUIRE(reparsed.value.has_value());
    CHECK(reparsed.value->charts.front().sound_channels.front().events.size() ==
          source_count + markers.size());
    CHECK_FALSE(
        wormedit::insert_bmson_sound_markers(history, chart_id, reference, markers));
    REQUIRE(wormedit::undo_document_command(history));
    CHECK(history.document.charts.front().sound_channels.front().events.size() == source_count);
    CHECK(history.undo.empty());
}

TEST_CASE("BMSON marker batch assigns playable and BGM slices atomically",
          "[unit][core][bmson][marker][assignment]") {
    auto song = fixture();
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    const auto& original = song.charts.front();
    const auto chart_id = original.id;
    const auto lane = original.lane_layouts.front().layout.lanes.front().id;
    const auto reference_measure = std::ranges::find_if(
        original.measures, [](const auto& measure) { return !measure.bgm_events.empty(); });
    REQUIRE(reference_measure != original.measures.end());
    const auto reference = reference_measure->bgm_events.front().id;
    const auto reference_sound = reference_measure->bgm_events.front().sound;
    const auto source_count = original.sound_channels.front().events.size();
    const std::array markers{
        wormedit::bmson_sound_marker_insertion_t{{original.measures.front().id, 480}, false, lane},
        wormedit::bmson_sound_marker_insertion_t{{reference_measure->id, 600}, true, std::nullopt}};
    auto blocked_song = song;
    blocked_song.charts.front().measures.front().notes.push_back(
        {.id = wormedit::object_id_t{999'999}, .position = markers.front().position, .lane = lane});
    auto blocked = wormedit::document_history_t::from(std::move(blocked_song));
    const auto blocked_revision = blocked.document.revision;
    CHECK_FALSE(wormedit::insert_bmson_sound_markers(blocked, chart_id, reference,
                                                     markers));
    CHECK(blocked.document.revision == blocked_revision);
    CHECK(blocked.document.charts.front().sound_channels.front().events.size() == source_count);

    auto invalid_lane = markers;
    invalid_lane.front().playable_lane = wormedit::lane_id_t{999'999};
    auto invalid_history = wormedit::document_history_t::from(song);
    CHECK_FALSE(wormedit::insert_bmson_sound_markers(
        invalid_history, chart_id, reference, invalid_lane));
    CHECK(invalid_history.document.charts.front().sound_channels.front().events.size() ==
          source_count);

    auto history = wormedit::document_history_t::from(std::move(song));
    const auto revision = history.document.revision;
    REQUIRE(wormedit::insert_bmson_sound_markers(history, chart_id, reference, markers));
    const auto& changed = history.document.charts.front();
    REQUIRE(changed.sound_channels.front().events.size() == source_count + 2);
    const auto& playable_source = changed.sound_channels.front().events[source_count];
    const auto& bgm_source = changed.sound_channels.front().events[source_count + 1];
    CHECK(playable_source.playable);
    CHECK(playable_source.lane == lane);
    CHECK_FALSE(bgm_source.playable);
    const auto playable =
        std::ranges::find_if(changed.measures.front().notes, [&](const auto& note) {
            return note.sound_channel_event == playable_source.id;
        });
    REQUIRE(playable != changed.measures.front().notes.end());
    CHECK(playable->position == markers.front().position);
    CHECK(playable->sound == reference_sound);
    const auto bgm_measure = std::ranges::find(changed.measures, markers.back().position.measure,
                                               &wormedit::measure_chunk_t::id);
    REQUIRE(bgm_measure != changed.measures.end());
    CHECK(std::ranges::any_of(bgm_measure->bgm_events, [&](const auto& event) {
        return event.sound_channel_event == bgm_source.id;
    }));
    CHECK(wormedit::validate_document(history.document).empty());
    const auto written = wormedit::write_bmson(history.document);
    REQUIRE(written.value);
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    REQUIRE(reparsed.value);
    const auto& round_trip = reparsed.value->charts.front();
    CHECK(std::ranges::any_of(round_trip.measures.front().notes, [&](const auto& note) {
        return note.position == markers.front().position;
    }));
    REQUIRE(wormedit::undo_document_command(history));
    CHECK(history.document.charts.front().sound_channels.front().events.size() == source_count);
}

TEST_CASE("BMSON razor path fills exact grid cells across measures in pointer order",
          "[unit][core][bmson][razor]") {
    const auto chart = fixture().charts.front();
    REQUIRE(chart.measures.size() >= 2);
    const wormedit::local_position_t begin{chart.measures[0].id, 720};
    const wormedit::local_position_t end{chart.measures[1].id, 240};
    const auto forward = wormedit::interpolate_bmson_razor_path(chart, begin, end, {8});
    REQUIRE(forward);
    const std::vector<wormedit::local_position_t> expected{
        {chart.measures[0].id, 840}, {chart.measures[1].id, 0},
        {chart.measures[1].id, 120}, {chart.measures[1].id, 240}};
    CHECK(forward.positions == expected);
    const auto backward = wormedit::interpolate_bmson_razor_path(chart, end, begin, {8});
    REQUIRE(backward);
    CHECK(backward.positions == (std::vector<wormedit::local_position_t>{
        {chart.measures[1].id, 120}, {chart.measures[1].id, 0},
        {chart.measures[0].id, 840}, {chart.measures[0].id, 720}}));
    const auto still = wormedit::interpolate_bmson_razor_path(chart, begin, begin, {8});
    REQUIRE(still);
    CHECK(still.positions.empty());
    CHECK_FALSE(wormedit::interpolate_bmson_razor_path(chart, begin, end, {8}, 3));
    CHECK_FALSE(wormedit::interpolate_bmson_razor_path(
        chart, {chart.measures[0].id, 721}, end, {8}));
}

namespace {

auto fractional_razor_chart() -> wormedit::chart_document_t {
    return {.id = wormedit::chart_id_t{1},
            .source_family = wormedit::format_family_t::bmson,
            .divisions_per_standard_measure = 960,
            .measures = {
                {.id = wormedit::measure_id_t{1}, .definition = {.length = {3, 10}}},
                {.id = wormedit::measure_id_t{2}, .definition = {.length = {1, 16}}},
                {.id = wormedit::measure_id_t{3}, .definition = {.length = {1, 16}}},
                {.id = wormedit::measure_id_t{4}},
            }};
}

void check_local_razor(bool value) { CHECK(value); }

} // namespace

TEST_CASE("BMSON razor interpolation visits measure-local grids and shortened heads",
          "[unit][core][bmson][razor][measure-local-snap]") {
    const auto chart = fractional_razor_chart();
    const wormedit::local_position_t begin{chart.measures[0].id, 240};
    const wormedit::local_position_t end{chart.measures[3].id, 240};
    const auto forward = wormedit::interpolate_bmson_razor_path(chart, begin, end, {4}, 4);
    REQUIRE(forward);
    check_local_razor(forward.positions == std::vector<wormedit::local_position_t>{
        {chart.measures[1].id, 0}, {chart.measures[2].id, 0},
        {chart.measures[3].id, 0}, end});
    const auto backward = wormedit::interpolate_bmson_razor_path(chart, end, begin, {4}, 4);
    REQUIRE(backward);
    check_local_razor(backward.positions == std::vector<wormedit::local_position_t>{
        {chart.measures[3].id, 0}, {chart.measures[2].id, 0},
        {chart.measures[1].id, 0}, begin});
    const auto limited = wormedit::interpolate_bmson_razor_path(chart, begin, end, {4}, 3);
    check_local_razor(!limited);
    check_local_razor(limited.positions.empty());
    check_local_razor(!wormedit::interpolate_bmson_razor_path(
        chart, {chart.measures[1].id, 1}, end, {4}));
    const auto fine = wormedit::interpolate_bmson_razor_path(
        chart, {chart.measures[1].id, 1}, {chart.measures[1].id, 4}, {0});
    REQUIRE(fine);
    check_local_razor(fine.positions == std::vector<wormedit::local_position_t>{
        {chart.measures[1].id, 2}, {chart.measures[1].id, 3}, {chart.measures[1].id, 4}});
}

TEST_CASE("BMSON razor capacity counts tiny measure heads and retains the hard marker limit",
          "[unit][core][bmson][razor][measure-local-snap]") {
    auto chart = fractional_razor_chart();
    chart.measures.clear();
    for (std::uint64_t id = 1; id <= 258; ++id)
        chart.measures.push_back({.id = wormedit::measure_id_t{id},
                                  .definition = {.length = {1, 16}}});
    const wormedit::local_position_t begin{chart.measures.front().id, 0};
    const auto exact = wormedit::interpolate_bmson_razor_path(
        chart, begin, {chart.measures[256].id, 0}, {4}, 999);
    REQUIRE(exact);
    check_local_razor(exact.positions.size() == 256);
    const auto overflow = wormedit::interpolate_bmson_razor_path(
        chart, begin, {chart.measures[257].id, 0}, {4}, 999);
    check_local_razor(!overflow);
    check_local_razor(overflow.positions.empty());
    const auto stationary = wormedit::interpolate_bmson_razor_path(chart, begin, begin, {4}, 0);
    REQUIRE(stationary);
    check_local_razor(stationary.positions.empty());
}
