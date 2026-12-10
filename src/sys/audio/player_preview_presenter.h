#pragma once

#include <wormedit/core/vocabulary.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

namespace wormedit {
struct document_history_t;
class export_cut_axis_t;
namespace ui {
struct player_preview_view_t;
} // namespace ui
namespace visual {
class image_job_t;
class video_frame_job_t;
} // namespace visual
} // namespace wormedit

namespace wormedit::sys {

// Owns revision caches and decoded resources behind one retained player-preview
// view. It deliberately has no Nuklear or SDL renderer dependency, so another
// frontend can consume the same player_preview_view_t boundary.
class player_preview_presenter_t {
  public:
    player_preview_presenter_t();
    ~player_preview_presenter_t();

    player_preview_presenter_t(player_preview_presenter_t&&) noexcept;
    auto operator=(player_preview_presenter_t&&) noexcept -> player_preview_presenter_t&;
    player_preview_presenter_t(const player_preview_presenter_t&) = delete;
    auto operator=(const player_preview_presenter_t&) -> player_preview_presenter_t& = delete;

    void populate(wormedit::ui::player_preview_view_t& view, const document_history_t& history,
                  std::optional<chart_id_t> selected_chart, bool visible,
                  const player_preview_settings_t& settings, std::uint64_t sample_frame, std::uint32_t sample_rate,
                  const std::filesystem::path& project_directory
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
                  ,
                  visual::image_job_t& image_job
#endif
#if defined(WORMEDIT_HAS_VIDEO_DECODER)
                  ,
                  visual::video_frame_job_t& video_job
#endif
                  // Compose's export-cut axis, so the field collapses cuts as Compose does.
                  , std::shared_ptr<const export_cut_axis_t> cut_axis = {}
    );

  private:
    struct impl_t;
    std::unique_ptr<impl_t> impl_;
};

} // namespace wormedit::sys
