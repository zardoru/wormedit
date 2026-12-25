#include "ui/nuklear/audio/audio_slicer_panel.h"

#include "ui/frontend/audio_slices_view.h"
#include "ui/nuklear/audio/audio_cut_editor.h"
#include "ui/nuklear/audio/audio_midi_controls.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window.h"
#include "ui/nuklear/audio/audio_waveform_axis.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/chrome/ui_metrics.h"
#include "ui/nuklear/render/theme.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

void render_tempo_source(nk_context* context, audio_slicer_settings_t& draft) {
    constexpr std::array<const char*, 3> sources{"Chart tempo", "Typed tempo", "MIDI notes"};
    nk_layout_row_dynamic(context, metrics::control_default, 1);
    const int chosen = chrome::Segmented{.labels = sources.data(), .count = static_cast<int>(sources.size()),
        .selected = std::to_underlying(draft.tempo),
        .tooltip = "Chart tempo cuts on the chart's own grid, through every BPM change and stop.\n"
                   "MIDI notes cuts a recording of the notes in a MIDI file, and plays them as the file does."}.render(context);
    draft.tempo = static_cast<audio_slicer_tempo_t>(chosen);
}

void render_typed_tempo(nk_context* context, audio_slicer_settings_t& draft) {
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
    render_option(context, "Skip silence", "Silent slices get no sound and no event.", draft.skip_silence);
    render_option(context, "Reuse repeats",
                  cuts_stem ? "A stem cut where it plays stays one sound."
                            : "Slices that sound the same become one sound. Suits an instrument whose notes always sound alike.", draft.reuse_repeats, !cuts_stem);
    render_option(context, "Keep held notes whole",
                  view.has_placed_cuts ? "Your own cuts all stay."
                                       : "Cuts only where a sound starts, so a note that lasts several steps stays one slice.",
                  draft.join_held, !view.has_placed_cuts);
    const auto* place = placement.in_stem
        ? "Splits the stem's own event in the chart, and the stem stays one sound. Turn off to make a sound of every slice instead."
        : "Puts every slice at its place in the chart, in an empty BGM column. An event that plays the whole "
          "sound makes way for them.";
    render_option(context, placement.in_stem ? "Cut where it plays" : "Place in BGM",
                  placement.blocked.empty() ? place : placement.blocked.c_str(), draft.place_in_chart,
                  placement.blocked.empty());
    render_option(context, "Keep the lead-in",
                  cuts_stem ? "A stem always plays what comes before Start."
                            : "What sounds before Start, such as a reverse reverb, becomes a slice that plays just ahead of the first beat.\n"
                              "Off: it is left out.",
                  draft.keep_lead_in, !cuts_stem);
}

// Where the phrase goes in the chart, and how far apart its notes are recorded.
void render_midi_layout(nk_context* context, audio_slicer_settings_t& draft) {
    constexpr std::array<const char*, 3> tails{"1 beat", "2", "4"};
    constexpr std::array<std::uint32_t, 3> tail_beats{1, 2, 4};
    nk_layout_row_template_begin(context, metrics::control_default);
    nk_layout_row_template_push_static(context, 96.0f);
    nk_layout_row_template_push_static(context, 56.0f);
    nk_layout_row_template_push_static(context, 84.0f);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
    nk_label(context, "From measure", NK_TEXT_LEFT);
    const auto measure_cell = nk_widget_bounds(context);
    edit_text<8>(context, draft.start_measure, nk_filter_decimal);
    if (nuklear::tooltip::hovered(context, measure_cell))
        nuklear::tooltip::text(context, "The measure where the MIDI file starts, numbered as in the chart. Empty: the first.");
    nk_label(context, "Tail", NK_TEXT_RIGHT);
    const auto current = std::ranges::find(tail_beats, draft.tail_beats) - tail_beats.begin();
    const int chosen = chrome::Segmented{.labels = tails.data(), .count = static_cast<int>(tails.size()),
        .selected = static_cast<int>(current),
        .tooltip = "Silence after each recorded note, so a long release or echo stays with its note.\n"
                   "Choose it before you save the notes to record."}.render(context);
    draft.tail_beats = tail_beats[static_cast<std::size_t>(chosen)];
}

void render_midi_options(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft) {
    const auto& blocked = view.placement.blocked;
    nk_layout_row_dynamic(context, metrics::control_compact, 2);
    render_option(context, "Overlap quick repeats",
                  "Gives a note that repeats before its sound is over another WAV ID, so neither cuts the other off.",
                  draft.overlap_repeats);
    render_option(context, "Place in BGM",
                  blocked.empty() ? "Puts every note of the MIDI file at its place in the chart, in empty BGM columns."
                                  : blocked.c_str(), draft.place_in_chart, blocked.empty());
}

// The grid's cuts, less those that joined or silent pieces make needless.
auto proposed_cuts(const audio_slicer_view_t& view) -> std::vector<std::uint64_t> {
    if (view.pieces.empty()) return view.cut_frames;
    std::vector<std::uint64_t> frames;
    for (const auto& piece : view.pieces)
        if (piece.begin_frame > view.start_frame) frames.push_back(piece.begin_frame);
    return frames;
}

// A dotted line; where neighbours are only pixels apart, just its ends, so the waveform stays readable.
void draw_proposed_cut(nk_command_buffer* canvas, struct nk_rect bounds, float x, bool is_crowded) {
    if (x < bounds.x || x > bounds.x + bounds.w) return;
    constexpr float dot = 5.0f;
    constexpr float gap = 5.0f;
    constexpr float tick = 7.0f;
    const auto color = chrome::with_alpha(theme::ui(theme::UiColor::waveform_playhead), 150);
    const auto bottom = bounds.y + bounds.h;
    if (is_crowded) {
        nk_stroke_line(canvas, x, bounds.y, x, bounds.y + tick, 1.0f, color);
        nk_stroke_line(canvas, x, bottom - tick, x, bottom, 1.0f, color);
        return;
    }
    for (auto y = bounds.y; y < bottom; y += dot + gap)
        nk_stroke_line(canvas, x, y, x, std::min(y + dot, bottom), 1.0f, color);
}

void draw_proposed_cuts(nk_command_buffer* canvas, struct nk_rect bounds, std::span<const std::uint64_t> frames,
                        const audio_waveform_axis_t& axis) {
    constexpr double crowded_pixels = 9.0;
    if (frames.empty()) return;
    const auto spacing = static_cast<double>(frames.back()) / static_cast<double>(frames.size()) / axis.viewport.frames_per_pixel;
    for (const auto frame : frames)
        draw_proposed_cut(canvas, bounds, axis.x_of(frame), spacing < crowded_pixels);
}

// The grid that cuts snap to, as solid lines behind the beats. Left out where it is too fine to read.
void draw_snap_lines(nk_command_buffer* canvas, struct nk_rect bounds, std::span<const std::uint64_t> frames,
                     const audio_waveform_axis_t& axis) {
    constexpr double minimum_line_pixels = 6.0;
    if (frames.size() < 2 || axis.viewport.frames_per_pixel <= 0) return;
    const auto spacing = static_cast<double>(frames.back() - frames.front()) / static_cast<double>(frames.size() - 1);
    if (spacing / axis.viewport.frames_per_pixel < minimum_line_pixels) return;
    const auto color = chrome::with_alpha(theme::ui(theme::UiColor::text_muted), 70);
    for (auto frame = std::ranges::lower_bound(frames, axis.frame_at(bounds.x)); frame != frames.end(); ++frame) {
        const auto x = axis.x_of(*frame);
        if (x > bounds.x + bounds.w) break;
        nk_stroke_line(canvas, x, bounds.y, x, bounds.y + bounds.h, 1.0f, color);
    }
}

// Every how many lines to draw one, so that drawn lines stay at least `minimum` pixels apart.
auto line_stride(double spacing_pixels, double minimum) -> std::uint64_t {
    std::uint64_t stride = 1;
    while (spacing_pixels * static_cast<double>(stride) < minimum && stride < 65'536) stride *= 2;
    return stride;
}

void draw_measure_label(nk_context* context, nk_command_buffer* canvas, struct nk_rect bounds, float x,
                        const audio_grid_view_t& grid, std::uint64_t measure_number) {
    std::array<char, 24> label{};
    const auto number = static_cast<unsigned long long>(measure_number);
    const auto length = grid.bms_measure_labels ? std::snprintf(label.data(), label.size(), "#%03llu", number - 1)
                                                : std::snprintf(label.data(), label.size(), "M%llu", number);
    const auto* font = context->style.font;
    nk_draw_text(canvas, nk_rect(x + 4.0f, bounds.y + 2.0f, 56.0f, font->height), label.data(), length, font,
                 nk_rgba(0, 0, 0, 0), chrome::text_faint());
}

// Turns the grid's proposals into cuts of the sound's own, or takes those away again.
void render_cut_buttons(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action, bool enabled) {
    const auto& slicer = view.slicer;
    const auto request = [&](std::vector<std::uint64_t> cuts) {
        action.audio_slicer = audio_cuts_edit_t{view.selected_resource_id, view.document_revision, std::move(cuts)};
    };
    nk_layout_row_dynamic(context, metrics::control_compact, 3);
    if (chrome::Button{.label = "Apply proposed cuts",
            .tooltip = "The dotted lines are only a proposal. This makes them cuts of the sound's own, to move, add and remove by hand.",
            .enabled = enabled && !slicer.has_placed_cuts && !slicer.cut_frames.empty()}.render(context))
        request(proposed_cuts(slicer));
    if (chrome::Button{.label = "Clear cuts", .tooltip = "Removes the sound's own cuts and goes back to the grid's.",
            .enabled = enabled && slicer.has_placed_cuts}.render(context)) request({});
    const auto* skip = slicer.can_move_start()
        ? "For a recording with a gap in front of its first note: moves Start, and the cuts with it, so that the note "
          "begins on the grid line before it. Choose a grid that note can be on first.\n"
          "A reverse reverb in front of the note is not taken for it, and is kept as the lead-in."
        : "The cuts of this stem hold it in place.";
    if (chrome::Button{.label = "Skip gap in front", .tooltip = skip,
            .enabled = enabled && slicer.can_move_start() && slicer.aligned_start_frame.has_value()}.render(context))
        action.audio_slicer = audio_cut_editor_t::with_start(view, *slicer.aligned_start_frame);
}

} // namespace

auto audio_slicer_controls_height(nk_context* context, const audio_slicer_view_t& view) -> float {
    const auto& pending = worm_ui_nuklear_audio_state().slicer_pending_draft;
    const auto tempo = pending ? pending->tempo : view.draft.tempo;
    const auto spacing = context->style.window.spacing.y;
    if (tempo == audio_slicer_tempo_t::midi) {
        constexpr int own_rows = 6;
        return 3.0f * metrics::control_default + audio_midi_files_height() + metrics::control_compact + metrics::row_text +
               metrics::control_primary + static_cast<float>(own_rows + audio_midi_file_rows) * spacing;
    }
    const int default_rows = tempo == audio_slicer_tempo_t::typed ? 2 : 1;
    constexpr int compact_rows = division_rows + 4;
    const int rows = default_rows + compact_rows + 1 + 1;
    return static_cast<float>(default_rows) * metrics::control_default +
           static_cast<float>(compact_rows) * metrics::control_compact + metrics::row_text +
           metrics::control_primary + static_cast<float>(rows) * spacing;
}

void render_audio_slicer_controls(nk_context* context, const audio_slices_view_t& audio, audio_ui_window_t& action) {
    const auto& view = audio.slicer;
    auto& pending = worm_ui_nuklear_audio_state().slicer_pending_draft;
    if (pending == view.draft) pending.reset();
    auto draft = pending.value_or(view.draft);

    render_tempo_source(context, draft);
    const bool uses_midi = draft.tempo == audio_slicer_tempo_t::midi;
    std::optional<audio_slicer_action_t> midi_file;
    if (uses_midi) {
        midi_file = render_audio_midi_files(context, view);
        render_typed_tempo(context, draft);
        render_midi_layout(context, draft);
        render_midi_options(context, view, draft);
    } else {
        if (draft.tempo == audio_slicer_tempo_t::typed) render_typed_tempo(context, draft);
        render_divisions(context, draft);
        render_options(context, view, draft);
    }
    if (draft == view.draft) pending.reset();
    else pending = std::move(draft);
    if (pending) action.audio_slicer = *pending;
    if (midi_file) action.audio_slicer = std::move(midi_file);
    if (!uses_midi) render_cut_buttons(context, audio, action, !pending);

    nk_layout_row_dynamic(context, metrics::row_text, 1);
    nk_label(context, view.message.c_str(), NK_TEXT_LEFT);
    nk_layout_row_dynamic(context, metrics::control_primary, 1);
    const bool enabled = !pending && view.can_slice && view.plan_key;
    const auto* label = view.slice_label.empty() ? "Slice" : view.slice_label.c_str();
    if (chrome::button_label(context, label, chrome::ButtonKind::primary, enabled)) action.audio_slicer = *view.plan_key;
}

void draw_audio_slicer_fills(nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                             const audio_waveform_axis_t& axis) {
    if (axis.viewport.frames_per_pixel <= 0) return;
    auto silence = theme::ui(theme::UiColor::background);
    silence.a = 190;
    auto repeat = theme::ui(theme::UiColor::selected);
    repeat.a = 46;
    const auto lead_in = chrome::with_alpha(theme::ui(theme::UiColor::waveform_playhead), 34);
    const auto color_of = [&](audio_slicer_piece_kind_t kind) {
        return kind == audio_slicer_piece_kind_t::silence ? silence : kind == audio_slicer_piece_kind_t::lead_in ? lead_in : repeat;
    };
    const auto first_played = view.pieces.empty() ? view.start_frame : std::min(view.start_frame, view.pieces.front().begin_frame);
    if (const auto start = std::min(bounds.x + bounds.w, axis.x_of(first_played)); first_played && start > bounds.x)
        nk_fill_rect(canvas, nk_rect(bounds.x, bounds.y, start - bounds.x, bounds.h), 0.0f, silence);
    for (const auto& piece : view.pieces) {
        if (piece.kind == audio_slicer_piece_kind_t::sound) continue;
        const auto left = std::max(bounds.x, axis.x_of(piece.begin_frame));
        const auto right = std::min(bounds.x + bounds.w, axis.x_of(piece.end_frame));
        if (right <= left) continue;
        nk_fill_rect(canvas, nk_rect(left, bounds.y, right - left, bounds.h), 0.0f, color_of(piece.kind));
    }
}

void draw_audio_slicer_cuts(nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                            const audio_waveform_axis_t& axis) {
    if (axis.viewport.frames_per_pixel <= 0) return;
    if (!view.has_placed_cuts) draw_proposed_cuts(canvas, bounds, proposed_cuts(view), axis);
}

void draw_audio_grid(nk_context* context, nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                     const audio_waveform_axis_t& axis) {
    const auto& grid = view.grid;
    draw_snap_lines(canvas, bounds, view.snap_frames, axis);
    if (axis.viewport.frames_per_pixel <= 0 || grid.frames_per_measure <= 0) return;
    constexpr double minimum_line_pixels = 12.0;
    constexpr double minimum_label_pixels = 64.0;
    const auto measure_pixels = grid.frames_per_measure / axis.viewport.frames_per_pixel;
    const bool shows_beats = measure_pixels / 4.0 >= minimum_line_pixels;
    const auto stride = line_stride(measure_pixels, minimum_line_pixels);
    const auto label_stride = line_stride(measure_pixels, minimum_label_pixels);
    const auto beat_color = chrome::with_alpha(theme::ui(theme::UiColor::text_muted), 120);
    const auto measure_color = chrome::with_alpha(theme::ui(theme::UiColor::text_muted), 210);
    for (const auto& line : grid.lines) {
        const bool starts_measure = line.measure_number != 0;
        if (starts_measure ? (line.measure_number - 1) % stride != 0 : !shows_beats) continue;
        const auto x = axis.x_of(line.frame);
        if (x < bounds.x) continue;
        if (x > bounds.x + bounds.w) break;
        nk_stroke_line(canvas, x, bounds.y, x, bounds.y + bounds.h, 1.0f, starts_measure ? measure_color : beat_color);
        if (starts_measure && (line.measure_number - 1) % label_stride == 0)
            draw_measure_label(context, canvas, bounds, x, grid, line.measure_number);
    }
}

auto audio_slicer_piece_at(const audio_slicer_view_t& view, std::uint64_t frame, std::uint64_t total_frames)
    -> std::optional<audio_slicer_piece_t> {
    if (frame >= total_frames) return std::nullopt;
    if (!view.pieces.empty()) {
        const auto after = std::ranges::upper_bound(view.pieces, frame, {}, &audio_slicer_piece_t::begin_frame);
        if (after == view.pieces.begin() || std::prev(after)->end_frame <= frame) return std::nullopt;
        return *std::prev(after);
    }
    if (frame < view.start_frame) return std::nullopt;
    const auto after = std::ranges::upper_bound(view.cut_frames, frame);
    return audio_slicer_piece_t{.begin_frame = after == view.cut_frames.begin() ? view.start_frame : *std::prev(after),
                                .end_frame = after == view.cut_frames.end() ? total_frames : *after};
}

} // namespace wormedit::ui
