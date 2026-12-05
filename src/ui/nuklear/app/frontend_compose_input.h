#pragma once

namespace wormedit::ui {

struct compose_view_t;

namespace nuklear::frontend {

// Occlusion belongs to the renderer and applies only while the view is in use.
class compose_input_occlusion_scope_t {
public:
    explicit compose_input_occlusion_scope_t(const compose_view_t& view, bool occluded = true);
    ~compose_input_occlusion_scope_t();
    compose_input_occlusion_scope_t(const compose_input_occlusion_scope_t&) = delete;
    auto operator=(const compose_input_occlusion_scope_t&) -> compose_input_occlusion_scope_t& = delete;

private:
    friend bool is_compose_input_occluded(const compose_view_t& view);

    const compose_view_t* view_;
    const compose_input_occlusion_scope_t* previous_;
};

bool is_compose_input_occluded(const compose_view_t& view);

} // namespace nuklear::frontend
} // namespace wormedit::ui
