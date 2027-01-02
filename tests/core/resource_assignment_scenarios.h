#pragma once

// Scenarios shared by the resource assignment test files, built on assignment_song().

#include "resource_assignment_fixtures.h"

#include <catch2/catch_test_macros.hpp>

#include <utility>

// Windows only treats a path with a drive letter as absolute.
#if defined(_WIN32)
#define TEST_ROOT "C:/tmp"
#else
#define TEST_ROOT "/tmp"
#endif

namespace wormedit::resource_assignment_fixture {

inline void check_wav_slot(bool value) { CHECK(value); }

inline auto deletion_reference_song() -> song_document_t {
    auto song = assignment_song();
    auto& first = song.charts.front();
    first.measures.front().notes.front().sound_channel_event = object_id_t{51};
    first.sound_channels = {{.id = object_id_t{50},
        .source_clip = {.id = clip_id_t{1}, .source = asset_id_t{1}, .end_frame = 48'000},
        .events = {{.id = object_id_t{51}, .position = {measure_id_t{3}, 120},
                    .lane = lane_id_t{1}}}}};

    chart_document_t second{
        .id = chart_id_t{30},
        .measures = {{.id = measure_id_t{31},
            .notes = {{.id = object_id_t{40}, .position = {measure_id_t{31}, 120},
                       .lane = lane_id_t{2}, .sound = resource_id_t{1}}},
            .bgm_events = {{.id = object_id_t{41}, .position = {measure_id_t{31}, 240},
                            .source_lane = object_id_t{33}, .sound = resource_id_t{1}}}}},
        .lane_layouts = {{.id = object_id_t{32}, .position = {measure_id_t{31}, 0},
            .layout = {.profile_id = "one-key",
                       .lanes = {{.id = lane_id_t{2}, .name = "Key", .display_order = 0}}}}},
        .input_profile = {.profile_id = "one-key",
                          .bindings = {{.key = physical_key_t::digit_2, .lane = lane_id_t{2}}}},
        .bgm_source_lanes = {{.id = object_id_t{33}, .name = "BGM"}},
        .bpms = {{.id = object_id_t{34}, .position = {measure_id_t{31}, 0},
                  .beats_per_minute = {120, 1}}},
        .bga_events = {{.id = object_id_t{35}, .position = {measure_id_t{31}, 360},
                        .resource = resource_id_t{3}}},
    };
    first.bga_events.push_back({.id = object_id_t{36},
        .position = {measure_id_t{3}, 400}, .resource = resource_id_t{3}});
    song.charts.push_back(std::move(second));
    REQUIRE(validate_document(song).empty());
    return song;
}

inline auto layered_sound_song() -> song_document_t {
    auto song = assignment_song();
    song.charts.front().semantic_layers = {
        {.id = layer_id_t{7}, .name = "Vocal", .color = {255, 128, 0, 255}},
        {.id = layer_id_t{8}, .name = "Drums", .color = {0, 128, 255, 255}},
        {.id = layer_id_t{9}, .name = "Frozen", .color = {9, 9, 9, 255}, .locked = true}};
    REQUIRE(validate_document(song).empty());
    return song;
}

} // namespace wormedit::resource_assignment_fixture
