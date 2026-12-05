#include "ui/nuklear/app/frontend_compose_input.h"

namespace wormedit::ui::nuklear::frontend {
namespace {

struct compose_input_state_t {
    const compose_input_occlusion_scope_t* occlusion{};
};

compose_input_state_t input_state;

} // namespace

compose_input_occlusion_scope_t::compose_input_occlusion_scope_t(const compose_view_t& view, bool occluded)
    : view_(occluded ? &view : nullptr), previous_(input_state.occlusion) {
    if (view_) input_state.occlusion = this;
}

compose_input_occlusion_scope_t::~compose_input_occlusion_scope_t() {
    input_state.occlusion = previous_;
}

bool is_compose_input_occluded(const compose_view_t& view) {
    for (auto* scope = input_state.occlusion; scope; scope = scope->previous_) {
        if (scope->view_ == &view) return true;
    }
    return false;
}

} // namespace wormedit::ui::nuklear::frontend
