#include "ui/field/rect.h"
#include "ui/hitsound_icons.h"
#include "ui/compose_draw_source_labels.h"

#include <wormedit/core/rational.h>
#include "core/text_util.h"
#include "ui/nuklear/chrome/text_fit.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/compose/compose_screen_point.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_export_cuts.h"
#include "ui/nuklear/compose/compose_spectrogram_texture.h"
#include "ui/compose_timing_geometry.h"
#include "ui/nuklear/compose/compose_timing_input.h"
#include "ui/nuklear/compose/compose_input_queries.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/compose/compose_waveform_gaps.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/render/arrow_glyph.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_bookmark_label.h"
#include "ui/nuklear/compose/compose_bookmark_rename.h"
#include "ui/nuklear/compose/compose_input_internal.h"
#include "ui/nuklear/compose/compose_panel_internal.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/waveform_rows.h"
#include "ui/nuklear/app/sdl_backend.h"

#include "wormedit/nuklear_config.h"
#include <wormedit/core/vocabulary.h>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <span>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <unordered_map>

#include "ui/nuklear/compose/compose_canvas_internal.h"

using wormedit::ui::theme::ComposeColor;
using wormedit::ui::theme::compose;
using wormedit::ui::compose_bgm_head_bounds;

using namespace compose_canvas_internal;

namespace {
// Stem lane resizing moves lane and event geometry without changing the revision or any other
// key field, so the retained tiles must be keyed by the visible lane widths too.
static auto compose_bgm_lane_width_digest(const wormedit::ui::compose_view_t& view) -> std::uint64_t {
    std::uint64_t digest = 1469598103934665603ULL;
    for (const auto& lane : std::span(view.bgm_lanes)) {
        digest = (digest ^ std::bit_cast<std::uint64_t>(lane.width_pixels)) * 1099511628211ULL;
        digest = (digest ^ std::bit_cast<std::uint64_t>(lane.bounds.left)) * 1099511628211ULL;
    }
    return digest;
}

}  // namespace
namespace compose_canvas_internal {
// Tiles outlive the start and end of scrolling, so their key must not follow the scroll shift.
// Sixty-fourths absorb the rounding of taking it off again.
static auto compose_still_viewport_y(const ComposePaintContext& paint) -> float {
    return std::round((paint.viewport.y - paint.scroll_shift) * 64) / 64;
}

auto compose_tile_request(const ComposePaintContext& paint, unsigned pass, bool scrolling)
    -> wormedit::ui::field::tile_request_t {
    const auto& view=*paint.view;
    wormedit::ui::field::tile_request_t request;
    request.viewport={paint.viewport.x,paint.viewport.y,paint.viewport.w,paint.viewport.h};
    const auto scale=compose_projection_y_scale(view,paint.viewport);
    request.origin=scrolling ? compose_document_viewport_origin(view)*scale : 0;
    request.key.pass=pass;
    request.key.style={view.static_scene_style_generation ^
        (wormedit::ui::theme::field_generation() * 0x9E3779B97F4A7C15ULL),
        static_cast<std::uint64_t>(view.bms_measure_labels) |
        (static_cast<std::uint64_t>(view.waveform_rows.size()!=0)<<1) |
        (static_cast<std::uint64_t>(view.waveform_timing_locked)<<2) |
        (static_cast<std::uint64_t>(view.lane_key_legend_visible)<<3) |
        (static_cast<std::uint64_t>(view.timing_focus)<<4) |
        (static_cast<std::uint64_t>(view.edit_snap_enabled)<<5) |
        (static_cast<std::uint64_t>(view.area_snap_space)<<6) |
        // Snap changes the grid lines without bumping the document revision.
        (view.area_snap_denominator<<8)};
    // Color views affect raster artwork, not the retained core scene.
    if (pass == 7 || pass == 9)
        request.key.style[1] |= static_cast<std::uint64_t>(
            worm_ui_nuklear_compose_state().input_queue.color_view) << 6;
    request.key.identity={view.project_id.value,view.chart_id.value,view.document_revision,
        std::bit_cast<std::uint64_t>(view.pixels_per_standard_measure),
        std::bit_cast<std::uint64_t>(view.viewport_width_pixels),
        std::bit_cast<std::uint64_t>(view.viewport_height_pixels),
        std::bit_cast<std::uint64_t>(view.bgm_horizontal_scroll_pixels),
        std::bit_cast<std::uint64_t>(view.playable_field_left_pixels),
        std::bit_cast<std::uint64_t>(view.playable_field_right_pixels),
        std::bit_cast<std::uint32_t>(paint.viewport.x),std::bit_cast<std::uint32_t>(compose_still_viewport_y(paint)),
        std::bit_cast<std::uint32_t>(paint.viewport.w),std::bit_cast<std::uint32_t>(paint.viewport.h),
        view.timing_lane_visibility_mask,view.downscroll,
        reinterpret_cast<std::uintptr_t>(paint.context->style.font) ^
            (compose_bgm_lane_width_digest(view) * 0x9E3779B97F4A7C15ULL)};
    request.key.identity.back()=(request.key.identity.back() ^
        wormedit::ui::nuklear::compose_field_font_generation(paint.context))*1099511628211ULL;
    return request;
}

auto has_compose_pass_edge_guard(unsigned pass, bool retained) -> bool {
    return pass!=2 && !(pass==9 && retained);
}

}  // namespace compose_canvas_internal
