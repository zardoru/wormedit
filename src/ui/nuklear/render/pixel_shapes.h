#pragma once

#include "wormedit/nuklear_config.h"

#include <SDL3/SDL_rect.h>

#include <cstddef>

namespace wormedit::ui::nuklear {
// nk_convert with shapes laid out on the display's pixels. Nuklear centers borders on the boundary
// between two pixels and fades every edge over one interface unit, so its lines come out as two
// half-strength pixels, and at a fractional scale boxes end in the middle of one. Here boxes, borders
// and straight lines cover whole pixels, and curves fade over one. `scale` is pixels per unit.
auto convert_on_pixel_grid(nk_context& context, nk_buffer& commands, nk_buffer& vertices, nk_buffer& indices,
                           const nk_convert_config& config, SDL_FPoint scale) -> nk_flags;

// While it lives, geometry is added to the list in display pixels: multiply interface units by
// `scale`. For custom commands.
struct pixel_scope_t {
    explicit pixel_scope_t(nk_draw_list& target);
    ~pixel_scope_t();
    pixel_scope_t(const pixel_scope_t&) = delete;
    auto operator=(const pixel_scope_t&) -> pixel_scope_t& = delete;

    nk_draw_list& list;
    const SDL_FPoint scale;

  private:
    std::size_t first_vertex_;
};

// Nuklear keeps this private, so it is implemented beside NK_IMPLEMENTATION.
void add_clip(nk_draw_list& list, struct nk_rect clip);
} // namespace wormedit::ui::nuklear
