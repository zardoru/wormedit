#pragma once

#include "sys/audio/compose_spectrogram.h"
#include "ui/frontend/compose.h"

#include <wormedit/core/task_graph.h>

#include <atomic>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <vector>

namespace wormedit::audio {
struct display_row_table_t;
struct waveform_t;
struct decoded_source_binding_t;
class decoded_source_registry_t;
}

namespace wormedit::sys {

struct compose_audio_analysis_bin_t {
    compose_spectrum_t spectrum{};
    std::array<std::array<float, 2>, 3> peaks{};
    std::array<std::array<float, 2>, 3> rms{};
    // Each filtered band's signed value at the bin's first frame: the sample curve drawn when
    // one bin holds one frame.
    std::array<std::array<float, 2>, 3> samples{};
};

// Filter-bank analysis of one song binding. The whole-song analysis uses wide bins; a detail
// analysis covers only the frames around the viewport, with bins as fine as the zoom asks for.
struct compose_audio_analysis_t {
    // Source frames [begin_frame, end_frame) cut into bins of frames_per_bin.
    struct range_t {
        std::uint64_t begin_frame{};
        std::uint64_t end_frame{};
        std::uint64_t frames_per_bin{};
        [[nodiscard]] auto is_covering(std::uint64_t begin, std::uint64_t end) const noexcept -> bool {
            return begin_frame <= begin && end <= end_frame;
        }
        auto operator==(const range_t&) const -> bool = default;
    };
    // The whole song, with bins wide enough to keep the bin count bounded.
    [[nodiscard]] static auto from(audio::decoded_source_registry_t& sources,
                                   const audio::decoded_source_binding_t& binding,
                                   std::stop_token stop, std::atomic<unsigned>* progress = nullptr)
        -> std::shared_ptr<const compose_audio_analysis_t>;
    // One range; the filters settle on the frames just before it first.
    [[nodiscard]] static auto from(audio::decoded_source_registry_t& sources,
                                   const audio::decoded_source_binding_t& binding, range_t range,
                                   std::stop_token stop, std::atomic<unsigned>* progress = nullptr)
        -> std::shared_ptr<const compose_audio_analysis_t>;
    // Rows read `detail` where it covers them and this analysis elsewhere.
    void populate_view(ui::compose_view_t& view, const audio::display_row_table_t& table,
                       ui::compose_audio_analysis_mode_t mode,
                       const compose_audio_analysis_t* detail = nullptr) const;
    [[nodiscard]] auto query(double begin_seconds, double end_seconds) const
        -> std::optional<compose_audio_analysis_bin_t>;
    [[nodiscard]] auto is_covering(double begin_seconds, double end_seconds) const noexcept -> bool;
    // Each filtered band's signed value at a source frame, interpolated between one-frame bins.
    [[nodiscard]] auto sample_at(double frame, std::size_t band) const
        -> std::optional<std::array<float, 2>>;

    std::uint32_t sample_rate{};
    std::uint64_t begin_frame{};
    std::uint64_t end_frame{};
    // The level (a compose_spectrum_level_t code) only 1% of band readings exceed: the loud end
    // of the spectrogram's colours, so each song uses the whole scale.
    std::uint8_t spectrum_reference{};
    std::uint64_t frames_per_bin{};
    std::vector<compose_audio_analysis_bin_t> bins;
};

struct compose_onset_analysis_t;

// Marks the screen rows holding an onset of the song's visible frames, found the way beat-fit
// snapping finds them (`spectral` once it is ready), so the marks are the snap targets.
// Cut-axis displays get none.
void populate_compose_onset_view(ui::compose_view_t& view, const audio::display_row_table_t& table,
                                 const audio::waveform_t& waveform, const compose_onset_analysis_t* spectral);

// The detail pass around the viewport: its latest result, the range of the latest pass (kept
// after a failure, so it is retried only once the view moves on), and the pass running now.
struct compose_audio_detail_job_t {
    std::shared_ptr<const compose_audio_analysis_t> result;
    std::optional<compose_audio_analysis_t::range_t> range;
    task_graph_handle_t worker;
    std::optional<task_id_t> task;
};

} // namespace wormedit::sys
