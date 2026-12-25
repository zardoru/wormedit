#include "ui/nuklear/audio/audio_midi_controls.h"

#include "common/file_dialog.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/file_dialog_slot.h"
#include "ui/nuklear/chrome/ui_metrics.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_keyboard.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace wormedit::ui {
namespace {

file_dialog_slot_t open_picker, save_picker;
std::string opened_path, dialog_error;

constexpr SDL_DialogFileFilter midi_filter{"MIDI file", "mid;midi"};

template <file_dialog_slot_t& Picker>
void SDLCALL picked(void* generation, const char* const* paths, int) {
    Picker.complete(reinterpret_cast<std::uintptr_t>(generation), paths && paths[0] ? paths[0] : "",
                    paths ? "" : SDL_GetError(), paths && !paths[0]);
}

void show_open_dialog() {
    if (const auto generation = open_picker.begin())
        platform::show_open_file_dialog(picked<open_picker>, reinterpret_cast<void*>(static_cast<std::uintptr_t>(*generation)),
                                        SDL_GetKeyboardFocus(), &midi_filter, 1, nullptr, false);
}

// Suggests a name beside the open file: "lead.mid" gives "lead-notes.mid".
void show_save_dialog() {
    const auto suggested = opened_path.substr(0, opened_path.find_last_of('.')) + "-notes.mid";
    if (const auto generation = save_picker.begin())
        platform::show_save_file_dialog(picked<save_picker>, reinterpret_cast<void*>(static_cast<std::uintptr_t>(*generation)),
                                        SDL_GetKeyboardFocus(), &midi_filter, 1, suggested.c_str());
}

auto take_path(file_dialog_slot_t& picker) -> std::optional<std::string> {
    auto result = picker.take();
    if (!result) return std::nullopt;
    dialog_error = *result ? std::string{} : result->error().message;
    if (!*result || result->value().canceled || result->value().path.empty()) return std::nullopt;
    return std::move(result->value().path);
}

// File dialogs may leave the ending out.
auto with_midi_extension(std::string path) -> std::string {
    const std::string_view name = std::string_view{path}.substr(path.find_last_of("/\\") + 1);
    return name.contains('.') ? path : path + ".mid";
}

} // namespace

auto render_audio_midi_files(nk_context* context, const audio_slicer_view_t& view)
    -> std::optional<audio_slicer_action_t> {
    nk_layout_row_dynamic(context, metrics::control_default, 2);
    if (chrome::Button{.label = "Choose MIDI…",
            .tooltip = "The notes one instrument plays. All tracks of the file count as that instrument."}.render(context))
        show_open_dialog();
    if (chrome::Button{.label = "Save notes to record…",
            .tooltip = "Writes a MIDI file with every different note once. Play it with the instrument and record it.",
            .enabled = !view.midi_summary.empty()}.render(context))
        show_save_dialog();
    nk_layout_row_dynamic(context, metrics::row_text, 1);
    const auto* status = !dialog_error.empty() ? dialog_error.c_str()
        : view.midi_summary.empty() ? "Records each different note once and plays it for all." : view.midi_summary.c_str();
    nk_label(context, status, NK_TEXT_LEFT);
    if (auto path = take_path(open_picker)) {
        opened_path = *path;
        return audio_midi_open_t{std::move(*path)};
    }
    if (auto path = take_path(save_picker)) return audio_midi_save_t{with_midi_extension(std::move(*path))};
    return std::nullopt;
}

auto audio_midi_files_height() -> float { return metrics::control_default + metrics::row_text; }

} // namespace wormedit::ui
