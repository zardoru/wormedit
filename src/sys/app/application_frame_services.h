#pragma once

#include "sys/app/application_edit_inputs.h"
#include "sys/app/frame_demand.h"
#include "sys/app/frontend_event_batch.h"

#include "sys/metadata/metadata_asset_runtime.h"
#include "sys/metadata/metadata_drop_state.h"
#include "sys/resources/resource_job_state.h"
#include "sys/resources/sound_drop_transaction.h"
#include "sys/project/workspace_edit_feedback.h"

#include <wormedit/core/workspace.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct WormWindow;

namespace wormedit::sys {
namespace runtime { class rendered_audio_export_t; }

// Returns false after receiving a window close or quit event.
auto poll_frontend_events(WormWindow& window, frontend_event_batch_t& batch, const frontend_event_inputs_t& environment,
                          bool offer_audio_project_drop, std::string& pending_chart_project_path,
                          sound_drop_transaction_t& sound_drop_transaction,
                          std::vector<sound_drop_batch_t>& pending_resource_batches) -> bool;

void poll_application_jobs(runtime::metadata_asset_t& metadata_assets,
                           runtime::resource_copy_t& resource_copy,
                           runtime::output_group_export_t& output_group_export,
                           runtime::rendered_audio_export_t& rendered_audio,
                           document_history_t& history,
                           workspace_controller_t& workspace,
                           const std::filesystem::path& asset_base);

auto compose_frame_delta_seconds(std::uint64_t& last_ticks) -> double;

void rebind_workspace_after_edit(workspace_controller_t& workspace, document_history_t& history,
                                 notification_sink_t notifications,
                                 workspace_edit_feedback_t& feedback);

// The refresh period of the display the window is on, or 0 when SDL does not know it.
[[nodiscard]] auto display_refresh_period_ns(SDL_Window* window) -> std::uint64_t;

// Shows each following frame for at least `minimum_ns`; 0 lifts the limit. Only the Metal backend can.
void set_minimum_presentation(SDL_Window* window, std::uint64_t minimum_ns);

// Renders and presents. A continuous demand (or a pending presentation) also keeps
// the vsync/5 ms cadence here, and an inactive window sleeps here. Returns true when
// the frame was idle and the caller should call wait_for_next_frame() once the frame is
// accounted.
[[nodiscard]] auto render_application_frame(WormWindow& window, std::uint64_t frame_start_ns,
                                            const frame_demand_t& demand) -> bool;

// Call after the frame is fully accounted when render_application_frame() returned true:
// sleeps until input, wake_event_loop() or the demand's deadline (capped by idle_limit_ns).
void wait_for_next_frame(const frame_demand_t& demand);

} // namespace wormedit::sys
