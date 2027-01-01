#include "sys/preferences/display_presentation.h"

#include "sys/preferences/options_runtime.h"
#include "ui/frontend/compose_lane_view.h"
#include "ui/frontend/runtime.h"
#include <wormedit/core/lane_profile_switch.h>
#include <wormedit/core/lane_profiles.h>

namespace wormedit::sys {
namespace {

auto scratch_presentation(const display_preferences_t& display) -> editor_scratch_presentation_t {
    editor_scratch_presentation_t skin_defaults;
    for (std::uint8_t index = 0; index < skin_defaults.size(); ++index) {
        const auto side = worm_ui_frontend_field_scratch_side(index + 1);
        if (side >= 0) skin_defaults[index] = side != 0;
    }
    return resolve_scratch_positions(display, skin_defaults);
}

} // namespace

auto active_field_skin_layout(const chart_document_t* chart, std::optional<local_position_t> cursor)
    -> const lane_layout_t* {
    if (!chart || chart->lane_layouts.empty()) return nullptr;
    if (cursor) {
        if (const auto* segment = active_lane_layout_segment(*chart, *cursor))
            return &segment->layout;
    }
    return &chart->lane_layouts.front().layout;
}

auto current_display_preferences(const options_runtime_t& options, const display_preferences_t& saved)
    -> const display_preferences_t& {
    return options.visible ? options.draft.display : saved;
}

auto configure_field_skin(const lane_layout_t* layout,
    options_runtime_t& options, const display_preferences_t& display,
    editor_scratch_presentation_t& scratch_on_right) -> std::vector<ui::compose_lane_view_t> {
    const auto key = layout ? field_skin_layout_key(*layout) : std::string{};
    set_options_field_layout(options, key, layout ? layout->display_name : "");
    std::vector<ui::compose_lane_view_t> lanes;
    if (layout) {
        lanes.reserve(layout->lanes.size());
        for (const auto& lane : layout->lanes)
            lanes.push_back({.lane_id = lane.id, .display_order = lane.display_order,
                .role = lane.role, .stage = lane.stage,
                .glyph = lane.glyph, .key_color = lane.key_color});
    }
    const auto requested = resolve_field_scheme(display, key);
    worm_ui_frontend_configure_field_scheme(std::string(requested).c_str(), display.field_scheme.c_str(),
        lanes.data(), lanes.size());
    scratch_on_right = scratch_presentation(display);
    return lanes;
}

auto update_frontend_display_preferences(const lane_layout_t* layout, options_runtime_t& options,
    const display_preferences_t& display, editor_scratch_presentation_t& scratch_on_right,
    display_preferences_update_t update) -> std::string {
    (void)configure_field_skin(layout, options, display, scratch_on_right);
    worm_ui_frontend_set_snap_colored_grid(display.snap_colored_grid);
    worm_ui_frontend_set_snap_grid_opacity(display.snap_grid_opacity_percent);
    worm_ui_frontend_set_field_waveform_opacity(display.field_waveform_opacity_percent);
    // Interface changes remain fallible and Apply-only; field presentation previews live.
    if (update == display_preferences_update_t::draft_preview) return {};
    return worm_ui_frontend_apply_display_settings(display.theme, display.ui_scale_percent,
                                                   display.frame_timing_overlay);
}

} // namespace wormedit::sys
