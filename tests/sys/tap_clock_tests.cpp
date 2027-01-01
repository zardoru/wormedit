#include "sys/audio/tap_clock.h"
#include "sys/audio/tap_timing_runtime.h"

#include <catch2/catch_test_macros.hpp>

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "sys/audio/chart_preview_state.h"

#include <array>
#include <utility>
#endif

#include <SDL3/SDL_timer.h>

using namespace wormedit;
using namespace wormedit::sys;

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
namespace {

void check_meter_at_cut(tap_clock_t& clock, runtime::chart_preview_t::compiled_t& compiled,
                        std::int64_t milliseconds, std::uint16_t beats) {
    CAPTURE(milliseconds);
    const std::array cuts{export_cut_t{.id = object_id_t{7}, .end_milliseconds = milliseconds}};
    const auto cut_timeline = export_cut_timeline_t::from(cuts);
    REQUIRE(cut_timeline.ok());
    auto frames = export_cut_frame_timeline_t::from(cut_timeline.value, audio::output_sample_rate);
    REQUIRE(frames.ok());
    compiled.cut_frames = std::move(frames.value);
    const auto snapshot = clock.read();
    CHECK(snapshot.beats_per_measure == beats);
    CHECK_FALSE(snapshot.playing);
}

} // namespace

TEST_CASE("Tap clock reads the source meter across a measure boundary without opening audio", "[sys][tap-clock]") {
    const song_document_t document{
        .id = song_id_t{1},
        .revision = 9,
        .charts = {{.id = chart_id_t{2},
                    .measures = {{.id = measure_id_t{3}},
                                 {.id = measure_id_t{4}, .definition = {.length = {3, 4}, .meter = meter_t{3, 4}}},
                                 {.id = measure_id_t{5}, .definition = {.length = {1, 1}}}},
                    .bpms = {{.id = object_id_t{6}, .position = {measure_id_t{3}, 0}, .beats_per_minute = {120, 1}}}}},
    };
    audio::decoded_source_registry_t sources;
    audio::decoded_block_cache_t cache;
    audio::transport_t transport{cache};
    audio::preview_transport_bridge_t bridge{transport};
    audio::preview_session_t session{sources, transport, bridge};
    sdl_preview_output_t output{session};
    runtime::chart_preview_t preview;
    auto& compiled = preview.compiled.get_or_build(runtime::chart_preview_t::source_key_t{
        .chart = document.charts.front().id, .document_revision = document.revision},
        [] { return runtime::chart_preview_t::compiled_t{}; });
    auto timing = timing_index_t::from(document.charts.front());
    REQUIRE(timing.value);
    compiled.timing = std::move(*timing.value);
    compiled.schedule.emplace();
    tap_clock_t clock{document, preview, bridge, output};

    CHECK(clock.read().beats_per_measure == 4);
    // An unopened output stays at frame zero. Vary the cut's end to move that
    // collapsed frame either side of the two-second meter change.
    check_meter_at_cut(clock, compiled, 1'999, 4);
    check_meter_at_cut(clock, compiled, 2'000, 3);
    check_meter_at_cut(clock, compiled, 3'500, 3);
}
#else
TEST_CASE("Tap clock without a decoder reports observation time", "[sys][tap-clock]") {
    tap_clock_t clock;
    const auto before = SDL_GetTicksNS();
    const auto snapshot = clock.read();
    CHECK(snapshot.observed_ns >= before);
    CHECK(snapshot.observed_ns <= SDL_GetTicksNS());
    CHECK_FALSE(snapshot.source_frame);
    CHECK_FALSE(snapshot.playing);
    CHECK(snapshot.epoch == 0);
}
#endif
