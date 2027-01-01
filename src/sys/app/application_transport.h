#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace wormedit {
struct audio_preferences_t;
class notification_sink_t;
struct program_preferences_t;
class task_scheduler_t;
namespace audio {
class audition_session_t;
class object_audition_controller_t;
class preview_session_t;
class preview_transport_bridge_t;
}
namespace ui { struct options_action_t; }
namespace sys {
struct application_command_state_t;
struct editor_views_t;
struct frame_demand_t;
struct options_runtime_t;
struct project_audio_sources_t;
struct project_session_t;
class sdl_audition_output_t;
class sdl_preview_output_t;
namespace runtime { struct chart_preview_t; class waveform_analysis_t; }

class application_transport_t {
public:
    application_transport_t(project_session_t&, application_command_state_t&, editor_views_t&,
                            notification_sink_t&);
    ~application_transport_t();

    void initialize(const audio_preferences_t&, options_runtime_t&);
    void bind_commands();
    void reconcile_sources();
    void refresh_options_request(const ui::options_action_t&, options_runtime_t&);
    void service_frame(const program_preferences_t&, options_runtime_t&, std::uint64_t expected_presentation_ns);
    void set_keysound_budget(std::size_t mib);
    auto sync_hitsound_monitoring(bool enabled) -> std::string;
    void apply_audio_preferences(const audio_preferences_t&);
    void close_outputs();
    void cancel_background_work();

    // Every frame while something sounds, and nothing otherwise.
    [[nodiscard]] auto frame_demand() const -> frame_demand_t;
    [[nodiscard]] auto selected_waveform_rate() const -> std::optional<std::uint32_t>;

    // Borrowed inputs for the audition dispatcher, tap clock and frame projection.
    auto sources() -> project_audio_sources_t&;
    auto waveform() -> runtime::waveform_analysis_t&;
    auto preview_state() -> runtime::chart_preview_t&;
    auto preview_bridge() -> audio::preview_transport_bridge_t&;
    auto preview_output() -> sdl_preview_output_t&;
    auto preview_session() -> audio::preview_session_t&;
    auto audition_session() -> audio::audition_session_t&;
    auto object_audition() -> audio::object_audition_controller_t&;
    auto audition_output() -> sdl_audition_output_t&;
    auto probe_scheduler() -> task_scheduler_t&;

private:
    struct implementation_t;
    std::unique_ptr<implementation_t> impl_;
};

} // namespace sys
} // namespace wormedit
