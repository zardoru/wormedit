/*
 * Project-owned copy of Nuklear SDL3 demo backend.
 * Upstream: Immediate-Mode-UI/Nuklear demo/sdl3_renderer/nuklear_sdl3_renderer.h
 *
 * ALTERNATIVE A - MIT License
 * Copyright (c) 2017 Micha Mettke
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#pragma once
#include "ui/field/field_renderer.h"
#include "wormedit/nuklear_config.h"
#include <SDL3/SDL.h>
#include <cstddef>
#include <optional>
#include <memory>

/* nuklear - public domain */

/*
 * ==============================================================
 *
 *                              API
 *
 * ===============================================================
 */

#ifndef NK_SDL3_RENDERER_H_
#define NK_SDL3_RENDERER_H_

#if SDL_MAJOR_VERSION < 3
#error "nk_sdl3_renderer requires at least SDL 3.0.0"
#endif
#ifndef NK_INCLUDE_COMMAND_USERDATA
#error "nk_sdl3_renderer requires the NK_INCLUDE_COMMAND_USERDATA define"
#endif
#ifndef NK_INCLUDE_VERTEX_BUFFER_OUTPUT
#error "nk_sdl3_renderer requires the NK_INCLUDE_VERTEX_BUFFER_OUTPUT define"
#endif

/* We have to redefine it because demos do not include any headers
 * This is the same default value as the one from "src/nuklear_internal.h" */
#ifndef NK_BUFFER_DEFAULT_INITIAL_SIZE
#define NK_BUFFER_DEFAULT_INITIAL_SIZE (4 * 1024)
#endif

#ifdef __cplusplus
extern "C" {
#endif

NK_API struct nk_context* nk_sdl_init(SDL_Window* win, SDL_Renderer* renderer,
                                      struct nk_allocator allocator);
NK_API struct nk_context* nk_sdl_init_headless(struct nk_allocator allocator,
                                               struct nk_user_font* font);
#ifdef NK_INCLUDE_FONT_BAKING
NK_API struct nk_font_atlas* nk_sdl_font_stash_begin(struct nk_context* ctx);
NK_API void nk_sdl_font_stash_end(struct nk_context* ctx);
#endif
NK_API int nk_sdl_handle_event(struct nk_context* ctx, SDL_Event* evt);
NK_API void nk_sdl_begin_frame(struct nk_context* ctx);
NK_API void nk_sdl_discard_frame(struct nk_context* ctx);
NK_API void nk_sdl_render(struct nk_context* ctx, enum nk_anti_aliasing);
NK_API void nk_sdl_update_TextInput(struct nk_context* ctx);
NK_API void nk_sdl_shutdown(struct nk_context* ctx);
NK_API nk_handle nk_sdl_get_userdata(struct nk_context* ctx);
NK_API void nk_sdl_set_userdata(struct nk_context* ctx, nk_handle userdata);
NK_API void nk_sdl_style_set_debug_font(struct nk_context* ctx);
NK_API struct nk_allocator nk_sdl_allocator(void);

#ifdef __cplusplus
}
#endif

#endif /* NK_SDL3_RENDERER_H_ */

/*
 * ==============================================================
 *
 *                          IMPLEMENTATION
 *
 * ===============================================================
 */

namespace wormedit::ui { struct compose_view_t; }
namespace wormedit::ui::nuklear {
// Keep geometry and pointer input in window points while drawing at backbuffer resolution.
auto set_window_render_coordinates(SDL_Renderer*, int width, int height) -> bool;
// Comparison uses original geometry for both fields. Retention is retired
// without invalidating texture references already queued earlier this frame.
class direct_compose_fields_scope_t {
  public:
    explicit direct_compose_fields_scope_t(nk_context*);
    ~direct_compose_fields_scope_t();
    direct_compose_fields_scope_t(const direct_compose_fields_scope_t&) = delete;
    auto operator=(const direct_compose_fields_scope_t&) -> direct_compose_fields_scope_t& = delete;
  private:
    nk_context* context_{};
    bool active_{};
};
struct compose_canvas_cache_t;
auto compose_canvas_cache(nk_context*) -> std::unique_ptr<compose_canvas_cache_t>&;
struct overview_work_t {
    std::uint64_t rebuilds{}, uploads{}, uploaded_bytes{}, reused_frames{}, readbacks{}, failures{};
    std::uint64_t cold_readback_ns{};
    std::size_t texture_bytes{}, geometry_bytes{}, source_bytes{}, transient_bytes{};
    std::size_t cold_vertices{}, warm_vertices{}, warm_indices{}, warm_draw_calls{};
};
auto begin_compose_overview(nk_context*, nk_command_buffer*, const wormedit::ui::compose_view_t&,
    struct nk_rect, nk_color background, nk_color peak) -> bool;
void end_compose_overview(nk_context*, nk_command_buffer*, struct nk_rect);
auto compose_overview_work(nk_context*) -> overview_work_t;
// A waveform outside the Compose field (BGM bar, Audio Slices, Metadata): its envelope, or its
// PCM sample points when `samples` has any, drawn by the field renderer like the field's own.
auto draw_compose_envelope_overlay(nk_context*, nk_command_buffer*, struct nk_rect,
    std::span<const field::envelope_row_t>, double origin, field::envelope_style_t,
    field::envelope_axis_t, std::span<const field::sample_row_t> samples = {},
    std::array<field::color_t, 2> sample_colors = {}) -> bool;
void set_compose_overview_readback_for_testing(nk_context*,
    SDL_Surface* (*)(SDL_Renderer*, const SDL_Rect*));
// Draw-list indices stay contiguous; batching never reorders geometry.
struct sdl_draw_batch_t {
    SDL_Texture* texture{};
    SDL_Rect clip{};
    std::size_t index_offset{};
    unsigned index_count{};
};
class sdl_draw_batcher_t {
  public:
    auto append(SDL_Texture* texture, SDL_Rect clip, unsigned count)
        -> std::optional<sdl_draw_batch_t>;
    auto finish() -> std::optional<sdl_draw_batch_t>;

  private:
    std::optional<sdl_draw_batch_t> pending_;
    std::size_t next_index_{};
};
void render_sdl_backend(nk_context* context, nk_anti_aliasing anti_aliasing,
                        nk_context* overlay = nullptr);
// Diagnostic windows (such as the frame-timing panel) begun inside this scope
// are drawn in a separate pass on top of the context's other windows and
// popups. That pass's GPU work is recorded as diagnostic work, separate from
// the application's, so the panel never inflates the numbers it reports. The
// scope replaces the context user data that backend extensions (field,
// overview) look up, so only plain Nuklear widgets and canvas primitives may be
// drawn inside it; popups would be drawn and counted with the application.
class diagnostic_window_scope_t {
  public:
    explicit diagnostic_window_scope_t(nk_context* context);
    ~diagnostic_window_scope_t();
    diagnostic_window_scope_t(const diagnostic_window_scope_t&) = delete;
    auto operator=(const diagnostic_window_scope_t&) -> diagnostic_window_scope_t& = delete;

  private:
    nk_context* context_;
    nk_handle previous_;
};
auto can_draw_compose_field(nk_context* context) -> bool;
auto can_retain_compose_grid(const nk_context*) -> bool;
auto can_retain_compose_glyphs(const nk_context*) -> bool;
auto begin_compose_field(nk_context* context, SDL_FRect viewport)
    -> wormedit::ui::field::renderer_t&;
auto compose_field(nk_context* context) -> wormedit::ui::field::renderer_t&;
auto compose_field_font(const nk_user_font* font) -> wormedit::ui::field::font_t;
auto compose_field_font_generation(const nk_context*) -> std::uint64_t;
void draw_compose_field_text(nk_context* context, wormedit::ui::field::layer_t layer,
                             struct nk_rect bounds, const char* text, int length,
                             const nk_user_font* font, nk_color foreground);
void insert_compose_field(nk_context* context, nk_command_buffer* canvas, struct nk_rect viewport);
} // namespace wormedit::ui::nuklear
