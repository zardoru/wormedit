#pragma once
#include "ui/nuklear/compose/compose_ui_window.h"
#include "ui/frontend/common.h"
#include "ui/frontend/compose.h"
#include "ui/frontend/project.h"
#include "ui/frontend/timing_preview.h"
struct nk_context;
struct nk_rect;

bool compose_note_menu_open();
bool compose_note_menu_consumed();
void begin_compose_note_menu_frame();
void reset_compose_note_menu();
void prepare_compose_note_menu(const wormedit::ui::compose_view_t*, bool active, bool focused,
                               wormedit::ui::compose_ui_window_t*);
void dismiss_compose_note_popup(nk_context*);
void process_compose_note_menu(nk_context*, const wormedit::ui::compose_view_t&, wormedit::ui::compose_ui_window_t&,
                               struct nk_rect viewport, double input_right, bool focused);

// The submenu contract is independently bounded and safe for frontend-only callers.
inline bool worm_ui_nuklear_note_layer_window_valid(const wormedit::ui::compose_view_t* view) {
    if (!view || view->semantic_layers.note_menu.rows.size() > wormedit::ui::note_layer_window_limit ||
        (view->semantic_layers.note_menu.rows.size() && view->semantic_layers.note_menu.rows.empty()) ||
        view->semantic_layers.note_menu.total_count > 100'000 ||
        view->semantic_layers.note_menu.first_row > view->semantic_layers.note_menu.total_count) return false;
    if (view->semantic_layers.note_menu.rows.size() > view->semantic_layers.note_menu.total_count - view->semantic_layers.note_menu.first_row)
        return false;
    for (size_t index = 0; index < view->semantic_layers.note_menu.rows.size(); ++index)
        if (!view->semantic_layers.note_menu.rows[index].layer_id) return false;
    return true;
}
