#include "sys/audio/compose_audio_analysis.h"
#include "sys/audio/compose_onset_analysis.h"

#include "ui/frontend/compose.h"
#include <wormedit/audio/aligned_waveform.h>
#include <wormedit/audio/source_registry.h>
#include <wormedit/audio/waveform.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace {
using wormedit::audio::decoded_source_registry_t;
using wormedit::audio::output_sample_rate;
using wormedit::sys::compose_audio_analysis_t;
using wormedit::sys::compose_spectrogram_t;
using wormedit::ui::compose_audio_analysis_mode_t;

auto stereo_tone(double frequency, std::size_t frames) -> std::vector<float> {
    std::vector<float> samples;
    samples.reserve(frames * 2);
    for (std::size_t index = 0; index < frames; ++index) {
        const auto angle = 2 * std::numbers::pi * frequency * index / output_sample_rate;
        const auto left = static_cast<float>(std::sin(angle));
        samples.push_back(left);
        samples.push_back(-left);
    }
    return samples;
}
auto analyze_tone(double frequency) -> std::shared_ptr<const compose_audio_analysis_t> {
    decoded_source_registry_t sources;
    const auto source = sources.create_generated_source({.source = {"tone", "v1"},
        .interleaved_stereo = stereo_tone(frequency, wormedit::audio::maximum_read_frames + output_sample_rate)});
    REQUIRE(source);
    std::atomic<unsigned> progress{};
    auto analysis = compose_audio_analysis_t::from(sources, *source, {}, &progress);
    REQUIRE(analysis);
    CHECK(progress.load(std::memory_order_relaxed) == 100);
    return analysis;
}

auto tone_bin(double frequency) -> wormedit::sys::compose_audio_analysis_bin_t {
    const auto analysis = analyze_tone(frequency);
    const auto bin = analysis->query(.5, .6);
    REQUIRE(bin);
    return *bin;
}
}

TEST_CASE("Compose spectrogram places opposite-polarity stereo tones on their log bands",
          "[sys][compose-audio-analysis]") {
    // The band holding a frequency: bands split 30 Hz-16 kHz evenly in log frequency.
    const auto band_of = [](double hz) {
        return static_cast<std::ptrdiff_t>(std::log(hz / compose_spectrogram_t::lowest_hz) /
            std::log(compose_spectrogram_t::highest_hz / compose_spectrogram_t::lowest_hz) *
            wormedit::ui::compose_spectrum_band_count);
    };
    const auto low = tone_bin(110);
    const auto high = tone_bin(7200);
    const auto peak = [](const auto& levels) {
        return std::distance(levels.begin(), std::ranges::max_element(levels));
    };
    CHECK(std::abs(peak(low.spectrum) - band_of(110)) <= 1);
    CHECK(std::abs(peak(high.spectrum) - band_of(7200)) <= 1);
    // A full-scale sine reads close to 0 dB at its band, and far quieter an octave away.
    using level_t = wormedit::ui::compose_spectrum_level_t;
    CHECK(level_t::db(low.spectrum[static_cast<std::size_t>(peak(low.spectrum))]) > -3.0);
    CHECK(level_t::db(low.spectrum[static_cast<std::size_t>(band_of(440))]) < -60.0);
    // A lone tone is the loudest 1% of readings, so it sets the song's colour reference.
    CHECK(level_t::db(analyze_tone(110)->spectrum_reference) > -6.0);
}

TEST_CASE("Compose filtered waveform retains stereo band amplitudes",
          "[sys][compose-audio-analysis]") {
    const auto low = tone_bin(110);
    const auto high = tone_bin(7200);
    CHECK(low.rms[0][0] > low.rms[2][0] * 10);
    CHECK(high.rms[2][0] > high.rms[0][0] * 10);
    CHECK(low.rms[0][0] == low.rms[0][1]);
}

TEST_CASE("Compose audio analysis rejects out-of-range queries and cancellation",
          "[sys][compose-audio-analysis]") {
    const auto analysis = analyze_tone(110);
    CHECK_FALSE(analysis->query(-.2, -.1));
    CHECK_FALSE(analysis->query(10, 11));
    decoded_source_registry_t sources;
    const auto source = sources.create_generated_source({.source = {"tone", "v1"},
        .interleaved_stereo = stereo_tone(110, output_sample_rate)});
    REQUIRE(source);
    std::stop_source cancelled;
    cancelled.request_stop();
    CHECK_FALSE(compose_audio_analysis_t::from(sources, *source, cancelled.get_token()));
}

TEST_CASE("Compose audio analysis uses the existing waveform clock and downscroll",
          "[sys][compose-audio-analysis]") {
    const auto analysis = analyze_tone(110);
    wormedit::audio::display_row_table_t table;
    static_cast<void>(table.viewport.get_or_build(std::tuple{100., 40., 40.},
        [](auto& viewport) {
            viewport.rows = {{.world_pixel = 112, .begin_seconds = .25, .end_seconds = .3, .valid = true},
                             {.world_pixel = 113, .begin_seconds = 2.2, .end_seconds = 2.3, .valid = true}};
        }));
    wormedit::ui::compose_view_t view;
    view.viewport_height_pixels = 40;
    view.downscroll = true;
    analysis->populate_view(view, table, compose_audio_analysis_mode_t::spectrum);
    analysis->populate_view(view, table, compose_audio_analysis_mode_t::lows);
    REQUIRE(view.spectrum_rows.size() == 1);
    REQUIRE(view.filtered_waveform_rows.size() == 1);
    CHECK(view.spectrum_rows.front().y_pixels == 27.5);
    CHECK(view.filtered_waveform_rows.front().y_pixels == view.spectrum_rows.front().y_pixels);
    CHECK(view.waveform_rows.empty());
}

namespace {
struct song_and_detail_t {
    std::shared_ptr<const compose_audio_analysis_t> song, detail;
};

// A 110 Hz tone's whole-song analysis and one detail range of it.
auto analyze_tone_detail(std::size_t frames, compose_audio_analysis_t::range_t range) -> song_and_detail_t {
    decoded_source_registry_t sources;
    const auto source = sources.create_generated_source({.source = {"tone", "v1"},
        .interleaved_stereo = stereo_tone(110, frames)});
    REQUIRE(source);
    song_and_detail_t result{compose_audio_analysis_t::from(sources, *source, {}),
                             compose_audio_analysis_t::from(sources, *source, range, {})};
    REQUIRE(result.song);
    REQUIRE(result.detail);
    return result;
}

auto frame_seconds(double frame) -> double { return frame / output_sample_rate; }

constexpr std::uint64_t detail_begin = 40'000;
auto analyze_settled_detail() -> song_and_detail_t {
    return analyze_tone_detail(wormedit::audio::maximum_read_frames + output_sample_rate,
                               {detail_begin, detail_begin + 4'096, 16});
}

// One-frame bins around frame 20'000.
auto analyze_sample_detail() -> song_and_detail_t {
    return analyze_tone_detail(output_sample_rate, {20'000, 20'100, 1});
}
} // namespace

TEST_CASE("Compose audio detail covers one range in fine bins", "[sys][compose-audio-analysis]") {
    const auto [song, detail] = analyze_settled_detail();
    CHECK(detail->bins.size() == 256);
    CHECK(detail->is_covering(frame_seconds(detail_begin), frame_seconds(detail_begin + 4'096)));
    CHECK_FALSE(detail->is_covering(frame_seconds(detail_begin - 1), frame_seconds(detail_begin + 16)));
    CHECK_FALSE(detail->query(frame_seconds(detail_begin - 64), frame_seconds(detail_begin - 32)));
}

TEST_CASE("Compose audio detail reads the song's level after settling", "[sys][compose-audio-analysis]") {
    const auto [song, detail] = analyze_settled_detail();
    // The filters settled before the range, so a short detail span reads the song's level.
    const auto fine = detail->query(frame_seconds(detail_begin + 1'024), frame_seconds(detail_begin + 2'048));
    const auto coarse = song->query(frame_seconds(detail_begin + 1'024), frame_seconds(detail_begin + 2'048));
    REQUIRE(fine);
    REQUIRE(coarse);
    CHECK(std::abs(fine->peaks[0][0] - coarse->peaks[0][0]) < coarse->peaks[0][0] * .05f);
    const auto band = static_cast<std::size_t>(std::ranges::max_element(coarse->spectrum) - coarse->spectrum.begin());
    CHECK(std::abs(int{fine->spectrum[band]} - int{coarse->spectrum[band]}) <= 2);
}

TEST_CASE("Compose audio detail interpolates a band's samples between frames",
          "[sys][compose-audio-analysis]") {
    const auto [song, detail] = analyze_sample_detail();
    const auto halfway = detail->sample_at(20'010.5, 0);
    REQUIRE(halfway);
    CHECK((*halfway)[0] == -(*halfway)[1]);
    CHECK((*halfway)[0] == (detail->bins[10].samples[0][0] + detail->bins[11].samples[0][0]) / 2);
    CHECK_FALSE(song->sample_at(20'010.5, 0));
}

TEST_CASE("Compose audio detail draws a band's samples at sub-frame zoom",
          "[sys][compose-audio-analysis]") {
    const auto [song, detail] = analyze_sample_detail();
    wormedit::audio::display_row_table_t table;
    static_cast<void>(table.viewport.get_or_build(std::tuple{100., 40., 40.},
        [&](auto& viewport) {
            viewport.rows = {{.world_pixel = 110, .begin_seconds = frame_seconds(20'010), .end_seconds = frame_seconds(20'010.5), .valid = true},
                             {.world_pixel = 111, .begin_seconds = frame_seconds(30'000), .end_seconds = frame_seconds(30'000.5), .valid = true}};
        }));
    wormedit::ui::compose_view_t view;
    view.viewport_height_pixels = 40;
    song->populate_view(view, table, compose_audio_analysis_mode_t::lows, detail.get());
    REQUIRE(view.filtered_waveform_rows.size() == 2);
    CHECK(view.filtered_waveform_rows[0].sample_point);
    CHECK_FALSE(view.filtered_waveform_rows[1].sample_point);
}

namespace {
// Onsets report their detector window's first frame: windows are 10 ms rounded up to whole bins.
constexpr std::uint64_t onset_window = (output_sample_rate / 100 + 63) / 64 * 64;
constexpr std::uint64_t click = 21 * onset_window;

// A click's waveform and three screen rows of 512 frames: before it, holding it, after it.
struct onset_view_fixture_t {
    wormedit::audio::decoded_block_cache_t blocks;
    wormedit::audio::waveform_cache_t waveforms;
    std::optional<wormedit::result_t<wormedit::audio::waveform_analysis_t,
                                     wormedit::audio::waveform_analysis_error_t>> analysis;
    const wormedit::audio::waveform_t* waveform{};
    wormedit::audio::display_row_table_t table;

    onset_view_fixture_t() {
        std::vector<float> samples(output_sample_rate * 2);
        for (std::uint64_t offset = 0; offset < 32; ++offset)
            samples[(click + offset) * 2] = (offset & 1U) == 0 ? .8f : -.8f;
        wormedit::audio::decoder_t decoder;
        REQUIRE(decoder.open_pcm(samples));
        analysis = wormedit::audio::waveform_analysis_t::from(decoder, blocks, waveforms,
            {"generated:compose-onset-view", "pcm:v1"}, 64);
        waveform = wormedit::audio::waveform_analysis_t::find_waveform(*analysis);
        REQUIRE(waveform);
        static_cast<void>(table.viewport.get_or_build(std::tuple{100., 40., 40.}, [](auto& viewport) {
            const auto row = [](std::int64_t world, std::uint64_t begin) {
                return wormedit::audio::display_row_time_t{.world_pixel = world,
                    .begin_seconds = frame_seconds(static_cast<double>(begin)),
                    .end_seconds = frame_seconds(static_cast<double>(begin + 512)), .valid = true};
            };
            viewport.rows = {row(110, click - 512), row(111, click), row(112, click + 512)};
        }));
    }

    auto marks(const wormedit::sys::compose_onset_analysis_t* spectral) const -> std::vector<double> {
        wormedit::ui::compose_view_t view;
        view.viewport_height_pixels = 40;
        wormedit::sys::populate_compose_onset_view(view, table, *waveform, spectral);
        return view.audio_onset_y_pixels;
    }
};
} // namespace

TEST_CASE("Compose onset marks fall on the rows holding the snap targets",
          "[sys][compose-audio-analysis]") {
    const onset_view_fixture_t fixture;
    CHECK(fixture.marks(nullptr) == std::vector<double>{11.5});
}

TEST_CASE("Compose onset marks use the song's spectral onsets once they are ready",
          "[sys][compose-audio-analysis]") {
    const onset_view_fixture_t fixture;
    wormedit::sys::compose_onset_analysis_t spectral{.source = fixture.waveform->key.source,
        .sample_rate = output_sample_rate, .frames = {click + 600}};
    CHECK(fixture.marks(&spectral) == std::vector<double>{12.5});
    // Another source's onsets are not this waveform's.
    spectral.source.source_identity = "pcm:v2";
    CHECK(fixture.marks(&spectral) == std::vector<double>{11.5});
}
