#pragma once

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>
#include <SDL3/SDL.h>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <utility>

class nuklear_event_harness_t;
class workspace_action_snapshot_t;
namespace wormedit {
class timing_lane_pseudonote_outcome_t;
namespace ui { struct compose_input_window_t; }
namespace sys {
struct compose_scene_cache_t;
struct application_command_state_t;
struct frontend_workspace_view_t;
} // namespace sys

namespace test {

// A real Compose session. Keep the projection, controllers and frontend together so
// tests of a single input need only their own part of the session.
struct t422_fixture_t {
private:
    struct frontend_t;
    std::unique_ptr<frontend_t> frontend_;
public:
    document_history_t history;
    workspace_bind_outcome_t binding;
    std::optional<editor_interaction_state_t> interaction;
    notification_center_t notifications;
    notification_sink_t sink{notifications};
    sys::compose_scene_cache_t& cache;
    sys::application_command_state_t& application;
    sys::frontend_workspace_view_t& flattened;
    nuklear_event_harness_t& harness;

    explicit t422_fixture_t(song_document_t song);
    ~t422_fixture_t();
    void project(const timing_lane_pseudonote_outcome_t* stage = nullptr);
    auto dispatch(const workspace_action_snapshot_t& snapshot) -> std::string;
    auto dispatch_action(ui::compose_input_window_t action) -> std::string;
};

void expect_t422(bool condition, std::source_location source = std::source_location::current());
auto t422_song(bool occupied_target = false, bool target_missing_in_second_measure = false)
    -> song_document_t;
auto t422_note(document_history_t& history, std::uint64_t id) -> note_t*;
auto t422_lane_press(t422_fixture_t& fixture, SDL_Keymod modifiers) -> std::string;
auto t422_native_bytes(const song_document_t& song) -> std::string;
auto t422_note_screen_center(t422_fixture_t& fixture, std::uint64_t note_id)
    -> std::optional<std::pair<float, float>>;
auto t424_song() -> wormedit::song_document_t;
auto placement_point(t422_fixture_t& f, std::uint64_t row, std::uint64_t lane)
    -> std::pair<float, float>;
void placement_press(t422_fixture_t& f, std::pair<float, float> point);
void placement_release(t422_fixture_t& f, std::pair<float, float> point);
auto timing_pointer(t422_fixture_t& f, wormedit::timing_lane_kind_t lane, std::uint64_t row,
                    double lane_fraction = .5) -> std::pair<float, float>;
auto make_timing_placement_song(bool cuts) -> song_document_t;

} // namespace test
} // namespace wormedit
