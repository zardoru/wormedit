#pragma once

#include "ui/nuklear/pointer_drag_anchor.h"

#include <cstdint>

namespace wormedit::ui { struct compose_view_t; }

// The RC1 registry owns cancellation; each emitter owns its verb-specific commit hook.
struct compose_drag_capture_t {
    std::uint64_t project{}, chart{}, revision{}, asset{};
    std::uint32_t sample_rate{};
    pointer_drag_anchor_t anchor;
    bool active{}, audio_source{};
    static constexpr double edge_tolerance_pixels = 6.0;

    auto begin(const wormedit::ui::compose_view_t& view, double x, double y, bool locked,
               bool capture_audio = false) -> bool;
    auto matches(const wormedit::ui::compose_view_t& view, bool locked = false) const -> bool;
    void cancel() { *this = {}; }
};
