#include "sys/audio/compose_onset_analysis.h"

#include <wormedit/audio/source_registry.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

namespace {
using wormedit::audio::output_sample_rate;
using wormedit::sys::compose_onset_analysis_t;

constexpr double rate = output_sample_rate;
// Detected onsets must land within 3 ms of the attack.
constexpr std::uint64_t tolerance = 3 * output_sample_rate / 1000;
// Sustained tones start here.
constexpr double begin_seconds = 0.2;
constexpr auto begin_frame = static_cast<std::uint64_t>(begin_seconds * rate);

struct signal_t {
    std::vector<float> stereo;
    explicit signal_t(double seconds) : stereo(2 * static_cast<std::size_t>(seconds * rate), 0.0f) {}
    [[nodiscard]] auto frames() const -> std::size_t { return stereo.size() / 2; }
    void add(std::size_t frame, float value) {
        if (frame >= frames()) return;
        stereo[2 * frame] += value;
        stereo[2 * frame + 1] += value;
    }
};

// A decaying noise burst; `bright` differentiates the noise so its energy sits in the highs.
void add_burst(signal_t& signal, std::uint64_t at, float amplitude, bool bright, std::mt19937& random) {
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    float previous{};
    for (std::size_t i = 0; i < static_cast<std::size_t>(0.06 * rate); ++i) {
        const auto sample = noise(random);
        const auto value = bright ? (sample - previous) * 0.5f : sample;
        previous = sample;
        signal.add(at + i, amplitude * value * static_cast<float>(std::exp(-static_cast<double>(i) / (0.012 * rate))));
    }
}

// A tone from `begin` on.
void add_tone(signal_t& signal, double hz, float amplitude, double vibrato_hz = 0.0) {
    double phase{};
    for (auto i = static_cast<std::size_t>(begin_seconds * rate); i < signal.frames(); ++i) {
        const auto t = static_cast<double>(i) / rate;
        phase += 2 * std::numbers::pi * hz * (1 + 0.01 * std::sin(2 * std::numbers::pi * vibrato_hz * t)) / rate;
        signal.add(i, amplitude * static_cast<float>(std::sin(phase)));
    }
}

// An abrupt end clicks; real songs fade.
void fade_out(signal_t& signal) {
    const auto fade = static_cast<std::size_t>(0.1 * rate);
    for (std::size_t i = 0; i < fade; ++i) {
        const auto frame = signal.frames() - fade + i;
        const auto gain = 1.0f - static_cast<float>(i) / static_cast<float>(fade);
        signal.stereo[2 * frame] *= gain;
        signal.stereo[2 * frame + 1] *= gain;
    }
}

auto analyze(const signal_t& signal) -> std::vector<std::uint64_t> {
    return compose_onset_analysis_t::from(signal.stereo, output_sample_rate).frames;
}

auto distance(std::uint64_t a, std::uint64_t b) -> std::uint64_t { return a > b ? a - b : b - a; }

// Every attack is found within the tolerance, and nothing else is.
void check_matches(const std::vector<std::uint64_t>& found, const std::vector<std::uint64_t>& attacks) {
    CAPTURE(found, attacks);
    REQUIRE(found.size() == attacks.size());
    for (std::size_t i = 0; i < attacks.size(); ++i) CHECK(distance(found[i], attacks[i]) <= tolerance);
}

auto attacks_every(double seconds, std::size_t count, double first) -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> attacks;
    for (std::size_t i = 0; i < count; ++i)
        attacks.push_back(static_cast<std::uint64_t>((first + seconds * static_cast<double>(i)) * rate));
    return attacks;
}
} // namespace

TEST_CASE("Spectral onsets place percussive attacks over silence", "[sys][compose-onsets]") {
    signal_t signal(4.0);
    std::mt19937 random(7);
    const auto attacks = attacks_every(0.37, 9, 0.25);
    for (const auto at : attacks) add_burst(signal, at, 0.6f, false, random);
    check_matches(analyze(signal), attacks);
}

TEST_CASE("Spectral onsets find quiet hi-hats over a loud sustained chord", "[sys][compose-onsets]") {
    signal_t signal(4.0);
    for (const auto hz : {220.0, 277.18, 329.63}) add_tone(signal, hz, 0.25f);
    fade_out(signal);
    std::mt19937 random(11);
    const auto attacks = attacks_every(0.25, 12, 0.5);
    for (const auto at : attacks) add_burst(signal, at, 0.08f, true, random);
    auto found = analyze(signal);
    REQUIRE_FALSE(found.empty());
    CHECK(distance(found.front(), begin_frame) <= tolerance);
    found.erase(found.begin());
    check_matches(found, attacks);
}

TEST_CASE("Spectral onsets find every note of a fast chip arpeggio", "[sys][compose-onsets]") {
    // A square wave whose level never changes: only the pitch marks its 16ths at 250 BPM.
    signal_t signal(4.0);
    const auto attacks = attacks_every(0.06, 60, begin_seconds);
    constexpr std::array<int, 8> semitones{0, 3, 7, 12, 10, 7, 3, 2};
    double phase{};
    for (std::size_t note = 0; note + 1 < attacks.size(); ++note) {
        const auto hz = 440.0 * std::exp2(semitones[note % semitones.size()] / 12.0);
        for (auto frame = attacks[note]; frame < attacks[note + 1]; ++frame) {
            phase += 2 * std::numbers::pi * hz / rate;
            double value{};
            for (int harmonic = 1; harmonic <= 13; harmonic += 2) value += std::sin(harmonic * phase) / harmonic;
            signal.add(frame, 0.3f * static_cast<float>(value));
        }
    }
    const auto found = analyze(signal);
    CAPTURE(found);
    for (std::size_t note = 0; note + 1 < attacks.size(); ++note) {
        CAPTURE(note, attacks[note]);
        CHECK(std::ranges::any_of(found, [&](auto frame) { return distance(frame, attacks[note]) <= tolerance; }));
    }
}

TEST_CASE("Spectral onsets find the quiet hits between the loud ones of a stream", "[sys][compose-onsets]") {
    signal_t signal(4.0);
    std::mt19937 random(13);
    const auto attacks = attacks_every(0.085, 40, 0.25);
    for (std::size_t hit = 0; hit < attacks.size(); ++hit)
        add_burst(signal, attacks[hit], hit % 2 == 0 ? 0.6f : 0.15f, hit % 2 != 0, random);
    check_matches(analyze(signal), attacks);
}

TEST_CASE("Spectral onsets ignore slow swells and vibrato", "[sys][compose-onsets]") {
    signal_t swell(4.0);
    std::mt19937 random(3);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    for (std::size_t i = 0; i < swell.frames(); ++i)
        swell.add(i, 0.5f * static_cast<float>(i) / static_cast<float>(swell.frames()) * noise(random));
    CHECK(analyze(swell).size() <= 1);

    signal_t vibrato(4.0);
    add_tone(vibrato, 440.0, 0.5f, 6.0);
    fade_out(vibrato);
    const auto found = analyze(vibrato);
    CAPTURE(found);
    REQUIRE(found.size() == 1);
    CHECK(distance(found.front(), begin_frame) <= tolerance);
}

TEST_CASE("Spectral onsets of silence and empty input are empty", "[sys][compose-onsets]") {
    CHECK(analyze(signal_t(1.0)).empty());
    CHECK(compose_onset_analysis_t::from(std::span<const float>{}, output_sample_rate).frames.empty());
    const auto onsets = compose_onset_analysis_t{.frames = {10, 20, 30}};
    CHECK(onsets.between(15, 31) == std::vector<std::uint64_t>{20, 30});
    CHECK(onsets.between(31, 15).empty());
}

TEST_CASE("Spectral onsets of a decoded binding match its frames", "[sys][compose-onsets]") {
    signal_t signal(2.0);
    std::mt19937 random(5);
    const auto attacks = attacks_every(0.4, 4, 0.3);
    for (const auto at : attacks) add_burst(signal, at, 0.6f, false, random);
    wormedit::audio::decoded_source_registry_t sources;
    const auto source = sources.create_generated_source({.source = {"onsets", "v1"},
        .interleaved_stereo = signal.stereo});
    REQUIRE(source);
    std::atomic<unsigned> progress{};
    const auto analysis = compose_onset_analysis_t::from(sources, *source, {}, &progress);
    REQUIRE(analysis);
    CHECK(progress.load() == 100);
    CHECK(analysis->frames == analyze(signal));
    check_matches(analysis->frames, attacks);
}
