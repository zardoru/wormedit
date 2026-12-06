#pragma once

#include <wormedit/core/osu_hitsample.h>
#include <wormedit/core/vocabulary.h>

#include <cstdint>
#include <optional>
#include <string_view>

namespace wormedit::ui {
struct compose_timing_marker_view_t {
    wormedit::object_id_t object_id{};
    std::uint64_t source_order{};
    std::uint64_t storage_order{};
    double marker_y_pixels{};
    double marker_left_fraction{};
    double marker_right_fraction{};
    std::uint64_t chart_row{};
    wormedit::timing_lane_kind_t lane{};
    std::string_view short_label{};
    std::string_view detail{};
    bool fixed_initial{};
    bool selected{};
    auto operator==(const compose_timing_marker_view_t&) const -> bool = default;
    std::optional<osu_sample_set_t> sample_set;
};
} // namespace wormedit::ui
