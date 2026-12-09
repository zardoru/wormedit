#include "sys/audio/compose_audio_analysis.h"
#include "sys/audio/compose_onset_analysis.h"
#include "sys/audio/whole_song_task.h"

#include "ui/frontend/compose.h"
#include <wormedit/audio/aligned_waveform.h>
#include <wormedit/audio/source_registry.h>
#include <wormedit/audio/waveform.h>
#include <wormedit/core/document.h>
#include <wormedit/core/export_cut.h>
#include <wormedit/core/export_cut_axis.h>
#include <wormedit/core/export_cut_frames.h>
#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <thread>
#include <utility>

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
    static_cast<void>(table.viewport.get_or_build(wormedit::audio::display_row_table_t::viewport_key_t{100., 40., 40.},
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
    static_cast<void>(table.viewport.get_or_build(wormedit::audio::display_row_table_t::viewport_key_t{100., 40., 40.},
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
        static_cast<void>(table.viewport.get_or_build(wormedit::audio::display_row_table_t::viewport_key_t{100., 40., 40.}, [](auto& viewport) {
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

namespace {
// The click's row loses 216-220 ms (frames 9526-9702) to a cut and keeps both sides.
auto cut_onset_fixture() -> std::pair<std::unique_ptr<onset_view_fixture_t>, wormedit::export_cut_frame_interval_t> {
    auto fixture = std::make_unique<onset_view_fixture_t>();
    const std::array cuts{wormedit::export_cut_t{.id = wormedit::object_id_t{1},
        .begin_milliseconds = 216, .end_milliseconds = 220}};
    const auto timeline = wormedit::export_cut_timeline_t::from(cuts);
    REQUIRE(timeline.ok());
    const auto frames = wormedit::export_cut_frame_timeline_t::from(
        timeline.value, output_sample_rate, fixture->waveform->total_frames);
    REQUIRE(frames.ok());
    REQUIRE(frames.value.intervals().size() == 1);
    fixture->table.cut_frames = std::make_shared<const wormedit::export_cut_frame_timeline_t>(frames.value);
    return {std::move(fixture), frames.value.intervals().front()};
}
} // namespace

TEST_CASE("Compose onset marks keep to the audio export cuts keep",
          "[sys][compose-audio-analysis][export-cut]") {
    const auto [fixture, cut] = cut_onset_fixture();
    wormedit::sys::compose_onset_analysis_t spectral{.source = fixture->waveform->key.source,
        .sample_rate = output_sample_rate, .frames = {click + 192}};
    CHECK(fixture->marks(&spectral).empty());
    spectral.frames = {click + 42, click + 392};
    CHECK(fixture->marks(&spectral) == std::vector<double>{11.5});
    spectral.frames = {click + 392, click + 600};
    CHECK(fixture->marks(&spectral) == std::vector<double>{11.5, 12.5});
}

TEST_CASE("Compose onset marks under export cuts hold the first kept frame, not the last cut one",
          "[sys][compose-audio-analysis][export-cut]") {
    const auto [fixture, cut] = cut_onset_fixture();
    wormedit::sys::compose_onset_analysis_t spectral{.source = fixture->waveform->key.source,
        .sample_rate = output_sample_rate, .frames = {cut.begin_frame}};
    CHECK(fixture->marks(&spectral).empty());
    spectral.frames = {cut.end_frame - 1};
    CHECK(fixture->marks(&spectral).empty());
    spectral.frames = {cut.end_frame};
    CHECK(fixture->marks(&spectral) == std::vector<double>{11.5});
}

TEST_CASE("Compose onset marks under export cuts wait for the spectral onsets",
          "[sys][compose-audio-analysis][export-cut]") {
    // The level detector's windows would read the removed audio too.
    const auto [fixture, cut] = cut_onset_fixture();
    CHECK(fixture->marks(nullptr).empty());
}

namespace {
// Gives the fixture's table the axis and frames of a cut from 150 ms at 120 BPM.
void cut_onset_table(onset_view_fixture_t& fixture, std::int64_t cut_end_ms) {
    const std::array cuts{wormedit::export_cut_t{.id = wormedit::object_id_t{1},
        .begin_milliseconds = 150, .end_milliseconds = cut_end_ms}};
    const auto timeline = wormedit::export_cut_timeline_t::from(cuts);
    REQUIRE(timeline.ok());
    const wormedit::chart_document_t chart{.id = wormedit::chart_id_t{1}, .divisions_per_standard_measure = 960,
        .measures = {{.id = wormedit::measure_id_t{1}}},
        .bpms = {{.id = wormedit::object_id_t{2}, .position = {wormedit::measure_id_t{1}, 0}, .beats_per_minute = {120, 1}}}};
    const auto timing = wormedit::timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto axis = wormedit::export_cut_axis_t::from(*timing.value, timeline.value);
    REQUIRE(axis.ok());
    fixture.table.cut_axis = std::make_shared<const wormedit::export_cut_axis_t>(axis.value);
    const auto frames = wormedit::export_cut_frame_timeline_t::from(
        timeline.value, output_sample_rate, fixture.waveform->total_frames);
    REQUIRE(frames.ok());
    fixture.table.cut_frames = std::make_shared<const wormedit::export_cut_frame_timeline_t>(frames.value);
}

// Rows 110 and 111 meet at `seam` seconds, near the end of a cut from 150 ms (none when
// `cut_end_ms` is 0); the marks of an onset on `onset`. At 120 BPM a row is 2 s / 960.
auto seam_onset_marks(std::int64_t cut_end_ms, double seam, std::uint64_t onset) -> std::vector<double> {
    onset_view_fixture_t fixture;
    if (cut_end_ms != 0) cut_onset_table(fixture, cut_end_ms);
    // A boundary on the seam projects to exactly the cut's end row, as display rows do.
    const auto row_at = [&](double seconds) {
        if (fixture.table.cut_axis && seconds == static_cast<double>(cut_end_ms) / 1000)
            return static_cast<double>(fixture.table.cut_axis->intervals().front().end);
        return seconds * 480;
    };
    static_cast<void>(fixture.table.viewport.get_or_build(wormedit::audio::display_row_table_t::viewport_key_t{100., 40., 41.}, [&](auto& viewport) {
        viewport.rows = {{.world_pixel = 110, .begin_row = row_at(seam - .011), .end_row = row_at(seam),
                          .begin_seconds = seam - .011, .end_seconds = seam, .valid = true},
                         {.world_pixel = 111, .begin_row = row_at(seam), .end_row = row_at(seam + .011),
                          .begin_seconds = seam, .end_seconds = seam + .011, .valid = true}};
    }));
    const wormedit::sys::compose_onset_analysis_t spectral{.source = fixture.waveform->key.source,
        .sample_rate = output_sample_rate, .frames = {onset}};
    return fixture.marks(&spectral);
}
} // namespace

TEST_CASE("Compose onset marks put a cut's first kept frame on the row after its seam",
          "[sys][compose-audio-analysis][export-cut]") {
    // At 44.1 kHz a 201 ms end rounds down to frame 8864, below 0.201 s × 44100; a 205 ms end
    // is the tie 9040.5, which export cuts round to even.
    CHECK(seam_onset_marks(201, .201, 8'864) == std::vector<double>{11.5});
    CHECK(seam_onset_marks(205, .205, 9'040) == std::vector<double>{11.5});
}

TEST_CASE("Compose onset marks keep a frame before a row boundary on the row before it",
          "[sys][compose-audio-analysis][export-cut]") {
    // A boundary at 201 ms is frame 8864.1, so frame 8864 is row 110's, with or without a cut that
    // ends there; a cut ending at 201 ms whose seam sits inside row 110 keeps its first frame there too.
    CHECK(seam_onset_marks(0, .201, 8'864) == std::vector<double>{10.5});
    CHECK(seam_onset_marks(201, .201001, 8'864) == std::vector<double>{10.5});
    CHECK(seam_onset_marks(201, .2010000015, 8'864) == std::vector<double>{10.5});
    CHECK(seam_onset_marks(201, .20102, 8'864) == std::vector<double>{10.5});
}

namespace {
using whole_song_analysis_t = wormedit::sys::whole_song_task_t<compose_audio_analysis_t>;

// Services the pass the way the frame loop does until it is collected (a short fixture
// finishes well within the bound).
auto collect_whole_song(whole_song_analysis_t& task, wormedit::asset_id_t asset,
                        const wormedit::audio::waveform_t& waveform) -> bool {
    using namespace std::chrono_literals;
    for (int attempt = 0; attempt < 500 && task.is_pending(); ++attempt) {
        std::this_thread::sleep_for(10ms);
        task.service(asset, &waveform, true);
    }
    return !task.is_pending() && task.result() != nullptr;
}


// Requests the pass, collects it, checks that a collected binding is not analysed again and
// that losing the song drops the binding and result.
auto runs_whole_song_once_per_binding() -> bool {
    decoded_source_registry_t sources;
    const wormedit::asset_id_t asset{3};
    if (!sources.create_source({.asset = asset,
            .path = std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "audio" / "keysound-c4.ogg",
            .source = {"fixture:keysound-c4.ogg", "whole-song:v1"}}))
        return false;
    const auto binding = sources.binding(asset);
    if (!binding) return false;
    wormedit::task_scheduler_t scheduler{1, 1};
    whole_song_analysis_t task{sources, scheduler};
    const wormedit::audio::waveform_t waveform{.key = {.source = binding->source}};
    task.service(asset, &waveform, false);
    if (task.binding()) return false;
    task.service(asset, &waveform, true);
    if (!task.is_pending() || task.binding() != binding) return false;
    if (!collect_whole_song(task, asset, waveform) || task.percent() != 100) return false;
    task.service(asset, &waveform, true);
    if (task.is_pending()) return false;
    task.service(std::nullopt, nullptr, true);
    return !task.binding() && !task.result();
}
} // namespace

TEST_CASE("Whole-song analysis runs once per song binding on the shared job shell",
          "[sys][compose-audio-analysis][fixture]") {
    CHECK(runs_whole_song_once_per_binding());
}
