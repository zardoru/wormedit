#include "ui/nuklear/audio/audio_slicer_panel.h"

#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/ui_metrics.h"
#include "ui/nuklear/render/theme.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace wormedit::ui {
namespace {

struct division_choice_t {
    const char* label;
    std::uint32_t division;
};
constexpr std::array divisions{
    division_choice_t{"1/1", 1}, division_choice_t{"1/2", 2}, division_choice_t{"1/4", 4},
    division_choice_t{"1/8", 8}, division_choice_t{"1/16", 16}, division_choice_t{"1/32", 32},
    division_choice_t{"1/3", 3}, division_choice_t{"1/6", 6}, division_choice_t{"1/12", 12},
    division_choice_t{"1/24", 24}, division_choice_t{"1/48", 48}, division_choice_t{"1/64", 64}};
constexpr int division_columns = 6;
constexpr int division_rows = (static_cast<int>(divisions.size()) + division_columns - 1) / division_columns;

template <std::size_t Capacity>
void edit_text(nk_context* context, std::string& value, nk_plugin_filter filter) {
    std::array<char, Capacity> buffer{};
    const auto shown = std::string_view{value}.substr(0, Capacity - 1);
    std::ranges::copy(shown, buffer.begin());
    nk_edit_string_zero_terminated(context, NK_EDIT_FIELD, buffer.data(), static_cast<int>(buffer.size()), filter);
    if (std::string_view{buffer.data()} != shown) value = buffer.data();
}

void render_tempo(nk_context* context, audio_slicer_settings_t& draft) {
    constexpr std::array<const char*, 2> sources{"Chart tempo", "Typed tempo"};
    nk_layout_row_dynamic(context, metrics::control_default, 1);
    const int chosen = chrome::Segmented{.labels = sources.data(), .count = static_cast<int>(sources.size()),
        .selected = std::to_underlying(draft.tempo),
        .tooltip = "Chart tempo cuts on the chart's own grid, through every BPM change and stop."}.render(context);
    draft.tempo = static_cast<audio_slicer_tempo_t>(chosen);
    if (draft.tempo != audio_slicer_tempo_t::typed) return;
    nk_layout_row_template_begin(context, metrics::control_default);
    nk_layout_row_template_push_static(context, 32.0f);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_static(context, 84.0f);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
    nk_label(context, "BPM", NK_TEXT_LEFT);
    edit_text<32>(context, draft.bpm, nk_filter_float);
    nk_label(context, "Offset (s)", NK_TEXT_RIGHT);
    edit_text<32>(context, draft.offset, nk_filter_float);
}

void render_divisions(nk_context* context, audio_slicer_settings_t& draft) {
    std::array<const char*, divisions.size()> labels{};
    std::ranges::transform(divisions, labels.begin(), &division_choice_t::label);
    const auto current = std::ranges::find(divisions, draft.division, &division_choice_t::division);
    const int chosen = current == divisions.end() ? -1 : static_cast<int>(current - divisions.begin());
    const auto picked = chrome::ChipGrid{.labels = labels.data(), .count = static_cast<int>(labels.size()),
        .chosen = chosen, .columns = division_columns}.render(context);
    if (picked.chosen >= 0) draft.division = divisions[static_cast<std::size_t>(picked.chosen)].division;
}

void render_option(nk_context* context, const char* label, const char* tooltip, bool& value, bool enabled = true) {
    const chrome::Checkbox box{.label = label, .state = value && enabled ? chrome::CheckState::on : chrome::CheckState::off,
                               .tooltip = tooltip, .enabled = enabled};
    if (box.render(context)) value = !value;
}

void render_options(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft) {
    nk_layout_row_dynamic(context, metrics::control_compact, 2);
    const auto& placement = view.placement;
    const bool cuts_stem = placement.in_stem && draft.place_in_chart;
    render_option(context, "Skip silence", "Silent slices get no file and no event.", draft.skip_silence);
    render_option(context, "Reuse repeats",
                  cuts_stem ? "A stem cut where it plays has no files to share."
                            : "Slices that sound the same share one file. Suits an instrument whose notes always sound alike.", draft.reuse_repeats, !cuts_stem);
    render_option(context, "Keep held notes whole",
                  "Cuts only where a sound starts, so a note that lasts several steps stays one slice.", draft.join_held);
    const auto* place = placement.in_stem
        ? "Splits the stem's own event in the chart and writes no files. Turn off to make sound files instead."
        : "Puts every slice at its place in the chart, in an empty BGM column. An event that plays the whole "
          "sound makes way for them.";
    render_option(context, placement.in_stem ? "Cut where it plays" : "Place in BGM",
                  placement.blocked.empty() ? place : placement.blocked.c_str(), draft.place_in_chart,
                  placement.blocked.empty());
}

auto screen_x(std::uint64_t frame, struct nk_rect bounds, const audio::waveform_viewport_t& viewport, float shift) -> float {
    return bounds.x + shift + static_cast<float>(
        (static_cast<double>(frame) - viewport.begin_frame) / viewport.frames_per_pixel);
}

void draw_cut(nk_command_buffer* canvas, struct nk_rect bounds, float x, nk_color color) {
    if (x >= bounds.x && x <= bounds.x + bounds.w)
        nk_stroke_line(canvas, x, bounds.y, x, bounds.y + bounds.h, 1.0f, color);
}

// Cuts closer than a few pixels fade, so a long view still shows the waveform.
auto cut_color(double cuts, const audio_slicer_view_t& view, const audio::waveform_viewport_t& viewport) -> nk_color {
    auto color = theme::ui(theme::UiColor::waveform_playhead);
    const auto frames = view.pieces.empty()
        ? (view.cut_frames.empty() ? 0.0 : static_cast<double>(view.cut_frames.back()))
        : static_cast<double>(view.pieces.back().end_frame);
    const auto spacing = cuts > 0 ? frames / cuts / viewport.frames_per_pixel : 0.0;
    color.a = static_cast<nk_byte>(std::clamp(spacing * 14.0, 36.0, 220.0));
    return color;
}

} // namespace

auto audio_slicer_controls_height(nk_context* context, const audio_slicer_view_t& view) -> float {
    const auto& pending = worm_ui_nuklear_audio_state().slicer_pending_draft;
    const auto tempo = pending ? pending->tempo : view.draft.tempo;
    const int default_rows = tempo == audio_slicer_tempo_t::typed ? 2 : 1;
    constexpr int compact_rows = 1 + division_rows + 2;
    const int rows = default_rows + compact_rows + 1 + 1;
    return static_cast<float>(default_rows) * metrics::control_default +
           static_cast<float>(compact_rows) * metrics::control_compact + metrics::row_text +
           metrics::control_primary + static_cast<float>(rows) * context->style.window.spacing.y;
}

void render_audio_slicer_controls(nk_context* context, const audio_slicer_view_t& view, audio_ui_window_t& action) {
    auto& pending = worm_ui_nuklear_audio_state().slicer_pending_draft;
    if (pending == view.draft) pending.reset();
    auto draft = pending.value_or(view.draft);

    nk_layout_row_dynamic(context, metrics::control_compact, 1);
    nk_label(context, "Slice into keysounds", NK_TEXT_LEFT);
    render_tempo(context, draft);
    render_divisions(context, draft);
    render_options(context, view, draft);
    if (draft == view.draft) pending.reset();
    else pending = std::move(draft);
    if (pending) action.audio_slicer = *pending;

    nk_layout_row_dynamic(context, metrics::row_text, 1);
    nk_label(context, view.message.c_str(), NK_TEXT_LEFT);
    nk_layout_row_dynamic(context, metrics::control_primary, 1);
    const bool enabled = !pending && view.can_slice && view.plan_key;
    const auto* label = view.slice_label.empty() ? "Slice" : view.slice_label.c_str();
    if (chrome::button_label(context, label, chrome::ButtonKind::primary, enabled)) action.audio_slicer = *view.plan_key;
}

void draw_audio_slicer_fills(nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                             const audio::waveform_viewport_t& viewport, float shift) {
    if (viewport.frames_per_pixel <= 0) return;
    auto silence = theme::ui(theme::UiColor::background);
    silence.a = 190;
    auto repeat = theme::ui(theme::UiColor::selected);
    repeat.a = 46;
    for (const auto& piece : view.pieces) {
        if (piece.kind == audio_slicer_piece_kind_t::sound) continue;
        const auto left = std::max(bounds.x, screen_x(piece.begin_frame, bounds, viewport, shift));
        const auto right = std::min(bounds.x + bounds.w, screen_x(piece.end_frame, bounds, viewport, shift));
        if (right <= left) continue;
        nk_fill_rect(canvas, nk_rect(left, bounds.y, right - left, bounds.h), 0.0f,
                     piece.kind == audio_slicer_piece_kind_t::silence ? silence : repeat);
    }
}

void draw_audio_slicer_cuts(nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                            const audio::waveform_viewport_t& viewport, float shift) {
    if (viewport.frames_per_pixel <= 0) return;
    if (view.pieces.empty()) {
        const auto color = cut_color(static_cast<double>(view.cut_frames.size()), view, viewport);
        for (const auto frame : view.cut_frames) draw_cut(canvas, bounds, screen_x(frame, bounds, viewport, shift), color);
        return;
    }
    const auto color = cut_color(static_cast<double>(view.pieces.size()), view, viewport);
    for (const auto& piece : view.pieces)
        if (piece.begin_frame) draw_cut(canvas, bounds, screen_x(piece.begin_frame, bounds, viewport, shift), color);
}

auto audio_slicer_piece_at(const audio_slicer_view_t& view, std::uint64_t frame, std::uint64_t total_frames)
    -> std::optional<audio_slicer_piece_t> {
    if (frame >= total_frames) return std::nullopt;
    if (!view.pieces.empty()) {
        const auto after = std::ranges::upper_bound(view.pieces, frame, {}, &audio_slicer_piece_t::begin_frame);
        if (after == view.pieces.begin() || std::prev(after)->end_frame <= frame) return std::nullopt;
        return *std::prev(after);
    }
    const auto after = std::ranges::upper_bound(view.cut_frames, frame);
    return audio_slicer_piece_t{.begin_frame = after == view.cut_frames.begin() ? 0 : *std::prev(after),
                                .end_frame = after == view.cut_frames.end() ? total_frames : *after};
}

} // namespace wormedit::ui
