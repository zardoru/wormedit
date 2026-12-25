#include "../support/temporary_directory.h"

#include <wormedit/audio/slice_content.h>
#include <wormedit/audio/slice_render.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <fstream>
#include <numbers>
#include <span>
#include <vector>

using namespace wormedit;
using namespace wormedit::audio;

namespace {

constexpr std::uint64_t step = 11'025; // a quarter of a second

// A source built one step at a time, then decoded like any imported file.
struct stem_t {
    std::vector<float> samples;

    void rest() { samples.insert(samples.end(), step * output_channel_count, 0.0F); }
    // Strikes and decays unless it sustains; `phase_steps` continues a note from earlier steps.
    void note(double frequency, bool decays = true, std::uint64_t phase_steps = 0) {
        for (std::uint64_t frame = 0; frame < step; ++frame) {
            const auto seconds = static_cast<double>(frame + phase_steps * step) / output_sample_rate;
            const auto level = decays ? 0.5 * std::exp(-seconds * 12.0) : 0.4;
            const auto value = static_cast<float>(level * std::sin(2.0 * std::numbers::pi * frequency * seconds));
            samples.insert(samples.end(), {value, value});
        }
    }
    [[nodiscard]] auto cuts() const -> std::vector<audio_slice_range_t> {
        std::vector<audio_slice_range_t> ranges;
        for (std::uint64_t begin = 0; begin < samples.size() / output_channel_count; begin += step)
            ranges.push_back({begin, begin + step});
        return ranges;
    }
    [[nodiscard]] auto content(const slice_content_options_t& options) const -> slice_content_t {
        return content(options, cuts());
    }
    [[nodiscard]] auto content(const slice_content_options_t& options, std::span<const audio_slice_range_t> ranges) const
        -> slice_content_t {
        const auto directory = test::temporary_directory_t::from();
        REQUIRE(directory);
        const auto file = directory->path() / "stem.wav";
        std::ofstream{file, std::ios::binary} << encode_wav_pcm16(samples, output_sample_rate);
        decoder_t decoder;
        REQUIRE(decoder.open(file));
        auto content = slice_content_t::from(decoder, ranges, options);
        REQUIRE(content);
        return std::move(*content);
    }
};

} // namespace

TEST_CASE("Slice content shares one sound between repeats and skips silence", "[unit][audio][slicer]") {
    stem_t stem;
    stem.note(440.0);
    stem.note(660.0);
    stem.rest();
    stem.rest();
    stem.note(440.0);

    const auto content = stem.content({});
    CHECK(content.sounds == std::vector<audio_slice_range_t>{{0, step}, {step, 2 * step}});
    CHECK(content.silences == std::vector<audio_slice_range_t>{{2 * step, 4 * step}});
    REQUIRE(content.events.size() == 3);
    CHECK(content.events.back() == slice_event_t{.range = {4 * step, 5 * step}, .sound = 0, .is_repeat = true});
}

TEST_CASE("Slice content keeps every cut when its savings are off", "[unit][audio][slicer]") {
    stem_t stem;
    stem.note(440.0);
    stem.rest();
    stem.note(440.0);

    const auto content = stem.content({.skip_silence = false, .reuse_repeats = false});
    CHECK(content.sounds == stem.cuts());
    CHECK(content.events.size() == 3);
    CHECK(content.silences.empty());
}

TEST_CASE("Slice content keeps a held note whole but still cuts at the next strike", "[unit][audio][slicer]") {
    stem_t stem;
    for (std::uint64_t index = 0; index < 3; ++index) stem.note(440.0, false, index);
    stem.rest();
    stem.note(660.0);

    CHECK(stem.content({.join_held = false}).events.size() == 4);
    const auto content = stem.content({.join_held = true});
    REQUIRE(content.events.size() == 2);
    CHECK(content.events.front().range.begin_frame == 0);
    CHECK(content.events.front().range.end_frame >= 3 * step);
    CHECK(content.events.back().range.begin_frame == 4 * step);
}

TEST_CASE("Slice content tells close pitches and different levels apart", "[unit][audio][slicer]") {
    stem_t stem;
    stem.note(440.0);
    stem.note(466.2);
    const auto quiet_begin = stem.samples.size();
    stem.note(440.0);
    for (auto index = quiet_begin; index < stem.samples.size(); ++index) stem.samples[index] *= 0.5F;
    CHECK(stem.content({}).sounds.size() == 3);
}

TEST_CASE("Slice content stops when it is asked to", "[unit][audio][slicer]") {
    stem_t stem;
    stem.note(440.0);
    const auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto file = directory->path() / "stem.wav";
    std::ofstream{file, std::ios::binary} << encode_wav_pcm16(stem.samples, output_sample_rate);
    decoder_t decoder;
    REQUIRE(decoder.open(file));
    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(slice_content_t::from(decoder, stem.cuts(), {.stop = stop.get_token()}));
}

TEST_CASE("Slice content can end a piece where it falls silent", "[unit][audio][slicer]") {
    stem_t stem;
    stem.note(440.0, false);
    stem.rest();
    const std::array cut{audio_slice_range_t{0, 2 * step}};
    CHECK(stem.content({.trim_tails = false}, cut).sounds == std::vector{cut.front()});
    const auto trimmed = stem.content({.trim_tails = true}, cut);
    REQUIRE(trimmed.sounds.size() == 1);
    CHECK(trimmed.sounds.front().begin_frame == 0);
    CHECK(trimmed.sounds.front().end_frame <= step);
    CHECK(trimmed.sounds.front().end_frame + 10 > step);
    CHECK(trimmed.events.front().range == trimmed.sounds.front());
}

namespace {
// Half a second of a reverse reverb that grows into a note: silence, swell, swell, note, note.
auto swelling_stem() -> stem_t {
    stem_t stem;
    stem.rest();
    for (std::uint64_t frame = 0; frame < 2 * step; ++frame) {
        const auto place = static_cast<double>(frame) / static_cast<double>(2 * step);
        const auto wave = std::sin(static_cast<double>(frame) * 0.31) * std::sin(static_cast<double>(frame) * 0.0173 + 1.0);
        const auto value = static_cast<float>(0.2 * place * place * wave);
        stem.samples.insert(stem.samples.end(), {value, value});
    }
    stem.note(440.0);
    stem.note(330.0);
    return stem;
}
} // namespace

TEST_CASE("A swell in front of the first note is not taken for the note", "[unit][audio][slicer]") {
    const auto content = swelling_stem().content({});
    REQUIRE(content.first_sound_frame);
    REQUIRE(content.first_attack_frame);
    CHECK(*content.first_sound_frame < step + step);
    // Within a millisecond of the strike.
    CHECK(*content.first_attack_frame + 44 >= 3 * step);
    CHECK(*content.first_attack_frame <= 3 * step + 44);

    stem_t plain;
    plain.rest();
    plain.note(440.0);
    const auto struck = plain.content({});
    CHECK(struck.first_attack_frame == struck.first_sound_frame);
}

TEST_CASE("What sounds before the first beat stays a slice of its own", "[unit][audio][slicer]") {
    const auto stem = swelling_stem();
    const std::vector<audio_slice_range_t> ranges{{0, 3 * step}, {3 * step, 4 * step}, {4 * step, 5 * step}};
    const auto content = stem.content({.join_held = true, .lead_in_end = 3 * step}, ranges);
    REQUIRE(content.events.size() == 3);
    CHECK(content.events.front().range.begin_frame == *content.first_sound_frame);
    CHECK(content.events.front().range.end_frame == 3 * step);

    stem_t late;
    late.rest();
    late.note(440.0);
    const std::vector<audio_slice_range_t> silent_lead{{0, step}, {step, 2 * step}};
    CHECK(late.content({.skip_silence = false, .lead_in_end = step}, silent_lead).events.size() == 1);
}
