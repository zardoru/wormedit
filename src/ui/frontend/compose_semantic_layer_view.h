#pragma once

#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <cstdint>
#include <string>

// A visible palette slot. The application retains stable IDs, names, and
// colors; the frontend must return the ID rather than a transient index.
namespace wormedit::ui {
struct compose_semantic_layer_view_t {
    wormedit::layer_id_t layer_id{};
    std::string name;
    uint8_t red{};
    uint8_t green{};
    uint8_t blue{};
    uint8_t alpha{};
    size_t assigned_note_count{};
    bool visible{};
    bool locked{};
    bool selected{};
    size_t assigned_bgm_count{};
    bool assist_tick_enabled{};
    // BGM events of the layer with a sound; "Delete notes in layer" keeps those.
    size_t assigned_bgm_with_sound_count{};
    // Position in the whole catalog (chart order), whatever the name filter shows.
    size_t catalog_index{};
    auto operator==(const compose_semantic_layer_view_t&) const -> bool = default;
};
} // namespace wormedit::ui
