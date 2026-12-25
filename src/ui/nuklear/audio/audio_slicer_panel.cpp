#include "ui/nuklear/audio/audio_slicer_panel.h"

#include "ui/frontend/audio_slices_view.h"
#include "ui/nuklear/audio/audio_cut_editor.h"
#include "ui/nuklear/audio/audio_midi_controls.h"
#include "ui/nuklear/audio/audio_setting_fields.h"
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
#include <functional>
#include <initializer_list>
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

void render_tempo_source(nk_context* context, audio_slicer_settings_t& draft) {
    constexpr std::array<const char*, 3> sources{"Chart tempo", "Typed tempo", "MIDI notes"};
    nk_layout_row_dynamic(context, metrics::control_default, 1);
    const int chosen = chrome::Segmented{.labels = sources.data(), .count = static_cast<int>(sources.size()),
        .selected = std::to_underlying(draft.tempo),
        .tooltip = "Chart tempo cuts on the chart's own grid, through every BPM change and stop.\n"
                   "MIDI notes cuts where the notes of a MIDI file are."}.render(context);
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
    edit_setting_text<32>(context, draft.bpm, nk_filter_float);
    nk_label(context, "Offset (s)", NK_TEXT_RIGHT);
    edit_setting_text<32>(context, draft.offset, nk_filter_float);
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

void render_piece_options(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft) {
    nk_layout_row_dynamic(context, metrics::control_compact, 1);
    const bool cuts_stem = view.cuts_stem();
    render_setting_checkbox(context, "Skip silence", "Silent slices get no sound and no event.", draft.skip_silence);
    render_setting_checkbox(context, "Keep held notes whole",
                  view.has_placed_cuts ? "Your own cuts all stay."
                                       : "Cuts only where a sound starts, so a note that lasts several steps stays one slice.",
                  draft.join_held, !view.has_placed_cuts);
    render_setting_checkbox(context, "Reuse repeats",
                  cuts_stem ? "A stem that is cut stays one sound."
                            : "Slices that sound the same become one sound. Suits an instrument whose notes always sound alike.", draft.reuse_repeats, !cuts_stem);
    render_setting_checkbox(context, "Keep the lead-in",
                  cuts_stem ? "A stem always plays what comes before Start."
                            : "What sounds before Start, such as a reverse reverb, becomes a slice that plays just ahead of the first beat.\n"
                              "Off: it is left out.",
                  draft.keep_lead_in, !cuts_stem);
}

void render_result_kind(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft) {
    constexpr std::array<const char*, 2> kinds{"Cut the stem", "Make sounds"};
    const bool has_choice = view.placement.offers_stem;
    nk_layout_row_dynamic(context, metrics::control_default, 1);
    const auto chosen = chrome::Segmented{.labels = kinds.data(), .count = static_cast<int>(kinds.size()),
        .selected = draft.makes_sounds || !has_choice ? 1 : 0,
        .tooltip = has_choice
            ? "Cut the stem: the chart plays parts of the one recording, and every copy you draw comes down cut.\n"
              "Make sounds: every slice becomes a sound, and repeats share one. An export writes a WAV for each."
            : "Make sounds: every slice becomes a sound, and repeats share one. An export writes a WAV for each.\n"
              "Cut the stem: only in a BMSON chart, which can play parts of one recording.",
        .unavailable = has_choice ? -1 : 0}.render(context);
    if (has_choice) draft.makes_sounds = chosen == 1;
}

void render_place_checkbox(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft,
                           const char* label, const char* tooltip) {
    const auto& blocked = view.placement.blocked;
    nk_layout_row_dynamic(context, metrics::control_compact, 1);
    render_setting_checkbox(context, label, blocked.empty() ? tooltip : blocked.c_str(), draft.place_in_chart, blocked.empty());
}

void render_placement(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft) {
    render_result_kind(context, view, draft);
    const bool is_single = view.placement.copies == 1;
    if (view.cuts_stem())
        render_place_checkbox(context, view, draft, is_single ? "Also cut the copy in the chart" : "Also cut the copies in the chart",
            "Splits the stem's own events where it plays. Off: only the copies you draw from now on are cut.");
    else if (view.placement.offers_stem || view.placement.copies || !view.placement.blocked.empty())
        render_place_checkbox(context, view, draft, is_single ? "Also replace the copy in the chart" : "Also replace the copies in the chart",
            "Puts the slices where the chart plays the whole sound now. Off: draw the sound in Compose to place them.");
    else
        render_place_checkbox(context, view, draft, "Place in BGM from the first measure",
            "Nothing in the chart plays this sound yet. Puts its slices in an empty BGM column, from the start of the chart "
            "on. Off: draw the sound in Compose to place them.");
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

constexpr float message_height = 48.0f; // three lines

auto stacked_height(const nk_context* context, std::initializer_list<float> rows) -> float {
    return std::ranges::fold_left(rows, static_cast<float>(rows.size()) * context->style.window.spacing.y, std::plus{});
}

void render_line_up_button(nk_context* context, const audio_slicer_view_t& slicer, audio_ui_window_t& action, bool enabled) {
    if (!chrome::Button{.label = "Line up first note",
            .tooltip = "Changes the offset, so that the first note of the MIDI file is where the sound's first note is heard.",
            .enabled = enabled && !slicer.midi.aligned_offset.empty()}.render(context)) return;
    auto draft = slicer.draft;
    draft.offset = slicer.midi.aligned_offset;
    action.audio_slicer = std::move(draft);
}

void render_skip_gap_button(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action, bool enabled) {
    const auto& slicer = view.slicer;
    const auto* tooltip = slicer.can_move_start()
        ? "For a recording with a gap in front of its first note: moves Start, and the cuts with it, so that the note "
          "begins on the grid line before it. Choose a grid that note can be on first.\n"
          "A reverse reverb in front of the note is not taken for it, and is kept as the lead-in."
        : "The cuts of this stem hold it in place.";
    if (chrome::Button{.label = "Skip gap in front", .tooltip = tooltip,
            .enabled = enabled && slicer.can_move_start() && slicer.aligned_start_frame.has_value()}.render(context))
        action.audio_slicer = audio_cut_editor_t::with_start(view, *slicer.aligned_start_frame);
}

} // namespace

void render_audio_cut_buttons(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action) {
    const auto& slicer = view.slicer;
    const bool enabled = !worm_ui_nuklear_audio_state().slicer_pending_draft;
    const auto request = [&](std::vector<std::uint64_t> cuts) {
        action.audio_slicer = audio_cuts_edit_t{view.selected_resource_id, view.document_revision, std::move(cuts)};
    };
    if (slicer.has_placed_cuts) {
        if (chrome::Button{.label = "Clear cuts", .tooltip = "Removes your own cuts and goes back to the proposed ones. The chart stays as it is.",
                .enabled = enabled}.render(context)) request({});
    } else if (chrome::Button{.label = "Edit cuts by hand",
                   .tooltip = "Turns the dotted lines into cuts of your own, to move, add and remove on the waveform.\n"
                              "The chart changes only with the large button above.",
                   .enabled = enabled && !slicer.cut_frames.empty()}.render(context)) {
        request(proposed_cuts(slicer));
    }
    if (slicer.draft.cuts_whole_part()) render_line_up_button(context, slicer, action, enabled);
    else render_skip_gap_button(context, view, action, enabled);
}

auto audio_slicer_form_t::from(const audio_slices_view_t& view) -> audio_slicer_form_t {
    auto& pending = worm_ui_nuklear_audio_state().slicer_pending_draft;
    if (pending == view.slicer.draft) pending.reset();
    return audio_slicer_form_t{view, pending.value_or(view.slicer.draft)};
}

auto audio_slicer_form_t::heights(const nk_context* context) const -> heights_t {
    constexpr auto field = metrics::control_default;
    constexpr auto compact = metrics::control_compact;
    const auto grid = stacked_height(context, {compact, compact});
    static_assert(division_rows == 2);
    const auto tempo = stacked_height(context, {field});
    const auto midi = tempo + stacked_height(context, {field, field, metrics::row_text, field});
    const auto source = records_notes() ? midi
                      : draft_.cuts_whole_part() ? midi + stacked_height(context, {field})
                      : draft_.tempo == audio_slicer_tempo_t::typed ? tempo + stacked_height(context, {field}) + grid
                                                                    : tempo + grid;
    const auto options = records_notes() ? stacked_height(context, {field, field, field, field, field, field})
                                                      : stacked_height(context, {compact, compact, compact, compact});
    const auto placement = stacked_height(context, {compact, field});
    return {.source = source, .options = options,
            .result = placement + stacked_height(context, {message_height, metrics::control_primary})};
}

void audio_slicer_form_t::render_source(nk_context* context, audio_ui_window_t& action) {
    render_tempo_source(context, draft_);
    if (draft_.tempo == audio_slicer_tempo_t::midi)
        if (auto file = render_audio_midi_files(context, view_.slicer, draft_)) action.audio_slicer = std::move(file);
    if (draft_.tempo != audio_slicer_tempo_t::chart) render_typed_tempo(context, draft_);
    if (draft_.cuts_whole_part()) render_audio_chord_setting(context, draft_);
    else if (draft_.tempo != audio_slicer_tempo_t::midi) render_divisions(context, draft_);
}

void audio_slicer_form_t::render_options(nk_context* context) {
    if (records_notes()) render_audio_midi_settings(context, draft_);
    else render_piece_options(context, view_.slicer, draft_);
}

void audio_slicer_form_t::render_result(nk_context* context, audio_ui_window_t& action) {
    const auto& slicer = view_.slicer;
    if (records_notes()) render_audio_midi_placement(context, draft_);
    else render_placement(context, slicer, draft_);
    auto& pending = worm_ui_nuklear_audio_state().slicer_pending_draft;
    if (draft_ == slicer.draft) pending.reset();
    else pending = draft_;
    // A file that was just chosen goes first; the settings follow in the next frame.
    if (pending && !action.audio_slicer) action.audio_slicer = *pending;

    nk_layout_row_dynamic(context, message_height, 1);
    nk_label_wrap(context, slicer.message.c_str());
    nk_layout_row_dynamic(context, metrics::control_primary, 1);
    const bool enabled = !pending && slicer.can_slice && slicer.plan_key;
    const auto* label = slicer.slice_label.empty() ? "Slice" : slicer.slice_label.c_str();
    if (chrome::button_label(context, label, chrome::ButtonKind::primary, enabled)) action.audio_slicer = *slicer.plan_key;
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
