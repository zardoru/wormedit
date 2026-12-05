#pragma once

#include "wormedit/nuklear_config.h"
#include "ui/nuklear/app/frontend_frame.h"

namespace wormedit::ui::nuklear::frontend {

// Retains the menu's pointer ownership across later widgets in this frame.
struct MenuPointerCapture {
    explicit MenuPointerCapture(nk_context* current);
    ~MenuPointerCapture();
    MenuPointerCapture(const MenuPointerCapture&) = delete;
    auto operator=(const MenuPointerCapture&) -> MenuPointerCapture& = delete;
    void capture();

private:
    nk_context* context{};
    struct nk_mouse original{};
    bool captured{};
};

bool menu_owns_input();
bool is_menu_open();
auto has_help_dialog() -> bool;
void service_native_menu(const workspace_view_t& view, workspace_action_t& action);
void render_title_bar(const wormedit::ui::workspace_view_t* view,
                             wormedit::ui::workspace_action_t* action);
void render_about(const wormedit::ui::workspace_view_t& view);
void render_first_run(const wormedit::ui::workspace_view_t& view, wormedit::ui::workspace_action_t& action);
void reset_frontend_menus(bool headless);

} // namespace wormedit::ui::nuklear::frontend
