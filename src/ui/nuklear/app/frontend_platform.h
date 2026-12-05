#pragma once

#include "ui/nuklear/render/interface_scale.h"
#include <cstdint>

struct nk_context;
struct SDL_Window;
struct SDL_Renderer;
#include "ui/nuklear/app/frontend_frame.h"

namespace wormedit::ui::nuklear::frontend {

auto interface_scale() -> const interface_scale_t&;
auto last_window_width() -> int;
auto headless() -> bool;
auto ui_context() -> nk_context*;
auto ui_renderer() -> SDL_Renderer*;
auto ui_window() -> SDL_Window*;
void remember_project_saving(const wormedit::ui::workspace_view_t* view);
void apply_stem_resize_cursor(bool requested);
void clear_inactive_compose_controls(const wormedit::ui::workspace_view_t& view, bool focused);
bool frontend_event_window_matches(uint32_t window_id, bool allow_zero = false);
bool frontend_window_size(int* width, int* height);
void fit_interface_scale();

} // namespace wormedit::ui::nuklear::frontend
