#pragma once

#include "wormedit/nuklear_config.h"

namespace wormedit::ui {
struct compose_view_t;
}

// What the parts of the Compose canvas draw with.
struct ComposePaintContext {
    struct nk_context* context;
    const wormedit::ui::compose_view_t* view;
    struct nk_command_buffer* canvas;
    struct nk_rect viewport;
    struct nk_rect rail;
    // How far down the scrolling content is drawn to land on whole pixels, 0 while it stands
    // still. compose_scroll_scope_t shows it that much higher again.
    float scroll_shift{};
};
