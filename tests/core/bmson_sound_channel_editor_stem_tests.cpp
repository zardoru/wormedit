#include "bmson_sound_channel_editor_fixture.h"
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

using namespace wormedit::bmson_sound_channel_test;

namespace {

void clear_channel_for_empty_stem_test(wormedit::chart_document_t& chart) {
    const auto& events = chart.sound_channels.front().events;
    const auto linked = [&](std::optional<wormedit::object_id_t> source) {
        return source && std::ranges::any_of(events, [&](const auto& event) {
            return event.id == *source;
        });
    };
    for (auto& measure : chart.measures) {
        measure.bgm_events.erase_if([&](const auto& event) {
            return linked(event.sound_channel_event);
        });
        measure.notes.erase_if([&](const auto& event) {
            return linked(event.sound_channel_event);
        });
    }
    chart.sound_channels.front().events.clear();
}

auto stem_point_matches(wormedit::song_document_t song, std::uint64_t row, bool prefer_restart,
                        std::optional<wormedit::bmson_source_geometry_t> geometry,
                        bool expected_restart, bool empty_channel = false) -> bool {
    for (auto& resource : song.resources) resource.missing = false;
    auto& chart = song.charts.front();
    const auto channel_id = chart.sound_channels.front().id;
    if (empty_channel) clear_channel_for_empty_stem_test(chart);
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto before_revision = history.document.revision;
    const auto before_undo = history.undo.size();
    const auto result = wormedit::insert_bmson_stem_point(
        history, history.document.charts.front().id, channel_id,
        first_measure_position(history.document, row), prefer_restart, geometry);
    require_t463_applied(result);
    if (!result || history.undo.size() != before_undo + 1) return false;
    const auto& changed = history.document.charts.front();
    const auto& event = changed.sound_channels.front().events.back();
    if (event.continuation != !expected_restart || event.playable) return false;
    const auto linked = std::ranges::any_of(changed.measures, [&](const auto& measure) {
        return std::ranges::any_of(measure.bgm_events, [&](const auto& bgm) {
            return bgm.sound_channel_event == event.id && bgm.source_lane ==
                   changed.bgm_source_lanes.front().id;
        });
    });
    return linked && wormedit::validate_document(history.document).empty() &&
           wormedit::undo_document_command(history);
}

auto duplicate_asset_binding_song() -> wormedit::song_document_t {
    auto song = fixture();
    auto& chart = song.charts.front();
    for (auto& measure : chart.measures) {
        measure.notes.clear();
        measure.bgm_events.clear();
    }
    chart.sound_channels.clear();
    chart.bgm_source_lanes.clear();
    song.resources.clear();
    auto& asset = song.audio_assets.front();
    asset.stream = {48'000, 2, 144'000, true};
    const std::array lane_ids{wormedit::object_id_t{930'001}, wormedit::object_id_t{930'002},
                              wormedit::object_id_t{930'003}};
    const std::array channel_ids{wormedit::object_id_t{950'001}, wormedit::object_id_t{950'002},
                                 wormedit::object_id_t{950'003}};
    const std::array resource_ids{wormedit::resource_id_t{940'001},
                                  wormedit::resource_id_t{940'002},
                                  wormedit::resource_id_t{940'003}};
    const std::array names{"Stem A", "Stem B", "Packed"};
    for (std::size_t index = 0; index < lane_ids.size(); ++index) {
        const bool stem = index < 2;
        chart.bgm_source_lanes.push_back({.id = lane_ids[index], .name = names[index],
            .stem_channel = stem ? std::optional{channel_ids[index]} : std::nullopt});
        chart.sound_channels.push_back({.id = channel_ids[index], .name = names[index],
            .source_clip = {.id = wormedit::clip_id_t{960'001 + index}, .source = asset.id,
                            .begin_frame = 0, .end_frame = asset.stream.frame_count},
            .events = {{.id = wormedit::object_id_t{910'001 + index},
                        .position = {chart.measures.front().id, 100}, .playable = false}}});
        song.resources.push_back({.id = resource_ids[index], .name = names[index],
            .asset = asset.id, .roles = {wormedit::resource_role_t::bgm},
            .missing = false, .sound_kind = stem ? wormedit::sound_kind_t::stem
                                                : wormedit::sound_kind_t::keysound});
        chart.measures.front().bgm_events.push_back({
            .id = wormedit::object_id_t{920'001 + index},
            .position = {chart.measures.front().id, 100}, .source_lane = lane_ids[index],
            .sound = resource_ids[index],
            .sound_channel_event = wormedit::object_id_t{910'001 + index}});
    }
    return song;
}

auto has_bgm_binding(const wormedit::chart_document_t& chart, wormedit::object_id_t source,
                     wormedit::resource_id_t resource, std::optional<std::uint64_t> row = {})
    -> bool {
    for (const auto& measure : chart.measures) {
        for (const auto& bgm : measure.bgm_events) {
            if (bgm.sound_channel_event == source && bgm.sound == resource &&
                (!row || bgm.position.row == *row)) return true;
        }
    }
    return false;
}

auto duplicate_asset_insertions_match_exact_resources() -> bool {
    auto history = wormedit::document_history_t::from(duplicate_asset_binding_song());
    const auto chart_id = history.document.charts.front().id;
    const std::array channel_ids{wormedit::object_id_t{950'001},
                                 wormedit::object_id_t{950'002},
                                 wormedit::object_id_t{950'003}};
    const std::array resource_ids{wormedit::resource_id_t{940'001},
                                  wormedit::resource_id_t{940'002},
                                  wormedit::resource_id_t{940'003}};
    const auto bindings = wormedit::bmson_channel_resource_bindings(history.document, chart_id);
    if (bindings.size() != 3) return false;
    for (std::size_t index = 0; index < 3; ++index) {
        if (bindings[index].ambiguous || bindings[index].channel != channel_ids[index])
            return false;
    }
    const auto geometry = wormedit::bmson_source_geometry_t{
        .asset = history.document.audio_assets.front().id,
        .sample_rate = 48'000, .frame_count = 144'000};
    for (std::size_t index = 0; index < 2; ++index) {
        const auto result = wormedit::insert_bmson_stem_point(history, chart_id, channel_ids[index],
            first_measure_position(history.document, 500), true, geometry);
        if (!result) return false;
        const auto& events = history.document.charts.front().sound_channels[index].events;
        const auto source = events.back().id;
        const auto expected_resource = resource_ids[index];
        if (!has_bgm_binding(history.document.charts.front(), source, expected_resource))
            return false;
    }
    const auto packed = wormedit::insert_bmson_packed_one_shot(history, chart_id, wormedit::object_id_t{930'003},
        resource_ids[2], first_measure_position(history.document, 600));
    if (!packed || history.document.charts.front().sound_channels.size() != 3) return false;
    const auto& packed_channel = history.document.charts.front().sound_channels[2];
    const auto packed_source = packed_channel.events.back().id;
    const auto linked = has_bgm_binding(history.document.charts.front(), packed_source,
                                        resource_ids[2], 600);
    return packed_channel.id == channel_ids[2] && packed_channel.events.size() == 2 && linked &&
           wormedit::validate_document(history.document).empty();
}

auto ambiguous_empty_stem_binding_rejects() -> bool {
    auto song = duplicate_asset_binding_song();
    auto& chart = song.charts.front();
    for (auto& channel : chart.sound_channels) channel.events.clear();
    for (auto& measure : chart.measures) measure.bgm_events.clear();
    chart.sound_channels.resize(2);
    chart.sound_channels[1].name = chart.sound_channels[0].name;
    chart.bgm_source_lanes.resize(2);
    chart.bgm_source_lanes[0].name = chart.sound_channels[0].name;
    chart.bgm_source_lanes[1].name = chart.sound_channels[0].name;
    chart.bgm_source_lanes[0].stem_channel = chart.sound_channels[0].id;
    chart.bgm_source_lanes[1].stem_channel = chart.sound_channels[1].id;
    song.resources.resize(1);
    song.resources.front().name = chart.sound_channels[0].name;
    const auto bindings = wormedit::bmson_channel_resource_bindings(song, chart.id);
    const auto chart_id = chart.id;
    const auto channel_id = chart.sound_channels[0].id;
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto revision = history.document.revision;
    const auto result = wormedit::insert_bmson_stem_point(history, chart_id,
        channel_id, first_measure_position(history.document, 500), true);
    return bindings.size() == 1 && bindings.front().ambiguous && !bindings.front().channel &&
           !result && history.document.revision == revision && history.undo.empty();
}

} // namespace

TEST_CASE("BMSON stem points classify span, Shift, EOF, before-first and empty-channel rows",
          "[unit][core][bmson][stem]") {
    auto song = fixture();
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    const auto geometry = wormedit::bmson_source_geometry_t{
        .asset = song.charts.front().sound_channels.front().source_clip.source,
        .sample_rate = 48'000, .frame_count = 200'000};
    expect_bmson_core(stem_point_matches(song, 300, false, geometry, false));
    expect_bmson_core(stem_point_matches(song, 300, true, geometry, true));
    auto short_geometry = geometry;
    short_geometry.frame_count = 15'000;
    expect_bmson_core(stem_point_matches(song, 400, false, short_geometry, true));
    expect_bmson_core(stem_point_matches(song, 100, false, geometry, true));
    expect_bmson_core(stem_point_matches(song, 300, false, geometry, true, true));
}

TEST_CASE("BMSON stem point uses supplied native geometry and rejects unknown ambiguous length",
          "[unit][core][bmson][stem]") {
    auto known = fixture();
    known.audio_assets.front().stream = {};
    const auto geometry = wormedit::bmson_source_geometry_t{
        .asset = known.charts.front().sound_channels.front().source_clip.source,
        .sample_rate = 48'000, .frame_count = 200'000};
    known.charts.front().sound_channels.front().source_clip.begin_frame = 10'000;
    known.charts.front().sound_channels.front().source_clip.end_frame = 50'000;
    expect_bmson_core(stem_point_matches(known, 300, false, geometry, false));

    auto unknown = fixture();
    unknown.audio_assets.front().stream = {48'000, 2, std::nullopt, true};
    unknown.charts.front().sound_channels.front().source_clip.end_frame.reset();
    auto history = wormedit::document_history_t::from(std::move(unknown));
    const auto revision = history.document.revision;
    const auto chart = history.document.charts.front().id;
    const auto channel = history.document.charts.front().sound_channels.front().id;
    const auto target = first_measure_position(history.document, 300);
    const auto result = wormedit::insert_bmson_stem_point(
        history, chart, channel, target, false);
    expect_bmson_core(!result && history.document.revision == revision && history.undo.empty());
}

TEST_CASE("BMSON stem insertion rejects unknown charts and occupied rows atomically",
          "[unit][core][bmson][stem]") {
    auto song = fixture();
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto revision = history.document.revision;
    const auto chart = history.document.charts.front().id;
    const auto channel = history.document.charts.front().sound_channels.front().id;
    const auto occupied = history.document.charts.front().sound_channels.front().events.front().position;
    const auto unknown_chart = wormedit::insert_bmson_stem_point(
        history, wormedit::chart_id_t{999'999}, channel,
        first_measure_position(history.document, 300), false);
    const auto collision = wormedit::insert_bmson_stem_point(
        history, chart, channel, occupied, false);
    expect_bmson_core(!unknown_chart && !collision &&
        collision.diagnostics.front().code == wormedit::diagnostic_code_t::collision &&
        history.document.revision == revision && history.undo.empty());
}

TEST_CASE("BMSON semantic binding keeps duplicate asset stems and packed keysounds distinct",
          "[unit][core][bmson][stem][packed]") {
    expect_bmson_core(duplicate_asset_insertions_match_exact_resources());
}

TEST_CASE("BMSON empty stem binding rejects duplicate same-name candidates",
          "[unit][core][bmson][stem]") {
    expect_bmson_core(ambiguous_empty_stem_binding_rejects());
}

TEST_CASE("BMSON keyboard stem entry shares span classification and same sound BGM toggle",
          "[unit][core][bmson][lane-entry]") {
    const auto row = GENERATE(100U, 300U, 400U);
    auto song = fixture();
    for (auto& resource : song.resources) resource.missing = false;
    const auto chart_id = song.charts.front().id;
    const auto asset = song.charts.front().sound_channels.front().source_clip.source;
    const auto resource = std::ranges::find_if(song.resources, [&](const auto& item) {
        return item.asset == asset;
    })->id;
    auto history = wormedit::document_history_t::from(std::move(song));
    wormedit::editor_interaction_state_t state;
    state.chart = chart_id;
    state.active_lane = history.document.charts.front().lane_layouts.front().layout.lanes[1].id;
    state.cursor = first_measure_position(history.document, row);
    state.supported_snap_denominators = {192};
    state.active_snap_denominator = 192;
    const wormedit::bmson_source_geometry_t geometry{asset, 48'000, row == 400 ? 10'000U : 480'000U};
    const auto entered = wormedit::dispatch_editor_action(history, state,
        wormedit::begin_lane_key_hold_gesture_action_t{state.active_lane, resource, false, geometry});
    INFO((entered.diagnostics.empty() ? "No entry diagnostic" : entered.diagnostics.front().message));
    expect_bmson_core(static_cast<bool>(entered));
    if (!entered) return;
    expect_bmson_core(entered.created_note.has_value());
    expect_bmson_core(history.undo.size() == 1);
    const auto& source = history.document.charts.front().sound_channels.front().events.back();
    expect_bmson_core(source.playable);
    expect_bmson_core(source.continuation == (row == 300));
    const auto source_id = source.id;
    const auto toggled = wormedit::dispatch_editor_action(history, state,
        wormedit::begin_lane_key_hold_gesture_action_t{state.active_lane, resource, false, geometry});
    expect_bmson_core(static_cast<bool>(toggled));
    const auto& events = history.document.charts.front().sound_channels.front().events;
    const auto found = std::ranges::find(events, source_id, &wormedit::sound_channel_event_t::id);
    expect_bmson_core(found != events.end());
    expect_bmson_core(!found->playable);
    expect_bmson_core(found->continuation == (row == 300));
    expect_bmson_core(history.undo.size() == 2);
    expect_bmson_core(wormedit::validate_document(history.document).empty());
    expect_bmson_core(static_cast<bool>(wormedit::undo_document_command(history)));
    expect_bmson_core(history.document.charts.front().sound_channels.front().events.back().playable);
}

TEST_CASE("BMSON stem entry reassigns a same-row pulse instead of creating a chord",
          "[unit][core][bmson][lane-entry]") {
    auto song = fixture();
    for (auto& resource : song.resources) resource.missing = false;
    const auto chart = song.charts.front().id;
    const auto channel = song.charts.front().sound_channels.front().id;
    const auto asset = song.charts.front().sound_channels.front().source_clip.source;
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto position = first_measure_position(history.document, 300);
    const auto& lanes = history.document.charts.front().lane_layouts.front().layout.lanes;
    const auto first_lane = lanes[1].id;
    const auto second_lane = lanes[2].id;
    const wormedit::bmson_source_geometry_t geometry{asset, 48000, 480000};
    require_t463_applied(wormedit::insert_bmson_playable_stem_point(history,
        chart, channel, position, first_lane, geometry));
    const auto before = history.document;
    const auto& first_chart = before.charts.front();
    const auto original = *std::ranges::find(first_chart.measures.front().notes, position,
                                            &wormedit::note_t::position);
    require_t463_applied(wormedit::insert_bmson_playable_stem_point(history,
        chart, channel, position, second_lane, geometry));
    const auto& changed = history.document.charts.front();
    const auto count = std::ranges::count_if(changed.measures.front().notes, [&](const auto& note) {
        return note.position == position;
    });
    expect_bmson_core(count == 1);
    const auto moved = std::ranges::find(changed.measures.front().notes, original.id, &wormedit::note_t::id);
    expect_bmson_core(moved != changed.measures.front().notes.end());
    expect_bmson_core(moved->lane == second_lane);
    expect_bmson_core(moved->sound_channel_event == original.sound_channel_event);
    expect_bmson_core(changed.sound_channels.front().events.size() == first_chart.sound_channels.front().events.size());
    expect_bmson_core(wormedit::validate_document(history.document).empty());
    expect_bmson_core(history.undo.size() == 2);
    const auto written = wormedit::write_bmson(history.document);
    expect_bmson_core(written.value.has_value());
    if (!written.value) return;
    const auto reparsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{written.value->data(), written.value->size()}));
    expect_bmson_core(reparsed.value.has_value());
    if (!reparsed.value) return;
    expect_bmson_core(std::ranges::count_if(reparsed.value->charts.front().measures.front().notes,
        [&](const auto& note) { return note.position == position; }) == 1);
    expect_bmson_core(static_cast<bool>(wormedit::undo_document_command(history)));
    const auto& restored = history.document.charts.front().measures.front().notes;
    const auto restored_note = std::ranges::find(restored, original.id, &wormedit::note_t::id);
    expect_bmson_core(restored.size() == first_chart.measures.front().notes.size());
    expect_bmson_core(restored_note != restored.end());
    expect_bmson_core(restored_note->lane == first_lane);
    expect_bmson_core(restored_note->sound_channel_event == original.sound_channel_event);
}

TEST_CASE("Pointer stem drawing shares same-row reassignment with lane keys",
          "[unit][core][bmson][lane-entry][stem-reassign]") {
    auto song = fixture();
    for (auto& resource : song.resources) resource.missing = false;
    const auto chart_id = song.charts.front().id;
    const auto asset = song.charts.front().sound_channels.front().source_clip.source;
    auto& stream = std::ranges::find(song.audio_assets, asset, &wormedit::audio_asset_t::id)->stream;
    stream.sample_rate = 48000;
    stream.frame_count = 480000;
    const auto sound = std::ranges::find_if(song.resources, [asset](const auto& row) { return row.asset == asset; })->id;
    auto history = wormedit::document_history_t::from(std::move(song));
    wormedit::editor_interaction_state_t state;
    state.chart = chart_id;
    state.supported_snap_denominators = {192};
    state.active_snap_denominator = 192;
    const auto position = first_measure_position(history.document, 300);
    const auto lanes = history.document.charts.front().lane_layouts.front().layout.lanes;
    state.cursor = position;
    state.active_lane = lanes[1].id;
    for (const auto lane : {lanes[1].id, lanes[2].id}) {
        const auto begin = wormedit::dispatch_editor_action(history, state,
            wormedit::begin_note_paint_gesture_action_t{.lane = lane, .position = position,
                .pointer_captured = true, .sound = sound, .intent = wormedit::note_paint_intent_t::draw});
        INFO((begin.diagnostics.empty() ? "No begin diagnostic" : begin.diagnostics.front().message));
        expect_bmson_core(static_cast<bool>(begin));
        const auto end = wormedit::dispatch_editor_action(history, state,
            wormedit::end_note_paint_gesture_action_t{.lane = lane, .position = position, .pointer_captured = true});
        INFO((end.diagnostics.empty() ? "No draw diagnostic" : end.diagnostics.front().message));
        expect_bmson_core(static_cast<bool>(end));
    }
    const auto& chart = history.document.charts.front();
    expect_bmson_core(std::ranges::count_if(chart.measures.front().notes,
        [&](const auto& note) { return note.position == position; }) == 1);
    const auto note = std::ranges::find(chart.measures.front().notes, position, &wormedit::note_t::position);
    expect_bmson_core(note->lane == lanes[2].id);
    expect_bmson_core(note->sound_channel_event.has_value());
    expect_bmson_core(chart.sound_channels.front().events.back().continuation);
    expect_bmson_core(history.undo.size() == 2);
    expect_bmson_core(wormedit::validate_document(history.document).empty());
}

TEST_CASE("Stem notes return to their channel-owned BGM lane regardless of source order",
          "[unit][core][bmson][assignment][scratchpad-stem-toggle]") {
    auto song = fixture();
    auto& chart = song.charts.front();
    const auto channel = chart.sound_channels.front().id;
    const auto owned = std::ranges::find(chart.bgm_source_lanes, std::optional{channel},
                                       &wormedit::bgm_source_lane_t::stem_channel);
    expect_bmson_core(owned != chart.bgm_source_lanes.end());
    const auto owned_id = owned->id;
    owned->source_order = 50;
    chart.bgm_source_lanes.push_back({.id = wormedit::object_id_t{900001}, .name = "Packed",
                                    .source_order = 0});
    const auto chart_id = chart.id;
    const auto bgm = chart.measures.front().notes.front();
    const auto lane = chart.lane_layouts.front().layout.lanes[1].id;
    auto history = wormedit::document_history_t::from(std::move(song));
    require_t463_applied(wormedit::assign_bmson_sound_event(history,
        chart_id, bgm.id, std::nullopt));
    require_t463_applied(wormedit::assign_bmson_sound_event(history,
        chart_id, bgm.id, lane));
    require_t463_applied(wormedit::assign_bmson_sound_event(history,
        chart_id, bgm.id, std::nullopt));
    const auto& returned = history.document.charts.front().measures.front().bgm_events;
    const auto found = std::ranges::find(returned, bgm.id, &wormedit::bgm_event_t::id);
    expect_bmson_core(found != returned.end());
    expect_bmson_core(found->source_lane == owned_id);
    expect_bmson_core(found->sound_channel_event == bgm.sound_channel_event);
    expect_bmson_core(wormedit::validate_document(history.document).empty());
    expect_bmson_core(static_cast<bool>(wormedit::undo_document_command(history)));
    expect_bmson_core(std::ranges::any_of(history.document.charts.front().measures.front().notes,
        [id = bgm.id](const auto& note) { return note.id == id; }));
}

TEST_CASE("Mouse stem placement shares decoded span classification and clears failed releases",
          "[unit][core][bmson][stem-mouse-entry]") {
    const auto alt = GENERATE(false, true);
    const auto hold = GENERATE(false, true);
    const auto row = GENERATE(300U, 400U);
    const auto decoded = GENERATE(false, true);
    auto song = fixture();
    for (auto& resource : song.resources) resource.missing = false;
    const auto asset = song.charts.front().sound_channels.front().source_clip.source;
    std::ranges::find(song.audio_assets, asset, &wormedit::audio_asset_t::id)->stream = {};
    const auto sound = std::ranges::find_if(song.resources,
        [asset](const auto& item) { return item.asset == asset; })->id;
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto before = history.document;
    wormedit::editor_interaction_state_t state;
    state.chart = history.document.charts.front().id;
    const auto lane = history.document.charts.front().lane_layouts.front().layout.lanes[1].id;
    state.active_lane = lane;
    state.supported_snap_denominators = {192};
    state.active_snap_denominator = 192;
    const auto position = first_measure_position(history.document, row);
    state.cursor = position;
    const std::optional<wormedit::bmson_source_geometry_t> geometry = decoded
        ? std::optional{wormedit::bmson_source_geometry_t{asset, 48000, row == 400 ? 10000U : 480000U}}
        : std::nullopt;
    const auto begun = alt ? wormedit::dispatch_editor_action(history, state,
        wormedit::begin_alt_pointer_hold_gesture_action_t{lane, position, true, sound})
        : wormedit::dispatch_editor_action(history, state,
        wormedit::begin_note_paint_gesture_action_t{.lane = lane, .position = position, .pointer_captured = true, .sound = sound, .intent = wormedit::note_paint_intent_t::draw});
    expect_bmson_core(static_cast<bool>(begun));
    const auto end = first_measure_position(history.document, row + (alt && hold ? 60 : 0));
    const auto released = alt ? wormedit::dispatch_editor_action(history, state,
        wormedit::release_alt_pointer_hold_gesture_action_t{end, true, true, geometry})
        : wormedit::dispatch_editor_action(history, state,
        wormedit::end_note_paint_gesture_action_t{.lane = lane, .position = position, .pointer_captured = true, .source_geometry = geometry});
    INFO((released.diagnostics.empty() ? "No placement diagnostic" : released.diagnostics.front().message));
    expect_bmson_core(static_cast<bool>(released) == decoded);
    expect_bmson_core(!state.gesture<wormedit::pending_note_paint_gesture_t>() && !state.hold());
    if (decoded) {
        const auto& channel = history.document.charts.front().sound_channels.front();
        expect_bmson_core(channel.events.back().playable);
        expect_bmson_core(channel.events.back().continuation == (row == 300));
        expect_bmson_core(channel.events.back().end == (alt && hold ? std::optional{end} : std::nullopt));
        expect_bmson_core(history.undo.size() == 1);
        expect_bmson_core(wormedit::validate_document(history.document).empty());
        expect_bmson_core(wormedit::undo_document_command(history));
    }
    auto restored = history.document;
    restored.revision = before.revision;
    expect_bmson_core(wormedit::write_native_project(restored).value == wormedit::write_native_project(before).value);
}
