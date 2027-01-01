#pragma once

#include "sys/commands/shortcut_rows.h"

#include <filesystem>

namespace wormedit {
class notification_sink_t;

namespace ui {
struct options_action_t;
struct options_view_t;
}

namespace sys {

struct options_runtime_t;
struct program_preferences_runtime_t;

class shortcut_editor_t {
public:
    void load_profile(const program_preferences_runtime_t&, command_registry_t&, const notification_sink_t&);
    void refill_view(ui::options_view_t&, const options_runtime_t&, const command_registry_t&);
    [[nodiscard]] auto handle_action(const ui::options_action_t&, const options_runtime_t&,
                                     const notification_sink_t&) -> bool;
    // A completed or canceled capture consumes the whole frame's key batch.
    void consume_capture(std::vector<ui::shortcut_event_t>&, command_registry_t&,
                         const program_preferences_runtime_t&, const notification_sink_t&);
    void cancel_capture();

private:
    [[nodiscard]] static auto profile_path(const program_preferences_runtime_t&) -> std::filesystem::path;
    static void remap_and_save(command_registry_t&, const command_id_t&, const shortcut_chord_t&,
                               const program_preferences_runtime_t&, const notification_sink_t&);

    shortcut_rows_projection_t rows_;
    std::optional<command_id_t> capture_;
};

} // namespace sys
} // namespace wormedit
