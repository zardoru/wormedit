#pragma once

#include "ui/field/field_renderer.h"
#include "ui/nuklear/compose/compose_paint_context.h"

namespace compose_canvas_internal {

// The scroll_shift of a paint context whose field moves: the part of the scroll that is less than a
// pixel of the display, in the direction that puts the field's content on whole pixels.
auto compose_scroll_shift(const wormedit::ui::compose_view_t& view, struct nk_rect viewport, float pixels_per_unit)
    -> float;

// Waveform rows are measured from the scroll without its fraction. Inside a scroll scope this
// paint puts them on the same whole pixels as the rest of the content.
auto compose_waveform_paint(const ComposePaintContext& still) -> ComposePaintContext;

// Draws scrolling content on whole pixels and shows it at its exact place between them; `paint()`
// is what that content is drawn with.
class compose_scroll_scope_t {
  public:
    explicit compose_scroll_scope_t(const ComposePaintContext& still);
    [[nodiscard]] auto paint() const noexcept -> const ComposePaintContext& { return paint_; }

  private:
    ComposePaintContext paint_;
    wormedit::ui::field::motion_scope_t motion_;
};

// Inside a scroll scope: headers and hints that stay in place while the field scrolls under them.
class compose_still_scope_t {
  public:
    explicit compose_still_scope_t(const ComposePaintContext& scrolling);
    [[nodiscard]] auto paint() const noexcept -> const ComposePaintContext& { return paint_; }

  private:
    ComposePaintContext paint_;
    wormedit::ui::field::motion_scope_t motion_;
};

}  // namespace compose_canvas_internal
