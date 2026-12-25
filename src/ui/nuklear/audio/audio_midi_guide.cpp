#include "ui/nuklear/audio/audio_midi_guide.h"

#include "ui/frontend/audio_slices_view.h"
#include "ui/nuklear/audio/audio_sound_selection.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/nuklear/chrome/scroll_group.h"
#include "ui/nuklear/chrome/text_layout.h"
#include "ui/nuklear/chrome/ui_metrics.h"
#include "ui/nuklear/render/theme.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wormedit::ui {
namespace {

// The buttons under a step. The others are in the settings above.
enum class step_buttons_t : std::uint8_t { none, import_recording, import_part };

struct guide_step_t {
    const char* title;
    std::string detail;
    bool is_done{};
    step_buttons_t buttons{step_buttons_t::none};
};

struct guide_t {
    [[nodiscard]] static auto from(const audio_slices_view_t& view) -> guide_t;

    const char* needs;
    std::vector<guide_step_t> steps;
};

auto selected_name(const audio_slices_view_t& view) -> std::string {
    const auto sound = std::ranges::find(view.sound_rows, view.selected_resource_id, &sound_row_view_t::resource_id);
    return view.has_selected_asset && sound != view.sound_rows.end() ? sound->name : std::string{};
}

auto save_step(const audio_midi_view_t& midi) -> guide_step_t {
    guide_step_t step{.title = "Save notes…", .is_done = !midi.saved_name.empty() && !midi.is_saved_outdated};
    if (step.is_done) step.detail = "Saved as " + midi.saved_name + ".";
    else if (midi.is_saved_outdated)
        step.detail = "The settings above changed since you saved " + midi.saved_name + ". Save the notes again.";
    else step.detail = "Writes a new MIDI file with each different note once, spaced out. What to record says which notes count as different.";
    return step;
}

auto recording_steps(const audio_slices_view_t& view) -> std::vector<guide_step_t> {
    const auto& midi = view.slicer.midi;
    const bool has_file = !midi.summary.empty();
    const auto name = selected_name(view);
    return {
        {.title = "Choose MIDI…", .detail = has_file ? midi.summary : "The part of one instrument, exported from your DAW.",
         .is_done = has_file},
        save_step(midi),
        {.title = "Record it in your DAW",
         .detail = "Load the saved file on the same instrument, at " + view.slicer.draft.bpm +
                   " BPM. Render it to one WAV, from the start of the file until the last note has faded."},
        {.title = "Bring the WAV back",
         .detail = name.empty() ? "Import it here. If the project has it already, select it in Sounds."
                                : "Import it here. If the project has it already, select it in Sounds. Selected now: " + name,
         .buttons = step_buttons_t::import_recording},
        {.title = "Check and slice",
         .detail = "The recording shows here with a dotted line at every note. The large button above slices it there, "
                   "and the slices play the whole part."}};
}

auto part_steps(const audio_slices_view_t& view) -> std::vector<guide_step_t> {
    const auto& midi = view.slicer.midi;
    const bool has_file = !midi.summary.empty();
    const auto name = selected_name(view);
    return {
        {.title = "Select the part", .detail = view.has_selected_asset ? name + ". If this is not the part, select another sound."
                                                   : "One instrument as the song plays it. Select it in Sounds, or import it here.",
         .is_done = view.has_selected_asset,
         .buttons = view.has_selected_asset ? step_buttons_t::none : step_buttons_t::import_part},
        {.title = "Choose MIDI…", .detail = has_file ? midi.summary
                                                     : "The notes of this part, exported from the same place in the song.",
         .is_done = has_file},
        {.title = "Line up the notes",
         .detail = "They show over the waveform. When they are early or late, click Line up first note or change the offset."},
        {.title = "Cut", .detail = "The large button above cuts the part where a note starts."}};
}

auto guide_t::from(const audio_slices_view_t& view) -> guide_t {
    if (view.slicer.draft.cuts_recorded_notes())
        return {.needs = "You need: a MIDI file of the part, and the instrument in a DAW to record it from. You need no sound yet.",
                .steps = recording_steps(view)};
    return {.needs = "You need: the finished part as a sound, such as a stem, and a MIDI file with its notes.",
            .steps = part_steps(view)};
}

// One row per step: its number, its title, and its text beside that or under it.
struct step_layout_t {
    static constexpr float number_width = 30.0f;
    static constexpr float title_width = 180.0f;

    [[nodiscard]] static auto from(const nk_context* context, float width) -> step_layout_t {
        constexpr float narrow = 560.0f;
        const bool is_stacked = width < narrow;
        const auto* font = context->style.font;
        return {.font = font, .line_height = font->height + 4.0f, .is_stacked = is_stacked,
                .text_x = is_stacked ? number_width : number_width + title_width,
                .text_width = std::max(60.0f, width - (is_stacked ? number_width : number_width + title_width))};
    }
    [[nodiscard]] auto wrap(std::string_view text) const -> std::vector<std::string> {
        return chrome::wrap_text(font, text, text_width);
    }
    [[nodiscard]] auto height_of(std::size_t lines) const -> float {
        return static_cast<float>(lines + (is_stacked ? 1 : 0)) * line_height;
    }

    const nk_user_font* font;
    float line_height;
    bool is_stacked;
    float text_x, text_width;
};

void draw_line(nk_command_buffer* canvas, const nk_user_font* font, float x, float y, float width, std::string_view text,
               nk_color color) {
    nk_draw_text(canvas, nk_rect(x, y, width, font->height), text.data(), static_cast<int>(text.size()), font,
                 nk_rgba(0, 0, 0, 0), color);
}

// The step's number in a ring, filled for the step to do now. A step that is done has a check mark.
void draw_step_number(nk_command_buffer* canvas, const nk_user_font* font, float x, float y, int number, bool is_done,
                      bool is_current) {
    const auto size = font->height + 2.0f;
    const auto ring = nk_rect(x, y - 1.0f, size, size);
    const auto muted = theme::ui(theme::UiColor::text_muted);
    if (is_done) {
        const auto middle = y + font->height * 0.5f;
        nk_stroke_line(canvas, x + 3.0f, middle, x + 7.0f, middle + 4.0f, 2.0f, muted);
        nk_stroke_line(canvas, x + 7.0f, middle + 4.0f, x + 14.0f, middle - 5.0f, 2.0f, muted);
        return;
    }
    if (is_current) nk_fill_circle(canvas, ring, theme::ui(theme::UiColor::selected));
    else nk_stroke_circle(canvas, ring, 1.0f, muted);
    const auto text = std::to_string(number);
    const auto width = chrome::text_width(font, text);
    draw_line(canvas, font, x + (size - width) * 0.5f, y, width + 1.0f, text,
              is_current ? theme::ui(theme::UiColor::selected_text) : muted);
}

void render_step(nk_context* context, const step_layout_t& layout, const guide_step_t& step, int number, bool is_current) {
    const auto lines = layout.wrap(step.detail);
    nk_layout_row_dynamic(context, layout.height_of(lines.size()), 1);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID) return;
    auto* canvas = nk_window_get_canvas(context);
    draw_step_number(canvas, layout.font, bounds.x, bounds.y, number, step.is_done, is_current);
    const auto muted = theme::ui(theme::UiColor::text_muted);
    draw_line(canvas, layout.font, bounds.x + layout.number_width, bounds.y, bounds.w - layout.number_width, step.title,
              is_current ? theme::ui(theme::UiColor::text_bright) : step.is_done ? muted : theme::ui(theme::UiColor::text));
    auto y = bounds.y + (layout.is_stacked ? layout.line_height : 0.0f);
    for (const auto& line : lines) {
        draw_line(canvas, layout.font, bounds.x + layout.text_x, y, layout.text_width, line,
                  is_current ? theme::ui(theme::UiColor::text) : muted);
        y += layout.line_height;
    }
}

void request_import(const audio_slices_view_t& view, audio_ui_window_t& action) {
    auto& known = worm_ui_nuklear_audio_state().sounds_before_guided_import.emplace();
    std::ranges::transform(view.sound_rows, std::back_inserter(known), &sound_row_view_t::resource_id);
    action.sound_import.pick_requested = true;
}

void render_step_buttons(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action,
                         const step_layout_t& layout, step_buttons_t buttons) {
    const bool records = buttons == step_buttons_t::import_recording;
    nk_layout_row_template_begin(context, metrics::control_default);
    nk_layout_row_template_push_static(context, layout.text_x - context->style.window.spacing.x);
    nk_layout_row_template_push_static(context, 150.0f);
    if (records) nk_layout_row_template_push_static(context, 170.0f);
    nk_layout_row_template_end(context);
    nk_spacer(context);
    const bool has_file = !view.slicer.midi.summary.empty();
    if (chrome::Button{.label = records ? "Import recording…" : "Import the part…",
            .tooltip = records && !has_file ? "Choose the MIDI file first." : "The imported sound is selected at once.",
            .enabled = has_file || !records}.render(context))
        request_import(view, action);
    if (records && chrome::Button{.label = "Use selected sound",
            .tooltip = "The sound selected in Sounds is the recording of the saved notes.",
            .enabled = has_file && view.has_selected_asset}.render(context))
        action.audio_slicer = audio_midi_recording_t{view.selected_resource_id};
}

// Once a sound arrives after a click on Import, it is the one to work with.
void take_imported_sound(const audio_slices_view_t& view, audio_ui_window_t& action) {
    auto& known = worm_ui_nuklear_audio_state().sounds_before_guided_import;
    if (!known || view.sound_rows.size() <= known->size()) return;
    const auto imported = std::ranges::find_if(view.sound_rows, [&](const auto& sound) {
        return !std::ranges::contains(*known, sound.resource_id);
    });
    if (view.sound_rows.size() > known->size() + 1 || imported == view.sound_rows.end()) {
        known.reset(); // several: only the author knows which
        return;
    }
    if (action.audio_slicer || !select_sound(view, imported->resource_id, action)) return;
    if (view.slicer.draft.cuts_recorded_notes()) action.audio_slicer = audio_midi_recording_t{imported->resource_id};
    known.reset();
}

} // namespace

auto needs_audio_midi_guide(const audio_slices_view_t& view) -> bool {
    const auto& slicer = view.slicer;
    if (slicer.draft.tempo != audio_slicer_tempo_t::midi) return false;
    return slicer.midi.summary.empty() || !view.has_selected_asset || slicer.midi.awaits_recording;
}

void render_audio_midi_guide(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action) {
    take_imported_sound(view, action);
    const auto guide = guide_t::from(view);
    const auto& window = context->style.window;
    const auto width = nk_window_get_content_region(context).w - 2.0f * window.group_padding.x - window.scrollbar_size.x;
    const auto layout = step_layout_t::from(context, width);
    const auto needs = chrome::wrap_text(layout.font, guide.needs, width);
    auto height = static_cast<float>(needs.size()) * (layout.line_height + window.spacing.y);
    for (const auto& step : guide.steps) {
        height += layout.height_of(layout.wrap(step.detail).size()) + window.spacing.y;
        if (step.buttons != step_buttons_t::none) height += metrics::control_default + window.spacing.y;
    }
    const auto available = layout::remaining_content_height(context, {.minimum = 60.0f});
    nk_layout_row_dynamic(context, std::min(available, height + 2.0f * window.group_padding.y + 1.0f), 1);
    if (!chrome::scroll_group_begin(context, "midi_guide", 0, height)) return;
    for (const auto& line : needs) {
        nk_layout_row_dynamic(context, layout.line_height, 1);
        nk_label_colored(context, line.c_str(), NK_TEXT_LEFT, theme::ui(theme::UiColor::text_bright));
    }
    const auto current = std::ranges::find(guide.steps, false, &guide_step_t::is_done);
    for (auto step = guide.steps.begin(); step != guide.steps.end(); ++step) {
        render_step(context, layout, *step, static_cast<int>(step - guide.steps.begin()) + 1, step == current);
        if (step->buttons != step_buttons_t::none) render_step_buttons(context, view, action, layout, step->buttons);
    }
    chrome::scroll_group_end(context);
}

} // namespace wormedit::ui
