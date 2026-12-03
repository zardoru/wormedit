#include "sys/audio/compose_audio_analysis.h"
#include "sys/audio/waveform_analysis_runtime.h"
#include "sys/audio/compose_spectrogram.h"
#include "sys/audio/compose_onset_analysis.h"
#include "sys/audio/whole_song_task.h"

#include "sys/compose/compose_onset_snap.h"
#include "sys/compose/compose_scroll_geometry.h"
#include "ui/frontend/compose.h"
#include <wormedit/audio/source_registry.h>
#include <wormedit/audio/aligned_waveform.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

namespace wormedit::sys {
namespace {

constexpr std::uint64_t maximum_bins = 16'384;
constexpr std::uint64_t minimum_frames_per_bin = 1'024;
// Two-pole bandpass at the geometric center. Transposed direct form II keeps two samples.
struct analysis_bandpass_t {
    static auto from(double low, double high, double rate) -> analysis_bandpass_t {
        // Prewarp both edges before the bilinear transform so the requested
        // half-power limits hold even for the bands close to Nyquist.
        const auto lower = std::tan(std::numbers::pi * low / rate);
        const auto upper = std::tan(std::numbers::pi * high / rate);
        const auto bandwidth = upper - lower;
        const auto center_squared = lower * upper;
        const auto scale = 1 / (1 + bandwidth + center_squared);
        return {bandwidth * scale, 2 * (center_squared - 1) * scale,
                (1 - bandwidth + center_squared) * scale};
    }
    auto process(double sample) -> double {
        const auto output = b * sample + state1;
        state1 = state2 - a1 * output;
        state2 = -b * sample - a2 * output;
        return output;
    }
    double b{}, a1{}, a2{}, state1{}, state2{};
};

// The low, mid and high bands drawn as filtered waveforms.
constexpr std::array filtered_range_hz{40., 250., 2500., 16000.};

struct analysis_filter_bank_t {
    explicit analysis_filter_bank_t(double rate) {
        for (std::size_t band = 0; band < filtered.size(); ++band)
            filtered[band].fill(analysis_bandpass_t::from(filtered_range_hz[band], filtered_range_hz[band + 1], rate));
    }

    void append_filtered(std::size_t channel, float sample) {
        for (std::size_t band = 0; band < filtered.size(); ++band) {
            const auto value = filtered[band][channel].process(sample);
            if (bin_frames == 0) samples[band][channel] = static_cast<float>(value);
            peaks[band][channel] = std::max(peaks[band][channel], static_cast<float>(std::abs(value)));
            filter_energy[band][channel] += value * value;
        }
    }

    void append_frame(std::span<const float, 2> stereo) {
        // Store channel energy rather than summing opposite-polarity channels.
        for (std::size_t channel = 0; channel < stereo.size(); ++channel) {
            const auto sample = std::isfinite(stereo[channel]) ? stereo[channel] : 0.0f;
            append_filtered(channel, sample);
        }
        ++bin_frames;
    }

    auto finish_bin() -> compose_audio_analysis_bin_t {
        compose_audio_analysis_bin_t result{.peaks = peaks, .samples = samples};
        for (std::size_t band = 0; band < filtered.size(); ++band)
            for (std::size_t channel = 0; channel < audio::output_channel_count; ++channel)
                result.rms[band][channel] = static_cast<float>(std::sqrt(filter_energy[band][channel] / bin_frames));
        peaks = {};
        filter_energy = {};
        bin_frames = 0;
        return result;
    }

    // Keep separate histories so stereo polarity never cancels spectral energy.
    using stereo_filters_t = std::array<analysis_bandpass_t, audio::output_channel_count>;
    using stereo_values_t = std::array<double, audio::output_channel_count>;
    std::array<stereo_filters_t, 3> filtered;
    std::array<stereo_values_t, 3> filter_energy{};
    std::array<std::array<float, audio::output_channel_count>, 3> peaks{};
    std::array<std::array<float, audio::output_channel_count>, 3> samples{};
    std::uint64_t bin_frames{};
};

// Frames before the range that run through the filters unbinned, so the lowest band has settled
// when the first bin starts.
constexpr std::uint64_t settling_frames = 16'384;

void merge_spectrum(compose_spectrum_t& result, const compose_spectrum_t& levels) {
    for (std::size_t band = 0; band < result.size(); ++band) result[band] = std::max(result[band], levels[band]);
}

// One analysis pass: the filter bank bins frames as they arrive, and the spectrogram's columns
// (ready half a window late) land in the bins holding their centres.
struct analysis_pass_t {
    analysis_pass_t(compose_audio_analysis_t& result, std::uint64_t warm_begin)
        : result(result), filters(result.sample_rate),
          // Several windows per bin once bins are wider than half a window, so none goes unseen.
          spectrogram(result.sample_rate, warm_begin,
                      result.begin_frame + spectrogram_hop(result.frames_per_bin) / 2,
                      spectrogram_hop(result.frames_per_bin)),
          warm_begin(warm_begin) {}

    // Columns no closer than 256 frames (the windows are far wider) nor further than half a short
    // window; bins finer than the spacing are interpolated between columns.
    static auto spectrogram_hop(std::uint64_t frames_per_bin) -> std::uint64_t {
        return std::clamp<std::uint64_t>(frames_per_bin, 256, compose_spectrogram_t::window_frames / 2);
    }

    void append_spectrum(std::span<const float, 2> stereo) {
        const auto column = spectrogram.append(stereo);
        if (!column || column->center_frame >= result.end_frame) return;
        const auto bin = static_cast<std::size_t>((column->center_frame - result.begin_frame) / result.frames_per_bin);
        if (spectra.size() <= bin) {
            spectra.resize(bin + 1);
            placed.resize(bin + 1);
        }
        merge_spectrum(spectra[bin], column->levels);
        placed[bin] = true;
    }

    // Bins between two columns blend them; bins before the first or after the last copy it.
    void fill_unplaced_spectra() {
        std::optional<std::size_t> previous;
        for (std::size_t bin = 0; bin < spectra.size(); ++bin) {
            if (!placed[bin]) continue;
            const auto from = previous.value_or(bin);
            for (auto gap = previous ? *previous + 1 : 0; gap < bin; ++gap) {
                const auto t = previous ? static_cast<float>(gap - from) / static_cast<float>(bin - from) : 1.0f;
                for (std::size_t band = 0; band < spectra[gap].size(); ++band)
                    spectra[gap][band] = static_cast<std::uint8_t>(std::lround(
                        spectra[from][band] + (spectra[bin][band] - spectra[from][band]) * t));
            }
            previous = bin;
        }
        if (previous) std::fill(spectra.begin() + static_cast<std::ptrdiff_t>(*previous) + 1, spectra.end(), spectra[*previous]);
    }

    // Feeds one decoded block's frames in [warm_begin, end) to the filters and spectrogram;
    // frames before the range only settle them.
    void append_block(const audio::decoded_audio_block_t& block) {
        const auto first = block.key.block_index * audio::maximum_read_frames;
        const auto from = warm_begin > first ? warm_begin - first : 0;
        const auto to = std::min<std::uint64_t>(block.frame_count, result.end_frame - first);
        for (auto i = from; i < to; ++i) {
            const std::span<const float, 2> stereo{block.interleaved_stereo.data() + i * 2, 2U};
            filters.append_frame(stereo);
            append_spectrum(stereo);
            if (first + i < result.begin_frame) {
                if (first + i + 1 == result.begin_frame) static_cast<void>(filters.finish_bin());
            } else if (filters.bin_frames == result.frames_per_bin) {
                result.bins.push_back(filters.finish_bin());
            }
        }
    }

    // Closes the last bin and runs silence past the end until every column is placed.
    void finish() {
        if (filters.bin_frames != 0) result.bins.push_back(filters.finish_bin());
        constexpr std::array<float, 2> silence{};
        while (spectrogram.next_center() < result.end_frame) append_spectrum(silence);
        spectra.resize(std::max(spectra.size(), result.bins.size()));
        placed.resize(spectra.size());
        fill_unplaced_spectra();
        for (std::size_t bin = 0; bin < result.bins.size() && bin < spectra.size(); ++bin)
            result.bins[bin].spectrum = spectra[bin];
        result.spectrum_reference = loud_reference();
    }

    auto loud_reference() const -> std::uint8_t {
        std::array<std::uint64_t, 256> histogram{};
        std::uint64_t readings{};
        for (const auto& bin : result.bins)
            for (const auto level : bin.spectrum) {
                ++histogram[level];
                ++readings;
            }
        auto above = readings / 100;
        for (auto code = histogram.size(); code-- > 0;) {
            if (histogram[code] > above) return static_cast<std::uint8_t>(code);
            above -= histogram[code];
        }
        return 0;
    }

    compose_audio_analysis_t& result;
    analysis_filter_bank_t filters;
    compose_spectrogram_t spectrogram;
    std::vector<compose_spectrum_t> spectra;
    std::vector<bool> placed;
    std::uint64_t warm_begin{};
};

void merge_bin(compose_audio_analysis_bin_t& result, const compose_audio_analysis_bin_t& bin) {
    merge_spectrum(result.spectrum, bin.spectrum);
    for (std::size_t band = 0; band < result.peaks.size(); ++band)
        for (std::size_t channel = 0; channel < audio::output_channel_count; ++channel) {
            result.peaks[band][channel] = std::max(result.peaks[band][channel], bin.peaks[band][channel]);
            result.rms[band][channel] = std::max(result.rms[band][channel], bin.rms[band][channel]);
        }
}

auto is_analyzable(const audio::decoded_source_binding_t& binding) -> bool {
    return binding.output_frame_count != 0 && binding.output_sample_rate > 2 * filtered_range_hz.back();
}

} // namespace

auto compose_audio_analysis_t::from(audio::decoded_source_registry_t& sources,
                                    const audio::decoded_source_binding_t& binding,
                                    std::stop_token stop, std::atomic<unsigned>* progress)
    -> std::shared_ptr<const compose_audio_analysis_t> {
    if (!is_analyzable(binding)) return {};
    const auto frames_per_bin = std::max(minimum_frames_per_bin,
        1 + (binding.output_frame_count - 1) / maximum_bins);
    return from(sources, binding, {0, binding.output_frame_count, frames_per_bin}, stop, progress);
}

auto compose_audio_analysis_t::from(audio::decoded_source_registry_t& sources,
                                    const audio::decoded_source_binding_t& binding, range_t range,
                                    std::stop_token stop, std::atomic<unsigned>* progress)
    -> std::shared_ptr<const compose_audio_analysis_t> {
    range.end_frame = std::min(range.end_frame, binding.output_frame_count);
    if (!is_analyzable(binding) || range.frames_per_bin == 0 || range.end_frame <= range.begin_frame)
        return {};
    auto result = std::make_shared<compose_audio_analysis_t>();
    result->sample_rate = binding.output_sample_rate;
    result->end_frame = range.end_frame;
    result->begin_frame = range.begin_frame;
    result->frames_per_bin = range.frames_per_bin;
    result->bins.reserve(1 + (range.end_frame - range.begin_frame - 1) / range.frames_per_bin);
    audio::decoded_block_cache_t blocks;
    const auto warm_begin = range.begin_frame - std::min(range.begin_frame, settling_frames);
    analysis_pass_t pass(*result, warm_begin);
    const auto first_block = warm_begin / audio::maximum_read_frames;
    const auto last_block = (range.end_frame - 1) / audio::maximum_read_frames;
    for (auto index = first_block; index <= last_block; ++index) {
        const audio::audio_block_key_t key{binding.source, index};
        if (stop.stop_requested() || !sources.decode_block_into(blocks, key)) return {};
        if (!blocks.with_block(key, [&](const auto& block) { pass.append_block(block); }))
            return {};
        if (progress)
            progress->store(static_cast<unsigned>(100.0 * (index - first_block + 1) / (last_block - first_block + 1)),
                            std::memory_order_relaxed);
    }
    pass.finish();
    return result;
}

auto compose_audio_analysis_t::is_covering(double begin_seconds, double end_seconds) const noexcept -> bool {
    const auto begin = begin_seconds * sample_rate;
    const auto end = end_seconds * sample_rate;
    return !bins.empty() && begin >= static_cast<double>(begin_frame) &&
        end <= static_cast<double>(begin_frame + frames_per_bin * bins.size());
}

auto compose_audio_analysis_t::query(double begin_seconds, double end_seconds) const
    -> std::optional<compose_audio_analysis_bin_t> {
    const auto origin = static_cast<double>(begin_frame);
    const auto begin = (begin_seconds * sample_rate - origin) / frames_per_bin;
    const auto end = (end_seconds * sample_rate - origin) / frames_per_bin;
    if (bins.empty() || !std::isfinite(begin) || !std::isfinite(end) || end <= begin ||
        end <= 0 || begin >= (static_cast<double>(end_frame) - origin) / frames_per_bin)
        return std::nullopt;
    const auto first = static_cast<std::size_t>(std::clamp(std::floor(begin), 0.0,
                                                         static_cast<double>(bins.size() - 1)));
    const auto last = static_cast<std::size_t>(std::min(std::ceil(end), static_cast<double>(bins.size())));
    compose_audio_analysis_bin_t result;
    for (auto bin = first; bin < last; ++bin) merge_bin(result, bins[bin]);
    return result;
}

auto compose_audio_analysis_t::sample_at(double frame, std::size_t band) const
    -> std::optional<std::array<float, 2>> {
    const auto position = frame - static_cast<double>(begin_frame);
    if (frames_per_bin != 1 || band >= 3 || !std::isfinite(position) || position < 0 ||
        position > static_cast<double>(bins.size() - 1))
        return std::nullopt;
    const auto index = std::min(static_cast<std::size_t>(position), bins.size() - 2);
    const auto weight = static_cast<float>(position - static_cast<double>(index));
    const auto& before = bins[index].samples[band];
    const auto& after = bins[index + 1].samples[band];
    return std::array{before[0] + (after[0] - before[0]) * weight,
                      before[1] + (after[1] - before[1]) * weight};
}

namespace {
// The finest analysis covering a span: the detail where it reaches, else the whole song's.
auto covering_analysis(const compose_audio_analysis_t& song, const compose_audio_analysis_t* detail,
                       double begin_seconds, double end_seconds) -> const compose_audio_analysis_t& {
    return detail && detail->is_covering(begin_seconds, end_seconds) ? *detail : song;
}

auto project_bin(const compose_audio_analysis_t& song, const compose_audio_analysis_t* detail,
                 const audio::display_row_time_t& row, const audio::display_row_table_t& table)
    -> std::optional<compose_audio_analysis_bin_t> {
    if (!table.cut_frames)
        return covering_analysis(song, detail, row.begin_seconds, row.end_seconds)
            .query(row.begin_seconds, row.end_seconds);
    std::optional<compose_audio_analysis_bin_t> result;
    std::uint64_t cursor{};
    while (const auto span = audio::next_display_audio_span(
               row, *table.cut_frames, song.sample_rate, cursor)) {
        const auto bin = covering_analysis(song, detail, span->begin_seconds, span->end_seconds)
            .query(span->begin_seconds, span->end_seconds);
        if (!bin) continue;
        if (!result) result = *bin;
        else merge_bin(*result, *bin);
    }
    return result;
}

// A row shorter than one frame, over one-frame detail, draws the band's signed curve instead of
// an envelope, as the full-band waveform draws its samples.
auto project_sample(const compose_audio_analysis_t* detail, const audio::display_row_time_t& row,
                    const audio::display_row_table_t& table, std::size_t band)
    -> std::optional<std::array<float, 2>> {
    if (!detail || detail->frames_per_bin != 1 || table.cut_frames ||
        (row.end_seconds - row.begin_seconds) * detail->sample_rate >= 1)
        return std::nullopt;
    return detail->sample_at((row.begin_seconds + row.end_seconds) * .5 * detail->sample_rate, band);
}
} // namespace

void compose_audio_analysis_t::populate_view(ui::compose_view_t& view,
                                              const audio::display_row_table_t& table,
                                              ui::compose_audio_analysis_mode_t mode,
                                              const compose_audio_analysis_t* detail) const {
    using mode_t = ui::compose_audio_analysis_mode_t;
    if (mode == mode_t::waveform) return;
    const auto band = static_cast<std::size_t>(mode) - static_cast<std::size_t>(mode_t::lows);
    for (const auto& row : table.viewport.value().rows) {
        const auto y = static_cast<double>(row.world_pixel) + .5 - std::floor(table.scroll());
        if (!row.valid || y < 0 || y >= view.viewport_height_pixels) continue;
        const auto bin = project_bin(*this, detail, row, table);
        if (!bin) continue;
        const auto oriented = compose_source_y(y, view.viewport_height_pixels, view.downscroll);
        if (mode == mode_t::spectrum) {
            view.spectrum_reference = spectrum_reference;
            view.spectrum_rows.push_back({oriented, bin->spectrum});
            continue;
        }
        const auto sample = project_sample(detail, row, table, band);
        view.filtered_waveform_rows.push_back({.y_pixels = oriented, .absolute_peak = bin->peaks[band],
            .rms = bin->rms[band], .sample_point = sample.has_value(), .samples = sample.value_or(std::array<float, 2>{})});
    }
}

namespace {
// The visible rows' audio as half-open source frame spans, with their on-screen y; empty spans and
// rows out of view are skipped. Under export cuts a row keeps only the audio the cuts keep, one
// span per kept interval.
struct visible_row_t {
    double y{};
    std::uint64_t begin_frame{};
    std::uint64_t end_frame{};
};

// A row boundary's frame: the first frame at or after it, so a row holds the frames inside its
// time. A seam (a cut's end row) instead takes the frame the cut ends on, which rounded the same
// time to the nearest frame: the first kept frame starts the row after the seam rather than
// trailing the cut on the row before it.
auto row_boundary_frame(const audio::display_row_table_t& table, double row, double seconds,
                        std::uint32_t sample_rate) -> std::uint64_t {
    const auto first = static_cast<std::uint64_t>(std::ceil(std::max(0.0, seconds * sample_rate)));
    if (!table.cut_axis || !table.cut_frames) return first;
    // Display rows project a pixel boundary on a seam to exactly the cut's end row; a boundary
    // that misses it, however narrowly, holds its own audio.
    const auto ends = table.cut_axis->intervals();
    const auto seam = std::ranges::lower_bound(ends, row, {},
        [](const export_cut_row_interval_t& cut) { return static_cast<double>(cut.end); });
    if (seam == ends.end() || static_cast<double>(seam->end) != row) return first;
    const auto cuts = table.cut_frames->intervals();
    const auto after = std::ranges::upper_bound(cuts, first, {}, &export_cut_frame_interval_t::end_frame);
    if (after == cuts.begin()) return first;
    const auto end = std::prev(after)->end_frame;
    return first - end <= 1 ? end : first;
}

auto visible_rows(const ui::compose_view_t& view, const audio::display_row_table_t& table,
                  std::uint32_t sample_rate) -> std::vector<visible_row_t> {
    const auto* frames = table.cut_frames.get();
    std::vector<visible_row_t> rows;
    for (const auto& row : table.viewport.value().rows) {
        const auto y = static_cast<double>(row.world_pixel) + .5 - std::floor(table.scroll());
        if (!row.valid || y < 0 || y >= view.viewport_height_pixels) continue;
        const auto oriented = compose_source_y(y, view.viewport_height_pixels, view.downscroll);
        auto begin = row_boundary_frame(table, row.begin_row, row.begin_seconds, sample_rate);
        const auto end = row_boundary_frame(table, row.end_row, row.end_seconds, sample_rate);
        if (!frames) {
            if (begin < end) rows.push_back({oriented, begin, end});
            continue;
        }
        while (const auto kept = frames->next_kept_interval(begin, end)) {
            rows.push_back({oriented, kept->begin_frame, kept->end_frame});
            begin = kept->end_frame;
        }
    }
    return rows;
}

// The onsets in the rows' audio, found one contiguous range at a time.
auto visible_onsets(std::span<const visible_row_t> rows, const audio::waveform_t& waveform,
                    const compose_onset_analysis_t* spectral) -> std::vector<std::uint64_t> {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    ranges.reserve(rows.size());
    for (const auto& row : rows)
        ranges.emplace_back(std::min(row.begin_frame, waveform.total_frames), std::min(row.end_frame, waveform.total_frames));
    std::ranges::sort(ranges);
    std::vector<std::uint64_t> onsets;
    for (std::size_t index = 0; index < ranges.size();) {
        auto [begin, end] = ranges[index];
        for (++index; index < ranges.size() && ranges[index].first <= end; ++index)
            end = std::max(end, ranges[index].second);
        const auto found = capture_compose_onsets(waveform, begin, end, spectral).frames;
        onsets.insert(onsets.end(), found.begin(), found.end());
    }
    return onsets;
}
} // namespace

void populate_compose_onset_view(ui::compose_view_t& view, const audio::display_row_table_t& table,
                                 const audio::waveform_t& waveform, const compose_onset_analysis_t* spectral) {
    if (waveform.sample_rate == 0 || waveform.total_frames == 0) return;
    // The level fallback reads whole windows, removed audio included, so cut views wait for the
    // spectral onsets.
    if (table.cut_frames && !(spectral && spectral->is_for(waveform))) return;
    const auto rows = visible_rows(view, table, waveform.sample_rate);
    const auto onsets = visible_onsets(rows, waveform, spectral);
    for (const auto& row : rows) {
        const auto at = std::ranges::lower_bound(onsets, row.begin_frame);
        if (at == onsets.end() || *at >= row.end_frame) continue;
        if (view.audio_onset_y_pixels.empty() || view.audio_onset_y_pixels.back() != row.y)
            view.audio_onset_y_pixels.push_back(row.y);
    }
}

auto runtime::waveform_analysis_t::compose_audio_analysis() const noexcept -> const compose_audio_analysis_t* {
    return compose_audio_analysis_->result.get();
}

auto runtime::waveform_analysis_t::compose_audio_analysis_percent() const noexcept -> unsigned {
    return compose_audio_analysis_->percent();
}

auto runtime::waveform_analysis_t::is_compose_audio_analysis_pending() const noexcept -> bool {
    return compose_audio_analysis_->task.has_value();
}

auto runtime::waveform_analysis_t::compose_onsets() const noexcept
    -> const std::shared_ptr<const compose_onset_analysis_t>& {
    return compose_onsets_->result;
}

void runtime::waveform_analysis_t::reset_compose_audio_analysis() {
    reset_compose_audio_detail();
    compose_audio_analysis_->reset();
}

void runtime::waveform_analysis_t::service_compose_audio_analysis(std::optional<asset_id_t> asset,
                                                         const audio::waveform_t* waveform,
                                                         bool requested) {
    const auto previous = compose_audio_analysis_->binding;
    compose_audio_analysis_->service(sources_, compose_audio_analysis_scheduler_, asset, waveform, requested);
    if (previous && compose_audio_analysis_->binding != previous) reset_compose_audio_detail();
}

void runtime::waveform_analysis_t::service_compose_onsets(std::optional<asset_id_t> asset,
                                                         const audio::waveform_t* waveform, bool requested) {
    compose_onsets_->service(sources_, compose_onsets_scheduler_, asset, waveform, requested);
}

namespace {
// Wider views would make one detail pass too long to follow scrolling.
constexpr std::uint64_t maximum_detail_window_frames = 1U << 20U;
// A view across an export cut also spans the cut audio, which takes no rows; its bins widen to
// keep the window within two bins for each of the tallest viewport's rows.
constexpr std::uint64_t maximum_cut_detail_window_bins = 1U << 13U;

// About two bins per screen row, at power-of-two widths so small zoom changes keep the detail;
// two windows of margin on each side absorb scrolling.
auto detail_range(audio::aligned_waveform_window_t window, std::uint64_t total_frames,
                  std::uint64_t song_frames_per_bin) -> std::optional<compose_audio_analysis_t::range_t> {
    if (!std::isfinite(window.frames_per_pixel) || window.end_frame <= window.begin_frame) return std::nullopt;
    const auto span = window.end_frame - window.begin_frame;
    const auto cut_bin_floor = window.removed_frames == 0 ? std::uint64_t{1}
        : std::bit_ceil((span + maximum_cut_detail_window_bins - 1) / maximum_cut_detail_window_bins);
    const auto frames_per_bin = std::max(std::bit_floor(static_cast<std::uint64_t>(
        std::clamp(window.frames_per_pixel / 2, 1.0, static_cast<double>(song_frames_per_bin)))), cut_bin_floor);
    if (frames_per_bin >= song_frames_per_bin || span > maximum_detail_window_frames) return std::nullopt;
    auto begin = window.begin_frame - std::min(window.begin_frame, 2 * span);
    begin -= begin % frames_per_bin;
    return compose_audio_analysis_t::range_t{begin, std::min(total_frames, window.end_frame + 2 * span),
                                             frames_per_bin};
}

// Whether `range` still serves the window: same bin width, and half a window of margin left.
auto is_detail_current(const compose_audio_analysis_t::range_t& range,
                       const compose_audio_analysis_t::range_t& wanted,
                       audio::aligned_waveform_window_t window, std::uint64_t total_frames) -> bool {
    const auto margin = (window.end_frame - window.begin_frame) / 2;
    return range.frames_per_bin == wanted.frames_per_bin &&
        range.is_covering(window.begin_frame - std::min(window.begin_frame, margin),
                          std::min(total_frames, window.end_frame + margin));
}
} // namespace

auto runtime::waveform_analysis_t::compose_audio_detail() const noexcept -> const compose_audio_analysis_t* {
    return compose_audio_detail_->result.get();
}

void runtime::waveform_analysis_t::reset_compose_audio_detail() {
    auto& job = *compose_audio_detail_;
    if (job.worker) job.worker.cancel();
    job = {};
}

void runtime::waveform_analysis_t::collect_compose_audio_detail() {
    auto& job = *compose_audio_detail_;
    if (!job.task) return;
    const auto result = job.worker.outcome(*job.task);
    if (!result) return;
    if (auto detail = task_value_cast<compose_audio_analysis_t>(*result)) job.result = std::move(detail);
    job.worker = {};
    job.task.reset();
}

void runtime::waveform_analysis_t::service_compose_audio_detail(
    std::optional<audio::aligned_waveform_window_t> window, bool requested) {
    collect_compose_audio_detail();
    auto& job = *compose_audio_detail_;
    // One pass at a time: a pass that falls behind scrolling finishes, then the next one starts
    // from where the view is by then.
    const auto& song = *compose_audio_analysis_;
    if (!requested || !window || !song.result || !song.binding || job.task)
        return;
    const auto& binding = *song.binding;
    const auto wanted = detail_range(*window, binding.output_frame_count, song.result->frames_per_bin);
    if (!wanted || (job.range && is_detail_current(*job.range, *wanted, *window, binding.output_frame_count)))
        return;
    task_graph_t graph{1};
    const auto task = graph.create_task({}, [&sources = sources_, binding, range = *wanted](
        std::span<const task_outcome_t>, std::stop_token stop) {
        return task_value_t::from(compose_audio_analysis_t::from(sources, binding, range, stop));
    });
    if (!task) return;
    auto submitted = compose_audio_detail_scheduler_.begin(std::move(graph));
    if (!submitted) return;
    job.worker = std::move(submitted.value());
    job.task = *task;
    job.range = wanted;
}

} // namespace wormedit::sys
