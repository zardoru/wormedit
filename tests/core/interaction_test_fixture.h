#pragma once

// Shared fixtures for the core interaction tests (interaction_tests.cpp and its topic splits).

#include <wormedit/core/interaction_dispatch.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <source_location>

namespace wormedit::interaction_test {

inline void expect_cursor_gesture(bool value, std::source_location where = std::source_location::current()) {
    INFO("Cursor gesture expectation at " << where.line());
    REQUIRE(value);
}

template <typename T>
void feedback_check(const T& value,
                    std::source_location location = std::source_location::current()) {
    INFO("move feedback assertion at " << location.line());
    CHECK(static_cast<bool>(value));
}
template <typename T>
void feedback_require(const T& value,
                      std::source_location location = std::source_location::current()) {
    INFO("move feedback requirement at " << location.line());
    REQUIRE(static_cast<bool>(value));
}

inline auto make_song() -> song_document_t {
    return {
        .id = song_id_t{1},
        .charts =
            {
                {
                    .id = chart_id_t{1},
                    .divisions_per_standard_measure = 960,
                    .measures =
                        {
                            {.id = measure_id_t{1}},
                            {.id = measure_id_t{2}},
                        },
                    .lane_layouts =
                        {
                            {
                                .id = object_id_t{100},
                                .position = {measure_id_t{1}, 0},
                                .layout =
                                    {
                                        .profile_id = "interaction-test",
                                        .lanes =
                                            {
                                                {.id = lane_id_t{1}, .name = "Key 1"},
                                                {.id = lane_id_t{2},
                                                 .name = "Scratch",
                                                 .role = lane_role_t::scratch},
                                            },
                                    },
                            },
                        },
                },
            },
    };
}

inline auto make_state(document_history_t& history) -> editor_interaction_state_t {
    constexpr std::array snaps{std::uint64_t{4}, std::uint64_t{8}, std::uint64_t{6}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 840}, snaps, 4);
    REQUIRE(setup);
    return std::move(*setup.state);
}

inline auto note_count(const document_history_t& history) -> std::size_t {
    std::size_t count{};
    for (const auto& measure : history.document.charts.front().measures) {
        count += measure.notes.size();
    }
    return count;
}

inline auto find_note(const document_history_t& history, object_id_t id) -> const note_t* {
    for (const auto& measure : history.document.charts.front().measures) {
        const auto found = std::ranges::find(measure.notes, id, &note_t::id);
        if (found != measure.notes.end())
            return &*found;
    }
    return nullptr;
}

inline auto has_code(const diagnostic_list_t& diagnostics, diagnostic_code_t code) -> bool {
    return std::ranges::any_of(diagnostics,
                               [code](const auto& diagnostic) { return diagnostic.code == code; });
}

inline auto make_paint_sound_song() -> song_document_t {
    auto song = make_song();
    song.audio_assets = {{.id = asset_id_t{1}}};
    song.resources = {{.id = resource_id_t{7}, .name = "Kick", .asset = asset_id_t{1},
                       .roles = {resource_role_t::sample}},
                      {.id = resource_id_t{8}, .name = "Backing", .asset = asset_id_t{1},
                       .roles = {resource_role_t::bgm}}};
    auto& chart = song.charts.front();
    chart.semantic_layers = {{.id = layer_id_t{3}, .name = "Open", .color = {255, 0, 0, 255}},
                             {.id = layer_id_t{4}, .name = "Locked", .color = {0, 255, 0, 255},
                              .locked = true}};
    chart.sound_layer_defaults = {{.resource = resource_id_t{7},
                                   .layers = {layer_id_t{3}, layer_id_t{4}}}};
    return song;
}

} // namespace wormedit::interaction_test
