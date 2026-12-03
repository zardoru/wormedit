#include <wormedit/audio/aligned_waveform.h>
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <span>
#include <memory>
#include <optional>

namespace {
void check_removed_peaks(const wormedit::audio::aligned_waveform_view_result_t& projected) {
    for (const auto& row : projected.rows) CHECK(row.absolute_peak[0] == 0.0F);
}
void check_overview_peaks(const wormedit::audio::waveform_t& waveform, const wormedit::export_cut_frame_timeline_t& frames) {
    const auto overview = wormedit::audio::waveform_overview_view_result_t::from(waveform, frames, 0, 1);
    CHECK_FALSE(overview.status.has_failure());
    for (const auto& row : overview.rows) CHECK(row.absolute_peak == 0.0F);
}
}

TEST_CASE("Waveform seam pixels exclude peaks in removed source audio", "[audio][waveform][export-cut]") {
    using namespace wormedit;
    using namespace wormedit::audio;
    const chart_document_t chart{.id = chart_id_t{1}, .measures = {{.id = measure_id_t{2}}},
        .bpms = {{.id = object_id_t{3}, .position = {measure_id_t{2}, 0}, .beats_per_minute = {120, 1}}}};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const std::array cuts{export_cut_t{.id = object_id_t{4}, .begin_milliseconds = 250, .end_milliseconds = 1250}};
    const auto timeline = export_cut_timeline_t::from(cuts);
    REQUIRE(timeline.ok());
    const auto axis = export_cut_axis_t::from(*timing.value, timeline.value);
    REQUIRE(axis.ok());
    waveform_t waveform;
    waveform.key.frames_per_bin = 1;
    waveform.sample_rate = 1000;
    waveform.total_frames = 2000;
    waveform.bins.resize(2000);
    for (std::size_t frame = 250; frame < 1250; ++frame)
        waveform.bins[frame].absolute_peak = {1.0F, 1.0F};
    const aligned_waveform_request_t request{.viewport_height_pixels = 2,
        .pixels_per_standard_measure = 4, .cut_axis = std::make_shared<export_cut_axis_t>(axis.value)};
    display_row_table_t table;
    REQUIRE(table.prepare(*timing.value, request));
    const auto projected = aligned_waveform_view_result_t::from(waveform, nullptr, table, request, nullptr, {});
    CHECK_FALSE(projected.rows.empty());
    check_removed_peaks(projected);
    const auto frames = export_cut_frame_timeline_t::from(timeline.value, waveform.sample_rate, waveform.total_frames);
    REQUIRE(frames.ok());
    check_overview_peaks(waveform, frames.value);
}

TEST_CASE("Waveform cuts inside a stop use physical samples even without a row gap", "[audio][waveform][export-cut][stop]") {
    using namespace wormedit;
    using namespace wormedit::audio;
    chart_document_t chart{.id = chart_id_t{1}, .measures = {{.id = measure_id_t{2}}},
        .bpms = {{.id = object_id_t{3}, .position = {measure_id_t{2}, 0}, .beats_per_minute = {120, 1}}}};
    chart.pauses.push_back({.id = object_id_t{5}, .position = {measure_id_t{2}, 0},
        .duration = {1, 1}, .source_unit = pause_unit_t::seconds});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const std::array cuts{export_cut_t{.id = object_id_t{4}, .begin_milliseconds = 1, .end_milliseconds = 2}};
    const auto timeline = export_cut_timeline_t::from(cuts);
    const auto axis = export_cut_axis_t::from(*timing.value, timeline.value);
    REQUIRE(axis.ok());
    CHECK(axis.value.is_empty());
    waveform_t waveform;
    waveform.key.frames_per_bin = 1;
    waveform.sample_rate = 44100;
    waveform.total_frames = 2000;
    waveform.bins.resize(2000);
    for (std::size_t frame = 44; frame < 88; ++frame) waveform.bins[frame].absolute_peak = {1, 1};
    const aligned_waveform_request_t request{.viewport_height_pixels = 2,
        .pixels_per_standard_measure = 4, .cut_axis = std::make_shared<export_cut_axis_t>(axis.value)};
    display_row_table_t table;
    REQUIRE(table.prepare(*timing.value, request));
    const auto projected = aligned_waveform_view_result_t::from(waveform, nullptr, table, request, nullptr, {});
    CHECK_FALSE(projected.rows.empty());
    check_removed_peaks(projected);
}

namespace {
// 120 BPM: a 4-pixel measure lasts 2 s, so the 1 s cut at 0.5 s hides 2 pixels of audio. The
// windows of the first four pixels without and with the cut.
auto cut_and_uncut_windows() -> std::array<std::optional<wormedit::audio::aligned_waveform_window_t>, 2> {
    using namespace wormedit;
    using namespace wormedit::audio;
    const chart_document_t chart{.id = chart_id_t{1}, .measures = {{.id = measure_id_t{2}}, {.id = measure_id_t{5}}},
        .bpms = {{.id = object_id_t{3}, .position = {measure_id_t{2}, 0}, .beats_per_minute = {120, 1}}}};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const std::array cuts{export_cut_t{.id = object_id_t{4}, .begin_milliseconds = 500, .end_milliseconds = 1500}};
    const auto timeline = export_cut_timeline_t::from(cuts);
    REQUIRE(timeline.ok());
    const auto axis = export_cut_axis_t::from(*timing.value, timeline.value);
    REQUIRE(axis.ok());
    waveform_t waveform;
    waveform.key.frames_per_bin = 1;
    waveform.sample_rate = 1000;
    waveform.total_frames = 4000;
    const aligned_waveform_request_t plain{.viewport_height_pixels = 4, .pixels_per_standard_measure = 4};
    auto cut = plain;
    cut.cut_axis = std::make_shared<export_cut_axis_t>(axis.value);
    return {aligned_waveform_window(waveform, *timing.value, plain),
            aligned_waveform_window(waveform, *timing.value, cut)};
}
} // namespace

TEST_CASE("A view across an export cut counts only its kept frames per pixel", "[audio][waveform][export-cut]") {
    const auto [uncut_window, cut_window] = cut_and_uncut_windows();
    REQUIRE(uncut_window);
    REQUIRE(cut_window);
    CHECK(cut_window->end_frame == 3000);
    CHECK(cut_window->kept_frame_count() == uncut_window->end_frame - uncut_window->begin_frame);
    CHECK(cut_window->frames_per_pixel == uncut_window->frames_per_pixel);
}

namespace {
// The 1000 Hz song window of a cut view of `chart`, at 4 pixels per standard measure.
auto cut_view_window(const wormedit::chart_document_t& chart, std::span<const wormedit::export_cut_t> cuts,
                     double scroll_pixels, std::uint64_t total_frames, double height_pixels = 4,
                     std::uint32_t sample_rate = 1000)
    -> std::optional<wormedit::audio::aligned_waveform_window_t> {
    using namespace wormedit;
    using namespace wormedit::audio;
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto timeline = export_cut_timeline_t::from(cuts);
    REQUIRE(timeline.ok());
    const auto axis = export_cut_axis_t::from(*timing.value, timeline.value);
    REQUIRE(axis.ok());
    waveform_t waveform;
    waveform.key.frames_per_bin = 1;
    waveform.sample_rate = sample_rate;
    waveform.total_frames = total_frames;
    return aligned_waveform_window(waveform, *timing.value,
        {.viewport_scroll_pixels = scroll_pixels, .viewport_height_pixels = height_pixels, .pixels_per_standard_measure = 4,
         .cut_axis = std::make_shared<export_cut_axis_t>(axis.value)});
}

auto cut_view_window(const wormedit::chart_document_t& chart, std::int64_t cut_begin_ms, std::int64_t cut_end_ms,
                     double scroll_pixels, std::uint64_t total_frames)
    -> std::optional<wormedit::audio::aligned_waveform_window_t> {
    const std::array cuts{wormedit::export_cut_t{.id = wormedit::object_id_t{90}, .begin_milliseconds = cut_begin_ms,
                                                 .end_milliseconds = cut_end_ms}};
    return cut_view_window(chart, cuts, scroll_pixels, total_frames);
}
auto one_twenty_chart(std::size_t measures) -> wormedit::chart_document_t {
    using namespace wormedit;
    chart_document_t chart{.id = chart_id_t{1},
        .bpms = {{.id = object_id_t{3}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}}}};
    for (std::size_t index = 1; index <= measures; ++index) chart.measures.push_back({.id = measure_id_t{index}});
    return chart;
}
} // namespace

TEST_CASE("A view across an export cut past the song's end keeps the song audio before the cut",
          "[audio][waveform][export-cut]") {
    // 2.5 s to the 4 s end of the audio: 500 frames play before the cut at 3 s, and the window
    // stops there rather than reading the cut audio up to the end of the recording.
    const auto window = cut_view_window(one_twenty_chart(3), 3000, 5000, 5, 4000);
    REQUIRE(window);
    CHECK(window->begin_frame == 2500);
    CHECK(window->end_frame == 3000);
    CHECK(window->kept_frame_count() == 500);
    // 1500 kept frames of song time over the 3 pixels the cut leaves: the uncut zoom.
    CHECK(window->frames_per_pixel == 500);
}

TEST_CASE("A view across an export cut inside a stop counts the cut audio as removed",
          "[audio][waveform][export-cut][stop]") {
    using namespace wormedit;
    // A 3 s delay at 1 s hides no rows, so only the audio clock shows the 2 s cut inside it.
    auto chart = one_twenty_chart(2);
    chart.pauses = {{.id = object_id_t{7}, .position = {measure_id_t{1}, 480}, .kind = pause_kind_t::delay,
                     .duration = {3000, 1}, .source_unit = pause_unit_t::milliseconds}};
    const auto window = cut_view_window(chart, 1500, 3500, 0, 8000);
    REQUIRE(window);
    CHECK(window->removed_frames == 2000);
}

TEST_CASE("Aligned waveform windows end before a cut that starts at the viewport's trailing edge",
          "[audio][waveform][export-cut]") {
    // The viewport shows the first measure, 0–2 s at 120 BPM; the cut removes 2–6 s right after it.
    const auto window = cut_view_window(one_twenty_chart(5), 2000, 6000, 0, 10'000);
    REQUIRE(window);
    CHECK(window->begin_frame == 0);
    CHECK(window->end_frame == 2'000);
    CHECK(window->removed_frames == 0);
}

TEST_CASE("Aligned waveform windows stop at the viewport, not at a cut just past its last whole row",
          "[audio][waveform][export-cut]") {
    // 4 pixels per measure, 4 high, scrolled 0.501 pixels: the view ends at 2.2505 s, inside a
    // 960-row measure's row 1080 (2.25–2.252 s), and a cut from 2251 ms lies wholly below it.
    const auto window = cut_view_window(one_twenty_chart(5), 2251, 6000, .501, 10'000);
    REQUIRE(window);
    CHECK(window->end_frame <= 2'251);
    CHECK(window->removed_frames == 0);
}

TEST_CASE("Aligned waveform windows under a fractional scroll stop at the last drawn pixel",
          "[audio][waveform][export-cut]") {
    // Scrolled 0.75 pixels, the renderers draw world pixels 0–3, 0–2 s; the view's own bottom
    // edge, 2.375 s, would reach into the cut from 2.3 s.
    const auto window = cut_view_window(one_twenty_chart(5), 2300, 6000, .75, 10'000);
    REQUIRE(window);
    CHECK(window->end_frame <= 2'300);
    CHECK(window->removed_frames == 0);
}

TEST_CASE("Aligned waveform windows end at a trailing cut's start even with a stop on its seam",
          "[audio][waveform][export-cut]") {
    using namespace wormedit;
    // The view shows the first measure, 0–2 s; a 4 s stop at its end lies inside the cut from 2 s.
    auto chart = one_twenty_chart(5);
    chart.pauses = {{.id = object_id_t{7}, .position = {measure_id_t{2}, 0}, .kind = pause_kind_t::stop,
                     .duration = {4000, 1}, .source_unit = pause_unit_t::milliseconds}};
    const auto window = cut_view_window(chart, 2000, 20'000, 0, 30'000);
    REQUIRE(window);
    CHECK(window->end_frame == 2'000);
    CHECK(window->removed_frames == 0);
}

TEST_CASE("Aligned waveform windows start at a leading cut's end even when the cut ends inside a stop",
          "[audio][waveform][export-cut]") {
    using namespace wormedit;
    // A 4 s stop at 2 s and a cut from 1 s to 5 s: the seam's row arrives at 2 s, inside the cut,
    // and a view scrolled to the seam (2 pixels) starts with the kept audio from 5 s.
    auto chart = one_twenty_chart(5);
    chart.pauses = {{.id = object_id_t{7}, .position = {measure_id_t{2}, 0}, .kind = pause_kind_t::stop,
                     .duration = {4000, 1}, .source_unit = pause_unit_t::milliseconds}};
    const auto window = cut_view_window(chart, 1000, 5000, 2, 30'000);
    REQUIRE(window);
    CHECK(window->begin_frame == 5'000);
    CHECK(window->removed_frames == 0);
}

TEST_CASE("Aligned waveform windows keep the audio between two cuts that meet on a stop row",
          "[audio][waveform][export-cut]") {
    using namespace wormedit;
    // A 1 s stop at 2 s holds the end of a 1–2.5 s cut and the start of a 2.8–3.5 s cut, so the row
    // axis merges them into one seam half a measure down; the view ends on it, and the kept
    // 2.5–2.8 s between the cuts is drawn in its last pixel.
    auto chart = one_twenty_chart(5);
    chart.pauses = {{.id = object_id_t{7}, .position = {measure_id_t{2}, 0}, .kind = pause_kind_t::stop,
                     .duration = {1000, 1}, .source_unit = pause_unit_t::milliseconds}};
    const std::array cuts{export_cut_t{.id = object_id_t{90}, .begin_milliseconds = 1000, .end_milliseconds = 2500},
                          export_cut_t{.id = object_id_t{91}, .begin_milliseconds = 2800, .end_milliseconds = 3500}};
    const auto window = cut_view_window(chart, cuts, 0, 30'000, 2);
    REQUIRE(window);
    CHECK(window->begin_frame == 0);
    CHECK(window->end_frame == 2'800);
    CHECK(window->removed_frames == 1'500);
}

TEST_CASE("Aligned waveform windows ending on a stop before a cut take the stop's arrival",
          "[audio][waveform][export-cut]") {
    using namespace wormedit;
    // A 4 s stop at 2 s and a cut from 1 s to 2.2 s: the view ends on the seam's row, whose
    // display row ends at the stop's arrival, not its 6 s departure.
    auto chart = one_twenty_chart(5);
    chart.pauses = {{.id = object_id_t{7}, .position = {measure_id_t{2}, 0}, .kind = pause_kind_t::stop,
                     .duration = {4000, 1}, .source_unit = pause_unit_t::milliseconds}};
    const std::array cuts{export_cut_t{.id = object_id_t{90}, .begin_milliseconds = 1000, .end_milliseconds = 2200}};
    const auto window = cut_view_window(chart, cuts, 0, 30'000, 2);
    REQUIRE(window);
    CHECK(window->end_frame == 1'000);
}

TEST_CASE("Aligned waveform windows trim a trailing seam whose edge rounds a frame past the cut",
          "[audio][waveform][export-cut]") {
    using namespace wormedit;
    // At 44.1 kHz a cut ending at 5.001 s ends on frame 220544 (220544.1 rounded), while the view's
    // edge on its seam rounds up to 220545, the first kept frame.
    const std::array cuts{export_cut_t{.id = object_id_t{90}, .begin_milliseconds = 2000, .end_milliseconds = 5001}};
    const auto window = cut_view_window(one_twenty_chart(5), cuts, 0, 500'000, 4, 44'100);
    REQUIRE(window);
    CHECK(window->end_frame == 88'200);
}

TEST_CASE("Aligned waveform windows trim a cut that runs past the end of the recording",
          "[audio][waveform][export-cut]") {
    using namespace wormedit;
    // The recording ends at 7 s, inside a 6–9 s cut; a view of 4–8 s (scroll 8, two measures,
    // with the cut folded) keeps 4–6 s and should not reach into the cut's recorded 6–7 s.
    const std::array cuts{export_cut_t{.id = object_id_t{90}, .begin_milliseconds = 6000, .end_milliseconds = 9000}};
    const auto window = cut_view_window(one_twenty_chart(10), cuts, 8, 7'000, 8);
    REQUIRE(window);
    CHECK(window->begin_frame == 4'000);
    CHECK(window->end_frame == 6'000);
    CHECK(window->removed_frames == 0);
}
