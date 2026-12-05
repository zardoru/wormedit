#include "ui/nuklear/app/frontend_frame_timing.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/frontend/runtime.h"
#include "ui/nuklear/app/sdl_backend.h"
#include "ui/nuklear/chrome/chrome.h"

#include <algorithm>
#include <array>
#include <span>
#include <vector>

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;

namespace {
struct frontend_frame_timing_state_t {
    bool frame_timing_visible{};
    std::vector<float> points;
    wormedit::ui::frame_timing_view_t timer;
};
frontend_frame_timing_state_t frame_timing_state;
} // namespace

bool frontend::frame_timing_visible() { return frame_timing_state.frame_timing_visible; }
void frontend::set_frame_timing_visible(bool visible) { frame_timing_state.frame_timing_visible = visible; }

struct GpuWorkSection {
    const char* heading;
    bool available;
    wormedit::ui::frame_gpu_work_view_t latest;
    std::span<const wormedit::ui::frame_gpu_work_stats_view_t> stats;
};

static void render_gpu_work_section(const wormedit::ui::frame_timing_view_t& timer,
                                    const GpuWorkSection& section) {
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, 1);
    nk_label(ui_context(), section.heading, NK_TEXT_LEFT);
    const std::array latest{section.latest.vertices,
        section.latest.indices, section.latest.draw_calls, section.latest.clip_rect_changes,
        section.latest.texture_switches};
    for (std::size_t metric = 0; metric < timer.gpu_work.size(); ++metric) {
        const auto summary = section.stats[metric];
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, 1);
        if (!section.available || summary.count == 0)
            nk_labelf(ui_context(), NK_TEXT_LEFT, "  %s: N/A", timer.gpu_work_names[metric].data());
        else
            nk_labelf(ui_context(), NK_TEXT_LEFT, "  %s: last %llu, avg %.0f, p99 %.0f",
                timer.gpu_work_names[metric].data(), static_cast<unsigned long long>(latest[metric]),
                summary.average, summary.p99);
    }
}

// The panel draws in its own pass, so its GPU work is reported on its own and
// never folded into the application's numbers.
static void render_gpu_work_summary(const wormedit::ui::frame_timing_view_t& timer) {
    render_gpu_work_section(timer, {"GPU work - application (excludes this panel):",
        timer.gpu_work_available, timer.gpu_work_latest, timer.gpu_work});
    render_gpu_work_section(timer, {"GPU work - this panel only:",
        timer.diagnostic_gpu_work_available, timer.diagnostic_gpu_work_latest,
        timer.diagnostic_gpu_work});
}

// nk_chart_begin keeps the themed background and plot bounds; one polyline
// replaces NK_CHART_LINES' per-point line segments and filled point markers.
static void render_frame_time_graph(const wormedit::ui::frame_timing_view_t& timer) {
    nk_layout_row_dynamic(ui_context(), 90, 1);
    const auto count = timer.frame_ms.size();
    const auto maximum_ms = static_cast<float>(count == 0 ? 1.0 : std::max(1.0,
        *std::ranges::max_element(timer.frame_ms)));
    if (!nk_chart_begin(ui_context(), NK_CHART_LINES, static_cast<int>(count), 0.0f, maximum_ms))
        return;
    const auto& chart = ui_context()->current->layout->chart;
    const float step = count == 0 ? 0.0f : chart.w / static_cast<float>(count);
    auto& points = frame_timing_state.points;
    points.reserve(2 * timer.frame_ms.capacity());
    points.resize(2 * count);
    for (std::size_t i = 0; i < count; ++i) {
        const float ratio = static_cast<float>(timer.frame_ms[i]) / maximum_ms;
        points[2 * i] = chart.x + step * static_cast<float>(i);
        points[2 * i + 1] = chart.y + chart.h - ratio * chart.h;
    }
    if (count >= 2)
        nk_stroke_polyline(nk_window_get_canvas(ui_context()), points.data(), static_cast<int>(count),
                           1.0f, chart.slots[0].color);
    nk_chart_end(ui_context());
}

void frontend::render_frame_timing_overlay(int width, int height) {
    if (!frame_timing_state.frame_timing_visible) return;
    auto& timer = frame_timing_state.timer;
    worm_ui_frame_timing_view(timer);
    const float panel_width = std::min(480.0f, static_cast<float>(width));
    const float panel_height = std::min(720.0f, static_cast<float>(height) - 42.0f);
    auto bounds = nk_rect(static_cast<float>(width) - panel_width, 42, panel_width, panel_height);
    if (const auto* retained = nk_window_find(ui_context(), "Frame timing")) {
        bounds.x = std::clamp(retained->bounds.x, 0.0f, static_cast<float>(width) - panel_width);
        bounds.y = std::clamp(retained->bounds.y, 42.0f,
            std::max(42.0f, static_cast<float>(height) - panel_height));
        nk_window_set_bounds(ui_context(), "Frame timing", bounds);
    }
    // Drawn in a diagnostic pass so its GPU work is reported apart from the application's.
    const wormedit::ui::nuklear::diagnostic_window_scope_t diagnostic{ui_context()};
    if (nk_begin(ui_context(), "Frame timing",
                 bounds,
                 NK_WINDOW_BORDER | NK_WINDOW_MOVABLE | NK_WINDOW_TITLE)) {
        const auto frame = timer.frame;
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, 1);
        if (frame.cpu_count == 0)
            nk_labelf(ui_context(), NK_TEXT_LEFT, "Last %zu frames: avg %.3f ms, p99 %.3f ms",
                      frame.count, frame.average_ms, frame.p99_ms);
        else nk_labelf(ui_context(), NK_TEXT_LEFT, "Last %zu frames: avg %.3f ms, p99 %.3f ms (cpu p99 %.3f)",
                       frame.count, frame.average_ms, frame.p99_ms, frame.cpu_p99_ms);
        render_frame_time_graph(timer);
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, 1);
        if (timer.heap_allocations_available)
            nk_labelf(ui_context(), NK_TEXT_LEFT,
                "Projection new: %llu / %llu bytes (avg %.1f, p99 %.0f)",
                static_cast<unsigned long long>(timer.projection_heap_allocations_latest),
                static_cast<unsigned long long>(timer.projection_heap_bytes_latest),
                timer.projection_heap_allocations.average,
                timer.projection_heap_allocations.p99);
        else nk_label(ui_context(), "Projection new: unavailable (allocation hook inactive)", NK_TEXT_LEFT);
        render_gpu_work_summary(timer);
        for (std::size_t i = 0; i < timer.phases.size(); ++i) {
            const auto summary = timer.phases[i];
            nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, 1);
            if (summary.count == 0) nk_labelf(ui_context(), NK_TEXT_LEFT, "%s: N/A", timer.phase_names[i].data());
            else if (summary.cpu_count == 0)
                nk_labelf(ui_context(), NK_TEXT_LEFT, "%s: avg %.3f ms, p99 %.3f ms",
                          timer.phase_names[i].data(), summary.average_ms, summary.p99_ms);
            else nk_labelf(ui_context(), NK_TEXT_LEFT, "%s: avg %.3f ms, p99 %.3f ms (cpu p99 %.3f)",
                           timer.phase_names[i].data(), summary.average_ms, summary.p99_ms, summary.cpu_p99_ms);
        }
    }
    nk_end(ui_context());
}
