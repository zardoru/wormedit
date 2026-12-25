#pragma once

#include <wormedit/core/vocabulary.h>

#include <cstdint>
#include <optional>

namespace wormedit::ui {

struct audio_playhead_view_t;

// Where the shown sound plays from next. It runs along while the sound plays. Pausing leaves it there;
// a sound that is over, or that something else stopped, puts it back where playing began.
class audio_playhead_t {
  public:
    // Each frame: `playing` is what plays of `sound`, null while it is quiet. Another sound starts at its beginning.
    void follow(asset_id_t sound, const audio_playhead_view_t* playing);
    void place(std::uint64_t frame);
    void pause() { is_settled_ = true; }
    // Takes note that playing goes on from here, and says from which frame.
    [[nodiscard]] auto resume() -> std::uint64_t;
    [[nodiscard]] auto frame() const -> std::uint64_t { return frame_; }
    [[nodiscard]] auto is_playing() const -> bool { return playing_from_.has_value(); }

  private:
    asset_id_t sound_;
    std::uint64_t frame_{};
    std::uint64_t origin_{};
    std::optional<std::uint64_t> playing_from_;
    std::optional<std::uint64_t> resumed_at_;
    bool is_settled_{}; // placed or paused: what still plays does not move it
};

} // namespace wormedit::ui
