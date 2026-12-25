#include <wormedit/core/audio_slicer.h>
#include <wormedit/formats/bms.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace wormedit;

namespace {

auto base_request() -> audio_slicer_request_t {
    return {.beats_per_minute = {120, 1},
            .division = 4,
            .offset_seconds = {0, 1},
            .sample_rate = 48'000,
            .source_frames = 10 * 48'000};
}

} // namespace

TEST_CASE("slicer cuts 120 BPM sixteenths into exact frame ranges", "[unit][core][slicer]") {
    const auto result = audio_slice_plan_t::from(base_request());
    REQUIRE(result.diagnostics.empty());
    // One sixteenth at 120 BPM is 0.125 s = 6000 frames; 10 s gives 80 slices.
    REQUIRE(result.value.ranges.size() == 80);
    CHECK(result.value.ranges.front() == audio_slice_range_t{0, 6000});
    CHECK(result.value.ranges[1] == audio_slice_range_t{6000, 12000});
    CHECK(result.value.ranges.back() == audio_slice_range_t{474'000, 480'000});
}

TEST_CASE("slicer ranges are contiguous and cover the source", "[unit][core][slicer]") {
    auto request = base_request();
    request.beats_per_minute = {174'123, 1'000};
    request.division = 3;
    request.offset_seconds = {-17, 1000};
    const auto result = audio_slice_plan_t::from(request);
    REQUIRE(result.diagnostics.empty());
    std::uint64_t cursor = 0;
    for (const auto& range : result.value.ranges) {
        CHECK(range.begin_frame == cursor);
        CHECK(range.end_frame > range.begin_frame);
        cursor = range.end_frame;
    }
    CHECK(cursor == request.source_frames);
}

TEST_CASE("positive offset makes a lead-in slice unless disabled", "[unit][core][slicer]") {
    auto request = base_request();
    request.offset_seconds = {1, 4}; // 12000 frames
    auto result = audio_slice_plan_t::from(request);
    REQUIRE(result.diagnostics.empty());
    CHECK(result.value.ranges[0] == audio_slice_range_t{0, 12'000});
    CHECK(result.value.ranges[1] == audio_slice_range_t{12'000, 18'000});
    request.include_lead_in = false;
    result = audio_slice_plan_t::from(request);
    REQUIRE(result.diagnostics.empty());
    CHECK(result.value.ranges[0] == audio_slice_range_t{12'000, 18'000});
}

TEST_CASE("negative offset moves the grid earlier", "[unit][core][slicer]") {
    auto request = base_request();
    request.offset_seconds = {-1, 16}; // -3000 frames: boundaries at 3000, 9000, ...
    const auto result = audio_slice_plan_t::from(request);
    REQUIRE(result.diagnostics.empty());
    CHECK(result.value.ranges[0] == audio_slice_range_t{0, 3000});
    CHECK(result.value.ranges[1] == audio_slice_range_t{3000, 9000});
}

TEST_CASE("slicer boundaries do not drift on an 80 minute source", "[unit][core][slicer]") {
    auto request = base_request();
    request.beats_per_minute = {128'000'001, 1'000'000}; // irrational-looking tempo
    request.division = 1;
    request.source_frames = 80ULL * 60ULL * 48'000ULL;
    request.maximum_slices = 20'000;
    const auto result = audio_slice_plan_t::from(request);
    REQUIRE(result.diagnostics.empty());
    // 80 min at 128.000001 BPM: 10240.0001 beats, so 10241 slices with a short tail.
    REQUIRE(result.value.ranges.size() == 10'241);
    // Boundary 10240 = 10240 * 60/128.000001 s * 48000 frames, rounded to nearest.
    const auto expected = 10240ULL * 60ULL * 1'000'000ULL * 48'000ULL / 128'000'001ULL;
    CHECK(result.value.ranges[10'240].begin_frame >= expected);
    CHECK(result.value.ranges[10'240].begin_frame <= expected + 1);
}

TEST_CASE("tiny tail and ties follow the rounding mode", "[unit][core][slicer]") {
    auto request = base_request();
    request.sample_rate = 44'100;
    request.source_frames = 44'100;
    request.beats_per_minute = {90, 1};
    request.division = 1; // 2/3 s = 29400 frames
    auto result = audio_slice_plan_t::from(request);
    REQUIRE(result.diagnostics.empty());
    REQUIRE(result.value.ranges.size() == 2);
    CHECK(result.value.ranges[0] == audio_slice_range_t{0, 29'400});
    CHECK(result.value.ranges[1].end_frame == 44'100);

    request.beats_per_minute = {1, 1};
    request.division = 7; // 60/7 s * 44100 = 378000 frames: exact
    request.source_frames = 1'000'000;
    result = audio_slice_plan_t::from(request);
    REQUIRE(result.diagnostics.empty());
    CHECK(result.value.ranges[0].end_frame == 378'000);
    request.sample_rate = 44'101;
    request.rounding = sample_rounding_t::floor;
    const auto floored = audio_slice_plan_t::from(request);
    request.rounding = sample_rounding_t::ceil;
    const auto ceiled = audio_slice_plan_t::from(request);
    REQUIRE(floored.diagnostics.empty());
    REQUIRE(ceiled.diagnostics.empty());
    CHECK(ceiled.value.ranges[0].end_frame == floored.value.ranges[0].end_frame + 1);
}

TEST_CASE("invalid slicer inputs return diagnostics and no ranges", "[unit][core][slicer]") {
    const auto rejects = [](audio_slicer_request_t request, audio_slicer_error_code_t code) {
        const auto result = audio_slice_plan_t::from(request);
        CHECK_FALSE(result.diagnostics.empty());
        CHECK(result.value.ranges.empty());
        REQUIRE_FALSE(result.diagnostics.empty());
        CHECK(result.diagnostics.front().code == code);
    };
    auto request = base_request();
    request.beats_per_minute = {0, 1};
    rejects(request, audio_slicer_error_code_t::invalid_tempo);
    request = base_request();
    request.division = 0;
    rejects(request, audio_slicer_error_code_t::invalid_division);
    request = base_request();
    request.offset_seconds = {1, 0};
    rejects(request, audio_slicer_error_code_t::invalid_offset);
    request = base_request();
    request.sample_rate = 0;
    rejects(request, audio_slicer_error_code_t::invalid_sample_rate);
    request = base_request();
    request.source_frames = 0;
    rejects(request, audio_slicer_error_code_t::invalid_source_length);
    request = base_request();
    request.beats_per_minute = {1ULL << 40, 1};
    request.division = 1024;
    rejects(request, audio_slicer_error_code_t::slice_shorter_than_one_frame);
    request = base_request();
    request.maximum_slices = 10;
    rejects(request, audio_slicer_error_code_t::capacity_exceeded);
}

namespace {

auto diagnosed_slice_plans_preserve_error_only_reports() -> bool {
    const auto ready = audio_slice_plan_t::from(base_request());
    if (!ready.ok() || ready.value.ranges.size() != 80)
        return false;
    auto request = base_request();
    request.sample_rate = 0;
    const auto rejected = audio_slice_plan_t::from(request);
    return !rejected.ok() && rejected.value.ranges.empty() &&
           rejected.diagnostics.size() == 1 && rejected.diagnostics.front().is_error() &&
           rejected.diagnostics.front().code == audio_slicer_error_code_t::invalid_sample_rate &&
           rejected.diagnostics.front().message == "sample rate is out of range" &&
           ready.value.ranges.front() == audio_slice_range_t{0, 6000} &&
           ready.value.ranges.back() == audio_slice_range_t{474'000, 480'000};
}

} // namespace

TEST_CASE("diagnosed slicer plans preserve exact ranges and error-only diagnostic metadata",
          "[unit][core][slicer][result]") {
    CHECK(diagnosed_slice_plans_preserve_error_only_reports());
}

namespace {

struct chart_grid_t {
    measure_index_t measures;
    timing_index_t timing;

    static auto from(const std::string& bms) -> chart_grid_t {
        const auto parsed = parse_bms_bytes(std::as_bytes(std::span{bms.data(), bms.size()}),
            {.lane_profile_id = "bme-7k-outside-scratch"});
        REQUIRE(parsed.value.song);
        const auto& chart = *parsed.value.song->read_charts().front();
        auto measures = measure_index_t::from(chart);
        auto timing = timing_index_t::from(chart);
        REQUIRE(measures);
        REQUIRE(timing.value);
        return {std::move(*measures), std::move(*timing.value)};
    }
    [[nodiscard]] auto cuts(std::uint32_t division, std::uint64_t frames, std::size_t maximum = 1'000,
        std::optional<std::uint64_t> source_row = {}) const
        -> audio_slicer_outcome_t {
        return audio_slice_plan_t::from(chart_slicer_request_t{.measures = measures, .timing = timing,
            .division = division, .sample_rate = 48'000, .source_frames = frames,
            .source_row = source_row, .maximum_slices = maximum});
    }
};

} // namespace

TEST_CASE("chart cuts follow a tempo change", "[unit][core][slicer]") {
    // One measure at 120 BPM, then 240 BPM.
    const auto grid = chart_grid_t::from("#PLAYER 1\n#BPM 120\n#WAV01 a.wav\n#00011:01\n#00103:F0\n#00111:01\n");
    const auto plan = grid.cuts(4, 120'000);
    REQUIRE(plan.ok());
    CHECK(plan.value.ranges == std::vector<audio_slice_range_t>{{0, 24'000}, {24'000, 48'000}, {48'000, 72'000},
        {72'000, 96'000}, {96'000, 108'000}, {108'000, 120'000}});
}

TEST_CASE("chart cuts go on at the last tempo past the chart's end", "[unit][core][slicer]") {
    const auto grid = chart_grid_t::from("#PLAYER 1\n#BPM 120\n#WAV01 a.wav\n#00011:01\n#00103:F0\n#00111:01\n");
    const auto plan = grid.cuts(4, 960'000);
    REQUIRE(plan.ok());
    CHECK(plan.value.ranges.size() == 4 + (960'000 - 96'000) / 12'000);
    CHECK(plan.value.ranges.back() == audio_slice_range_t{948'000, 960'000});
}

TEST_CASE("chart cuts reject an unusable division and too many slices", "[unit][core][slicer]") {
    const auto grid = chart_grid_t::from("#PLAYER 1\n#BPM 120\n#WAV01 a.wav\n#00011:01\n");
    CHECK(grid.cuts(0, 48'000).diagnostics.front().code == audio_slicer_error_code_t::invalid_division);
    const auto crowded = grid.cuts(16, 480'000, 10);
    CHECK(crowded.value.ranges.empty());
    CHECK(crowded.diagnostics.front().code == audio_slicer_error_code_t::capacity_exceeded);
}

TEST_CASE("chart cuts count from where the chart starts the sound", "[unit][core][slicer]") {
    const auto grid = chart_grid_t::from("#PLAYER 1\n#BPM 120\n#WAV01 a.wav\n#00011:01\n#00103:F0\n#00111:01\n");
    const auto rows = grid.measures.entries.front().row_capacity;
    // An eighth note after the first beat, so the first quarter is cut short.
    const auto plan = grid.cuts(4, 96'000, 1'000, rows / 8);
    REQUIRE(plan.ok());
    CHECK(std::vector(plan.value.ranges.begin(), plan.value.ranges.begin() + 5) ==
          std::vector<audio_slice_range_t>{{0, 12'000}, {12'000, 36'000}, {36'000, 60'000},
                                          {60'000, 84'000}, {84'000, 96'000}});
    // From the second measure on, only its faster tempo is left.
    CHECK(grid.cuts(4, 24'000, 1'000, rows).value.ranges ==
          std::vector<audio_slice_range_t>{{0, 12'000}, {12'000, 24'000}});
}

TEST_CASE("the grid behind a waveform numbers the chart's measures through a tempo change", "[unit][core][slicer]") {
    using lines_t = std::vector<source_grid_t::line_t>;
    const auto chart = chart_grid_t::from("#PLAYER 1\n#BPM 120\n#WAV01 a.wav\n#00011:01\n#00103:F0\n#00111:01\n");
    const auto request = [&](std::optional<std::uint64_t> source_row) {
        return chart_slicer_request_t{.measures = chart.measures, .timing = chart.timing, .division = 64,
                                      .sample_rate = 48'000, .source_frames = 130'000, .source_row = source_row};
    };
    const auto grid = source_grid_t::from(request({}));
    CHECK(grid.frames_per_measure == 96'000.0);
    CHECK(grid.lines == lines_t{{0, 0}, {24'000, {}}, {48'000, {}}, {72'000, {}},
                                {96'000, 1}, {108'000, {}}, {120'000, {}}});

    const auto later = source_grid_t::from(request(chart.measures.entries[1].absolute_begin_row));
    CHECK(later.frames_per_measure == 48'000.0);
    REQUIRE(later.lines.size() == 11);
    CHECK(later.lines.front() == source_grid_t::line_t{0, 1});
}

TEST_CASE("the grid of a typed tempo starts at its first beat", "[unit][core][slicer]") {
    auto request = base_request();
    request.source_frames = 100'000;
    request.offset_seconds = {1, 4};
    const auto grid = source_grid_t::from(request);
    CHECK(grid.frames_per_measure == 96'000.0);
    CHECK(grid.lines == std::vector<source_grid_t::line_t>{{12'000, 0}, {36'000, {}}, {60'000, {}}, {84'000, {}}});

    request.offset_seconds = {-3, 2}; // three beats before the source
    CHECK(source_grid_t::from(request).lines.front() == source_grid_t::line_t{0, {}});
    CHECK(source_grid_t::from(request).lines[1] == source_grid_t::line_t{24'000, 1});
}
