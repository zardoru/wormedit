#pragma once

#include "ui/nuklear/compose/compose_ui_window.h"
#include "ui/frontend/common.h"
#include "ui/frontend/compose.h"
#include "ui/frontend/project.h"
#include "ui/frontend/timing_preview.h"
#include "ui/nuklear/compose/compose_state.h"

struct nk_context;

// Release a retained Layers popup in its workspace window after a lifecycle change.
void worm_ui_nuklear_dismiss_layer_popup(struct nk_context* context);

void worm_ui_nuklear_render_compose_layers(struct nk_context* context,
                                           const wormedit::ui::compose_view_t* view,
                                           wormedit::ui::compose_request_t* compose, wormedit::ui::request_stamp_t* stamp,
                                           worm_ui_nuklear_compose_state_t* state);

// The Layers dialogs (delete notes, unlink small layers) draw as top-level windows, after the dock
// panels, with the other Compose dialogs. They share the panel's request slot.
void worm_ui_nuklear_render_compose_layer_dialogs(struct nk_context* context,
                                                  const wormedit::ui::compose_view_t* view,
                                                  wormedit::ui::compose_ui_window_t* window,
                                                  worm_ui_nuklear_compose_state_t* state);
