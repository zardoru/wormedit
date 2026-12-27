#include "ui/nuklear/compose/compose_scroll_scope.h"

#include "ui/nuklear/app/sdl_backend.h"
#include "ui/nuklear/compose/compose_canvas_internal.h"

#include <cmath>

namespace compose_canvas_internal {
namespace {
// Keeps coordinates that should be whole from falling just below it in float arithmetic, where
// rounding would move them by a pixel from one frame to the next.
constexpr float whole_pixel_margin = 1.0f / 512;

auto shifted(ComposePaintContext paint, float shift) -> ComposePaintContext {
    paint.viewport.y += shift;
    paint.rail.y += shift;
    return paint;
}
auto scrolling_paint(const ComposePaintContext& still) -> ComposePaintContext {
    return still.scroll_shift == 0 ? still : shifted(still, still.scroll_shift + whole_pixel_margin);
}
auto still_paint(const ComposePaintContext& scrolling) -> ComposePaintContext {
    return scrolling.scroll_shift == 0 ? scrolling
                                       : shifted(scrolling, -(scrolling.scroll_shift + whole_pixel_margin));
}
}  // namespace

auto compose_scroll_shift(const wormedit::ui::compose_view_t& view, struct nk_rect viewport, float pixels_per_unit)
    -> float {
    if (!(view.viewport_height_pixels > 0)) return 0;
    const auto origin =
        compose_document_viewport_origin(view) * compose_projection_y_scale(view, viewport) * pixels_per_unit;
    const auto whole = view.downscroll ? std::ceil(origin) : std::floor(origin);
    return static_cast<float>((origin - whole) / pixels_per_unit);
}

auto compose_waveform_paint(const ComposePaintContext& still) -> ComposePaintContext {
    if (still.scroll_shift == 0) return still;
    const auto& view = *still.view;
    const auto dropped = static_cast<float>(view.area_scroll_pixels - std::floor(view.area_scroll_pixels)) *
                         compose_projection_y_scale(view, still.viewport);
    return shifted(still, still.scroll_shift + (view.downscroll ? dropped : -dropped) + whole_pixel_margin);
}

compose_scroll_scope_t::compose_scroll_scope_t(const ComposePaintContext& still)
    : paint_(scrolling_paint(still)),
      motion_(wormedit::ui::nuklear::compose_field(still.context), -still.scroll_shift) {}

compose_still_scope_t::compose_still_scope_t(const ComposePaintContext& scrolling)
    : paint_(still_paint(scrolling)), motion_(wormedit::ui::nuklear::compose_field(scrolling.context), 0) {}

}  // namespace compose_canvas_internal
