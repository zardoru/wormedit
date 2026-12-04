#pragma once
#include <wormedit/core/vocabulary.h>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace wormedit::ui {
struct audio_slicer_settings_t {
    std::string bpm{"120"}, division{"1"}, offset{"0"};
    auto operator==(const audio_slicer_settings_t&) const -> bool = default;
};
struct audio_slicer_plan_key_t {
    std::uint64_t generation{};
    auto operator==(const audio_slicer_plan_key_t&) const -> bool = default;
};
using audio_slicer_action_t = std::variant<audio_slicer_settings_t, audio_slicer_plan_key_t>;

struct audio_slicer_view_t {
    std::vector<std::uint64_t> cut_frames;
    std::string message;
    audio_slicer_settings_t draft;
    std::optional<audio_slicer_plan_key_t> plan_key;
    bool can_slice{};
};
} // namespace wormedit::ui
