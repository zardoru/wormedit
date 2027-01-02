#include "bga_lane_event_harness_fixture.h"
#include "nuklear_event_harness.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/resource_assignment.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <span>
#include <utility>

using namespace wormedit::test::bga_lane;
using wormedit::test::mouse_button;
using wormedit::test::mouse_motion;

TEST_CASE("clicking empty space in a stem lane adds a continue point, and Shift a restart point",
          "[frontend-state][event-harness][bmson-stem]") {
    stem_lane_fixture_t f;
    const auto empty = f.at(622, 300);
    const auto plain = click(f.harness, empty.first, empty.second);
    CHECK(has_input(plain, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE, 44));

    const auto down = std::array{mouse_motion(empty.first, empty.second), mouse_button(true, empty.first, empty.second)};
    const auto up = std::array{mouse_motion(empty.first, empty.second), mouse_button(false, empty.first, empty.second)};
    const std::array shifted{f.harness.frame(down, SDL_KMOD_LSHIFT), f.harness.frame(up, SDL_KMOD_LSHIFT)};
    CHECK(has_input(shifted, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART, 44));
}

TEST_CASE("stem point clicks ignore lanes without a stem and existing points",
          "[frontend-state][event-harness][bmson-stem]") {
    stem_lane_fixture_t f;
    const auto other_lane = f.at(662, 300);
    CHECK_FALSE(any_input_of(click(f.harness, other_lane.first, other_lane.second),
                             WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE));
    const auto on_point = f.at(622, 28);
    const auto existing = click(f.harness, on_point.first, on_point.second);
    CHECK_FALSE(any_input_of(existing, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE));
    CHECK(has_input(existing, WORM_UI_COMPOSE_INPUT_BGM_EVENT_CLICK, 501));

}

TEST_CASE("Draw accepts empty stem lanes while Select only clears selection",
          "[event-harness][bmson-stem][draw]") {
    stem_lane_fixture_t f;
    f.harness.view().compose.bgm_events.clear();
    const auto point = f.at(622, 300);
    const auto draw = click(f.harness, point.first, point.second);
    check_bga(has_input(draw, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE, 44));
    f.harness.view().compose.note_paint_mode_active = false;
    const auto selected = click(f.harness, point.first, point.second);
    check_bga(any_input_of(selected, WORM_UI_COMPOSE_INPUT_BMSON_EMPTY_SELECT));
    check_bga(!any_input_of(selected, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE));
}

TEST_CASE("Packed Draw emits the current keysound and takes a stem source only as slices",
          "[event-harness][bmson-stem][draw]") {
    stem_lane_fixture_t f;
    f.harness.view().compose.draw_source = {wormedit::ui::draw_source_kind_t::sound, {81}};
    worm_ui_nuklear_compose_state().pointer_capture.draw_source = f.harness.view().compose.draw_source;
    const auto point = f.at(662, 300);
    const auto placed = click(f.harness, point.first, point.second);
    bool matched{};
    for (const auto& snapshot : placed)
        for (const auto& input : std::span(snapshot.get().input.compose_inputs))
            matched |= input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN &&
                       input.resource_role == wormedit::resource_role_t::bgm &&
                       input.lane_id.value == 45 && input.resource_id.value == 81;
    check_bga(matched);
    f.harness.view().compose.draw_source_stem_lane_id.value = 44;
    f.harness.view().compose.draw_source_stem_lane_name = "Voice stem";
    check_bga(!any_input_of(click(f.harness, point.first, point.second), WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN));
    f.harness.view().compose.draw_source_is_sliced = true;
    check_bga(any_input_of(click(f.harness, point.first, point.second), WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN));
}

namespace {
struct dock_stem_fixture_t {
    nuklear_event_harness_t harness{1280, 800};
    wormedit::ui::compose_bgm_lane_view_t lanes[3]{
        {.bounds = {604, 0, 640, 600}, .source_lane_id = wormedit::object_id_t{44}, .stem = true},
        {.bounds = {644, 0, 680, 600}, .source_lane_id = wormedit::object_id_t{45}},
        {.bounds = {684, 0, 720, 600}, .source_lane_id = wormedit::object_id_t{46}, .stem = true},
    };
    wormedit::ui::compose_bgm_event_view_t marker{.bounds = {604, 20, 640, 36}, .event_id = wormedit::object_id_t{501},
        .source_lane_id = wormedit::object_id_t{44}, .bmson_slice = true};
    wormedit::ui::compose_keysound_row_view_t source{.resource_id = wormedit::resource_id_t{81}, .slot = "", .name = "Dock stem sample",
        .stem_source_lane_id = wormedit::object_id_t{44}, .stem_lane_name = "Voice stem"};

    dock_stem_fixture_t() {
        REQUIRE(harness.ready());
        auto& state = worm_ui_nuklear_compose_state();
        hide_compose_docks();
        state.dock_layout.layout.activate(wormedit::dock_panel_t::sounds, false);
        auto& view = harness.view().compose;
        view.scene_available = true;
        view.sounds->show_bmson_tools = view.bmson_tools_available = true;
        view.sounds->can_drag_stems = view.note_paint_mode_active = true;
        view.project_id.value = 3;
        view.chart_id.value = 7;
        view.document_revision = 11;
        view.viewport_width_pixels = 900;
        view.viewport_height_pixels = 600;
        view.playable_field_left_pixels = 90;
        view.playable_field_right_pixels = 600;
        view.bgm_lanes.assign(std::begin(lanes), std::end(lanes));

        view.bgm_events = {marker};

        view.sounds->keysounds_available = true;
        view.sounds->keysounds = {source};
        view.sounds->keysound_total_count = 1;
        (void)harness.frame();
    }

    auto field_point(std::size_t lane_index) {
        constexpr std::array x{622.0, 662.0, 702.0};
        return canvas_point(harness, x[lane_index], 300.0);
    }

    auto source_point() const { return drawn_text_center_with_prefix(harness, "Dock stem"); }
};

auto stem_input(const workspace_action_snapshot_t& action) -> const wormedit::ui::compose_input_action_t* {
    const auto& value = action.get();
    const auto inputs = std::span(value.input.compose_inputs);
    const auto found = std::ranges::find_if(inputs, [](const auto& input) {
        return input.kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART ||
               input.kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE ||
               input.kind == WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW;
    });
    return found == inputs.end() ? nullptr : &*found;
}

auto drop_source_on_lane(dock_stem_fixture_t& fixture, std::size_t lane_index)
    -> workspace_action_snapshot_t {
    const auto source = fixture.source_point();
    REQUIRE(source);
    const auto press = mouse_button(true, source->first, source->second);
    (void)fixture.harness.frame(std::span{&press, 1});
    const auto target = fixture.field_point(lane_index);
    const auto move = mouse_motion(target.first, target.second);
    (void)fixture.harness.frame(std::span{&move, 1});
    const auto release = mouse_button(false, target.first, target.second);
    return fixture.harness.frame(std::span{&release, 1});
}

auto source_drop_cancelled(int transition) -> bool {
    dock_stem_fixture_t fixture;
    const auto source = fixture.source_point();
    if (!source) return false;
    const auto press = mouse_button(true, source->first, source->second);
    (void)fixture.harness.frame(std::span{&press, 1});
    const auto target = fixture.field_point(0);
    auto& view = fixture.harness.view();
    if (transition == 0) {
        SDL_Event lost{};
        lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        lost.window.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        (void)fixture.harness.frame(std::span{&lost, 1});
    } else if (transition == 1) {
        view.active_tab = wormedit::workspace_tab_t::metadata;
        view.compose.visible = false;
        view.metadata->visible = true;
        (void)fixture.harness.frame();
    } else {
        ++view.compose.document_revision;
        (void)fixture.harness.frame();
    }
    const auto release = mouse_button(false, target.first, target.second);
    const auto action = fixture.harness.frame(std::span{&release, 1});
    return stem_input(action) == nullptr &&
           !worm_ui_nuklear_compose_state().bmson_input.bmson_point_capture.has_value();
}

auto ui_bmson_song() -> wormedit::song_document_t {
    using namespace wormedit;
    constexpr measure_id_t measure{14};
    constexpr asset_id_t asset{10};
    constexpr object_id_t lane{4};
    constexpr object_id_t channel{5};
    constexpr resource_id_t resource{11};
    song_document_t song{.id = song_id_t{13}};
    song.audio_assets.push_back({.id = asset, .source_path = "stem.wav",
                                 .stream = {48'000, 2, 200'000, true}});
    song.resources.push_back({.id = resource, .name = "Stem source", .asset = asset,
                              .roles = {resource_role_t::bgm}});
    chart_document_t chart{.id = chart_id_t{12}, .source_family = format_family_t::bmson};
    chart.measures.push_back({.id = measure});
    chart.bpms.push_back({.id = object_id_t{9}, .position = {measure, 0},
                          .beats_per_minute = {120, 1}});
    chart.bgm_source_lanes.push_back({.id = lane, .name = "Voice stem",
                                      .stem_channel = channel});
    chart.sound_channels.push_back({.id = channel, .name = "stem.wav",
        .source_clip = {.id = clip_id_t{15}, .source = asset, .begin_frame = 0},
        .events = {{.id = object_id_t{7}, .position = {measure, 240},
                    .continuation = false, .playable = false}}});
    chart.measures.front().bgm_events.push_back({.id = object_id_t{8},
        .position = {measure, 240}, .source_lane = lane, .sound = resource,
        .sound_channel_event = object_id_t{7}});
    song.charts.push_back(std::move(chart));
    return song;
}

auto remap_bmson_stem_song(std::uint64_t lane_id, std::uint64_t resource_id,
                            bool empty_channel = false) -> wormedit::song_document_t {
    auto song = ui_bmson_song();
    auto& chart = song.charts.front();
    const auto channel = chart.sound_channels.front().id;
    const auto lane = std::ranges::find_if(chart.bgm_source_lanes, [&](const auto& item) {
        return item.stem_channel == channel;
    });
    REQUIRE(lane != chart.bgm_source_lanes.end());
    const auto old_lane = lane->id;
    lane->id = wormedit::object_id_t{lane_id};
    const auto asset = chart.sound_channels.front().source_clip.source;
    const auto resource = std::ranges::find_if(song.resources, [&](const auto& item) {
        return item.asset == asset &&
               std::ranges::find(item.roles, wormedit::resource_role_t::bgm) != item.roles.end();
    });
    REQUIRE(resource != song.resources.end());
    const auto old_resource = resource->id;
    resource->id = wormedit::resource_id_t{resource_id};
    resource->missing = false;
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    for (auto& measure : chart.measures) {
        for (auto& bgm : measure.bgm_events) {
            if (bgm.source_lane == old_lane) bgm.source_lane = lane->id;
            if (bgm.sound == old_resource) bgm.sound = resource->id;
        }
        if (empty_channel) {
            measure.notes.erase_if([&](const auto& note) {
                return note.sound_channel_event.has_value() &&
                    std::ranges::any_of(chart.sound_channels.front().events, [&](const auto& event) {
                        return event.id == *note.sound_channel_event;
                    });
            });
            measure.bgm_events.erase_if([&](const auto& bgm) {
                return bgm.sound_channel_event.has_value() &&
                    std::ranges::any_of(chart.sound_channels.front().events, [&](const auto& event) {
                        return event.id == *bgm.sound_channel_event;
                    });
            });
        }
    }
    if (empty_channel) {
        chart.sound_channels.front().events.clear();
        resource->name = chart.sound_channels.front().name;
        resource->sound_kind = wormedit::sound_kind_t::stem;
    }
    return song;
}

auto make_packed_bmson_song(std::uint64_t lane_id, std::uint64_t resource_id)
    -> wormedit::song_document_t {
    auto song = remap_bmson_stem_song(44, 81);
    auto& chart = song.charts.front();
    auto asset = song.audio_assets.front();
    asset.id = wormedit::asset_id_t{resource_id + 1};
    asset.stream = {48'000, 2, 144'000, true};
    song.audio_assets.push_back(asset);
    auto resource = song.resources.front();
    resource.id = wormedit::resource_id_t{resource_id};
    resource.name = "Packed sample";
    resource.asset = asset.id;
    resource.roles = {wormedit::resource_role_t::sample};
    song.resources.push_back(resource);
    chart.bgm_source_lanes.push_back({.id = wormedit::object_id_t{lane_id},
        .name = "Packed lane", .source_order = 1});
    return song;
}

auto core_payload_undoes_once(const wormedit::ui::compose_input_action_t& input, std::uint64_t row,
                              bool empty_stem = false) -> bool {
    auto song = input.kind == WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW
        ? make_packed_bmson_song(input.lane_id.value, input.resource_id.value)
        : remap_bmson_stem_song(input.lane_id.value, 81, empty_stem);
    auto history = wormedit::document_history_t::from(std::move(song));
    const auto original_chart = history.document.charts.front();
    const auto revision = history.document.revision;
    wormedit::document_command_result_t result;
    if (input.kind == WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW) {
        result = wormedit::insert_bmson_packed_one_shot(history,
            history.document.charts.front().id, wormedit::object_id_t{input.lane_id.value},
            wormedit::resource_id_t{input.resource_id},
            {history.document.charts.front().measures.front().id, row});
    } else {
        const auto lane = std::ranges::find(history.document.charts.front().bgm_source_lanes,
            wormedit::object_id_t{input.lane_id.value}, &wormedit::bgm_source_lane_t::id);
        if (lane == history.document.charts.front().bgm_source_lanes.end() || !lane->stem_channel)
            return false;
        const auto channel = std::ranges::find(history.document.charts.front().sound_channels,
            *lane->stem_channel, &wormedit::sound_channel_t::id);
        if (channel == history.document.charts.front().sound_channels.end()) return false;
        const auto geometry = wormedit::bmson_source_geometry_t{
            .asset = channel->source_clip.source, .sample_rate = 48'000, .frame_count = 200'000};
        result = wormedit::insert_bmson_stem_point(history,
            history.document.charts.front().id, channel->id,
            {history.document.charts.front().measures.front().id, row},
            input.kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART, geometry);
    }
    if (!result || history.undo.size() != 1 || !wormedit::validate_document(history.document).empty())
        return false;
    if (!wormedit::undo_document_command(history)) return false;
    const auto& restored = history.document.charts.front();
    return restored.sound_channels.size() == original_chart.sound_channels.size() &&
           restored.bgm_source_lanes.size() == original_chart.bgm_source_lanes.size() &&
           restored.measures.size() == original_chart.measures.size();
}

auto packed_stroke_undoes_once(const wormedit::ui::compose_input_action_t& input, std::uint64_t row) -> bool {
    auto history = wormedit::document_history_t::from(
        make_packed_bmson_song(input.lane_id.value, input.resource_id.value));
    const std::array cells{wormedit::local_position_t{
        history.document.charts.front().measures.front().id, row}};
    const auto original = history.document.charts.front().sound_channels.size();
    const auto result = wormedit::apply_bmson_packed_stroke(history,
        history.document.charts.front().id, wormedit::object_id_t{input.lane_id.value},
        input.resource_id, cells);
    if (!result || history.undo.size() != 1 || !wormedit::validate_document(history.document).empty())
        return false;
    return wormedit::undo_document_command(history) &&
           history.document.charts.front().sound_channels.size() == original;
}

auto input_payload_undoes_once(const workspace_action_snapshot_t& action,
                               WormUiComposeInputKind kind, std::uint64_t row,
                               bool empty_stem = false) -> bool {
    const auto* input = stem_input(action);
    return input && input->kind == kind && core_payload_undoes_once(*input, row, empty_stem);
}
} // namespace

TEST_CASE("Sounds dock stem source drops only onto its own stem lane and emits restart payload",
          "[frontend-state][event-harness][bmson-stem][draw]") {
    dock_stem_fixture_t fixture;
    const auto action = drop_source_on_lane(fixture, 0);
    const auto* input = stem_input(action);
    REQUIRE(input);
    check_bga(input->kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART);
    check_bga(input->lane_id.value == 44 && input->resource_id.value == 81);
    check_bga(input->resource_role == wormedit::resource_role_t::bgm);
    check_bga(core_payload_undoes_once(*input, 300));
}

TEST_CASE("Sounds dock stem drops to packed or other lanes and stale captures are discarded",
          "[frontend-state][event-harness][bmson-stem][draw]") {
    {
        dock_stem_fixture_t packed;
        check_bga(stem_input(drop_source_on_lane(packed, 1)) == nullptr);
    }
    {
        dock_stem_fixture_t other_stem;
        check_bga(stem_input(drop_source_on_lane(other_stem, 2)) == nullptr);
    }
    for (int transition = 0; transition < 3; ++transition)
        check_bga(source_drop_cancelled(transition));
}

TEST_CASE("Emitted stem and packed draw payloads each commit one undoable BMSON command",
          "[frontend-state][event-harness][bmson-stem][draw]") {
    {
        stem_lane_fixture_t stem;
        const auto point = stem.at(622, 300);
        const auto plain = click(stem.harness, point.first, point.second);
        check_bga(input_payload_undoes_once(plain[1],
            WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE, 300));

        const auto down = std::array{mouse_motion(point.first, point.second),
                                     mouse_button(true, point.first, point.second)};
        const auto up = std::array{mouse_motion(point.first, point.second),
                                   mouse_button(false, point.first, point.second)};
        (void)stem.harness.frame(down, SDL_KMOD_LSHIFT);
        const auto shifted = stem.harness.frame(up, SDL_KMOD_LSHIFT);
        check_bga(input_payload_undoes_once(shifted,
            WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART, 300));
    }
    {
        stem_lane_fixture_t empty;
        empty.harness.view().compose.bgm_events.clear();
        const auto empty_point = empty.at(622, 300);
        const auto empty_click = click(empty.harness, empty_point.first, empty_point.second);
        check_bga(input_payload_undoes_once(empty_click[1],
            WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE, 300, true));
    }
    {
        stem_lane_fixture_t packed;
        auto& state = worm_ui_nuklear_compose_state();
        state.pointer_capture.draw_source = {wormedit::ui::draw_source_kind_t::sound, {800'001}};
        packed.harness.view().compose.draw_source = {wormedit::ui::draw_source_kind_t::sound, {800'001}};
        const auto packed_point = packed.at(662, 300);
        const auto packed_click = click(packed.harness, packed_point.first, packed_point.second);
        const wormedit::ui::compose_input_action_t* packed_input{};
        for (const auto& snapshot : packed_click)
            for (const auto& input : std::span(snapshot.get().input.compose_inputs))
                if (input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) packed_input = &input;
        check_bga(packed_input && packed_input->lane_id.value == 45 &&
                  packed_input->resource_id.value == 800'001 &&
                  packed_stroke_undoes_once(*packed_input, 90));
    }
}
