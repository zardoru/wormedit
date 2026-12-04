#include <wormedit/audio/audition_bridge.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>

namespace {

using namespace wormedit::audio;

void require_audition(bool condition) { REQUIRE(condition); }
void check_audition(bool condition) { CHECK(condition); }

auto source(const char* name) -> audio_source_identity_t {
    return {name, "revision:1"};
}

auto clip(const char* name, std::uint64_t start = 0, std::uint64_t count = 4, float gain = 1.0F)
    -> audition_clip_t {
    return {
        .source = source(name), .source_start_frame = start, .frame_count = count, .gain = gain};
}

} // namespace

TEST_CASE("audition bridge mixes exact source ranges and simultaneous layers",
          "[unit][audio][audition-bridge][polyphony]") {
    decoded_block_cache_t cache;
    std::array<float, 16> first{};
    std::array<float, 16> second{};
    std::fill(first.begin() + 8, first.end(), 0.2F);
    std::fill(second.begin() + 8, second.end(), 0.3F);
    REQUIRE(cache.store({.source = source("first")}, 8, first).has_value());
    REQUIRE(cache.store({.source = source("second")}, 8, second).has_value());
    transport_t transport{cache, 4};
    audition_transport_bridge_t bridge{transport};
    const std::array clips{clip("first", 4, 4), clip("second", 4, 4)};

    const auto started = bridge.start_clips(clips);
    REQUIRE(started);
    CHECK(started.value().scheduled_layers == 2);
    std::array<float, 8> output{};
    const auto mixed = transport.mix_frames(started.value().token, 0, output);
    CHECK(mixed.status == std::monostate{});
    CHECK(mixed.voices_mixed == 2);
    CHECK(mixed.missing_blocks == 0);
    for (const auto sample : output) {
        CHECK(sample == Catch::Approx(0.5F));
    }
}

TEST_CASE("audition bridge replaces generations and rejects invalid input before replacement",
          "[unit][audio][audition-bridge][generation]") {
    decoded_block_cache_t cache;
    transport_t transport{cache, 4};
    audition_transport_bridge_t bridge{transport};
    const std::array initial{clip("first")};
    const auto first = bridge.start_clips(initial);
    require_audition(first.has_value());

    const std::array invalid{clip("bad", std::numeric_limits<std::uint64_t>::max(), 2)};
    check_audition(bridge.start_clips(invalid) == std::unexpected(wormedit::failure_code_t::invalid_data));
    check_audition(transport.is_current(first.value().token));

    const std::array replacement{clip("second")};
    const auto second = bridge.start_clips(replacement);
    require_audition(second.has_value());
    check_audition(second.value().token != first.value().token);
    check_audition(!transport.is_current(first.value().token));
    check_audition(transport.is_current(second.value().token));
}

TEST_CASE("audition bridge bounds layers and atomically rejects or stops sessions",
          "[unit][audio][audition-bridge][capacity][stop]") {
    decoded_block_cache_t cache;
    transport_t transport{cache, 1};
    audition_transport_bridge_t bridge{transport, 2};
    const auto previous = transport.start();
    require_audition(previous.has_value());
    const std::array too_many{clip("one"), clip("two"), clip("three")};
    check_audition(bridge.start_clips(too_many) == std::unexpected(wormedit::failure_code_t::capacity_exceeded));
    check_audition(transport.is_current(*previous));

    const std::array over_transport_capacity{clip("one"), clip("two")};
    const auto rejected = bridge.start_clips(over_transport_capacity);
    check_audition(rejected == std::unexpected(wormedit::failure_code_t::capacity_exceeded));
    check_audition(!rejected.has_value());
    check_audition(!transport.is_current(*previous));
    check_audition(transport.scheduled_voice_count() == 0);

    const std::array accepted{clip("one")};
    const auto started = bridge.start_clips(accepted);
    require_audition(started.has_value());
    const auto stopped = bridge.stop();
    check_audition(stopped.scheduled_voices == 1);
    check_audition(stopped.voices_by_kind[static_cast<std::size_t>(voice_kind_t::click_preview)] == 1);
    check_audition(!transport.is_current(started.value().token));
}
