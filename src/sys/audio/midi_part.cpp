#include "sys/audio/midi_part.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace wormedit::sys {

auto midi_part_t::from(const midi_phrase_t& phrase, const typed_tempo_t& tempo, std::uint32_t rate,
                       std::uint64_t start_frame) -> midi_part_t {
    return {.phrase = phrase, .rate = rate, .start_frame = start_frame,
            .offset_frames = tempo.offset_frames(rate), .frames_per_beat = tempo.frames_per_beat(rate)};
}

auto midi_part_t::frame_at(std::uint64_t tick) const -> double {
    constexpr double maximum_frame = 1.0e15; // past any sound's end
    return std::min(maximum_frame, std::round(static_cast<double>(start_frame) + offset_frames +
                                              phrase.elapsed_beats(tick) * frames_per_beat));
}

auto midi_part_t::cut_frames(const rational_t& chord_spread) const -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> frames;
    for (const auto note : phrase.chord_starts(chord_spread))
        if (const auto frame = frame_at(phrase.notes[note].tick); frame >= 0) frames.push_back(static_cast<std::uint64_t>(frame));
    const auto doubled = std::ranges::unique(frames);
    frames.erase(doubled.begin(), doubled.end());
    return frames;
}

auto midi_part_t::build_view(const rational_t& chord_spread) const -> ui::audio_midi_view_t {
    const auto shown_frame = [&](std::uint64_t tick) { return static_cast<std::uint64_t>(std::max(0.0, frame_at(tick))); };
    const auto chords = phrase.chord_starts(chord_spread);
    ui::audio_midi_view_t view{.frames_per_beat = frames_per_beat, .sample_rate = rate};
    view.uses.assign(chords.size(), {.sounds = 1});
    std::size_t chord{};
    for (std::size_t index = 0; index < phrase.notes.size(); ++index) {
        const auto& note = phrase.notes[index];
        if (chord + 1 < chords.size() && chords[chord + 1] == index) ++chord;
        ++view.uses[chord].notes;
        view.file.notes.push_back({.begin_frame = shown_frame(note.tick), .end_frame = shown_frame(note.tick + note.length),
                                   .pitch = note.pitch, .velocity = note.velocity, .group = chord});
        view.file.end_frame = std::max(view.file.end_frame, view.file.notes.back().end_frame);
    }
    return view;
}

auto midi_part_t::aligned_offset(std::uint64_t first_sound_frame, std::uint64_t first_attack_frame,
                                 const rational_t& chord_spread) const -> std::string {
    constexpr double close_enough_seconds = 0.001, attack_window_seconds = 0.005;
    const auto first = frame_at(phrase.notes.front().tick);
    const auto chords = phrase.chord_starts(chord_spread);
    const auto chord_end = chords.size() > 1 ? chords[1] : phrase.notes.size();
    // The loudest strike of a strummed chord need not be its first.
    const auto strum = frame_at(phrase.notes[chord_end - 1].tick) - first;
    const auto swell = static_cast<double>(first_attack_frame - first_sound_frame);
    const bool is_strummed = strum > 0 && swell <= strum + attack_window_seconds * rate;
    const auto moved = static_cast<double>(is_strummed ? first_sound_frame : first_attack_frame) - first;
    if (std::abs(moved) < close_enough_seconds * rate) return {};
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.4f", (offset_frames + moved) / rate);
    return text.data();
}

} // namespace wormedit::sys
