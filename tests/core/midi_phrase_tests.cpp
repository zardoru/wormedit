#include <wormedit/core/midi_phrase.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit;

namespace {

auto read(std::string_view bytes) -> result_t<midi_phrase_t, std::string> {
    return midi_phrase_t::from(std::as_bytes(std::span{bytes.data(), bytes.size()}));
}

template <std::size_t Size>
constexpr auto raw(const char (&text)[Size]) -> std::string_view { return {text, Size - 1}; }

auto track(std::string_view events) -> std::string {
    std::string chunk{"MTrk\0\0", 6};
    chunk.push_back(static_cast<char>(events.size() >> 8U));
    chunk.push_back(static_cast<char>(events.size()));
    return chunk.append(events);
}

const std::string header{raw("MThd\0\0\0\6\0\1\0\2\0\x60")}; // format 1, 96 ticks a beat

void check_error(std::string_view bytes, std::string_view beginning,
                 std::source_location at = std::source_location::current()) {
    INFO("file at line " << at.line());
    const auto phrase = read(bytes);
    REQUIRE_FALSE(phrase);
    CHECK(phrase.error().starts_with(beginning));
}

auto phrase(std::vector<midi_note_t> notes) -> midi_phrase_t {
    return {.ticks_per_beat = 96, .notes = std::move(notes)};
}

auto recorded_notes(const midi_division_t& division) -> std::vector<std::size_t> {
    std::vector<std::size_t> notes;
    for (const auto& use : division.uses) notes.push_back(use.recorded_note);
    return notes;
}

auto voices(const midi_division_t& division) -> std::vector<std::size_t> {
    std::vector<std::size_t> notes;
    for (const auto& use : division.uses) notes.push_back(use.voice);
    return notes;
}

} // namespace

TEST_CASE("a MIDI file gives the notes of all its tracks and its first tempo", "[core][midi]") {
    // 140 BPM; then C4 with running status, ended by velocity 0, among events that are no notes.
    const auto conductor = track(raw("\0\xFF\x51\3\6\x8A\x1B\0\xFF\x2F\0"));
    const auto lead = track(raw("\0\xC0\5\0\xF0\2\1\xF7\0\x90\x3C\x64\x60\x3C\0\x81\0\x3E\x50\x30\x80\x3E\0\0\xFF\x2F\0"));
    const auto read_phrase = read(header + conductor + "junk" + std::string{raw("\0\0\0\1x")} + lead);
    REQUIRE(read_phrase);
    CHECK(read_phrase->ticks_per_beat == 96);
    REQUIRE(read_phrase->beats_per_minute);
    CHECK(static_cast<int>(*read_phrase->beats_per_minute + 0.5) == 140);
    CHECK(read_phrase->notes == std::vector<midi_note_t>{{0, 96, 60, 100}, {224, 48, 62, 80}});
}

TEST_CASE("a note without an end lasts as long as its track, and doubled notes count once", "[core][midi]") {
    const auto held = track(raw("\0\x90\x3C\x64\x60\xFF\x2F\0"));
    const auto short_one = track(raw("\0\x91\x3C\x64\x20\x81\x3C\0\0\xFF\x2F\0"));
    const auto read_phrase = read(header + held + short_one);
    REQUIRE(read_phrase);
    CHECK(read_phrase->notes == std::vector<midi_note_t>{{0, 96, 60, 100}});
}

TEST_CASE("a MIDI file that cannot give notes on beats says why", "[core][midi]") {
    const auto note = track(raw("\0\x90\x3C\x64\x60\x3C\0"));
    check_error("RIFF", "This is not a MIDI file.");
    check_error("", "This is not a MIDI file.");
    check_error(header, "The MIDI file has no notes.");
    check_error(header + note.substr(0, note.size() - 1), "The MIDI file is damaged.");
    check_error(header + track(raw("\0\x3C\x64")), "The MIDI file is damaged.");
    check_error(header + track(raw("\0\x90\x3C")), "The MIDI file is damaged.");
    check_error(header + track(raw("\xFF\xFF\xFF\xFF\1\x90\x3C\x64")), "The MIDI file is damaged.");
    check_error(std::string{raw("MThd\0\0\0\6\0\2\0\1\0\x60")} + note, "The MIDI file holds separate");
    check_error(std::string{raw("MThd\0\0\0\6\0\0\0\1\xE7\x28")} + note, "The MIDI file counts video");
}

TEST_CASE("a written MIDI phrase reads back the same", "[core][midi]") {
    // The gap needs more than one byte, and the second note starts where the first ends.
    auto written = phrase({{0, 96, 60, 100}, {96, 48, 60, 90}, {200'000, 20'000, 72, 127}});
    written.beats_per_minute = 120.0;
    CHECK(read(written.to_bytes()) == written);
}

TEST_CASE("notes that sound alike are recorded once, one after another on beats", "[core][midi]") {
    const auto division = midi_division_t::from(phrase({
        {0, 96, 60, 100}, {200, 100, 60, 104}, // alike: the longer one is recorded
        {400, 48, 60, 100},                    // shorter
        {600, 96, 60, 40},                     // softer
        {800, 96, 48, 100},                    // lower
    }), {});
    CHECK(recorded_notes(division) == std::vector<std::size_t>{3, 3, 1, 2, 0});
    CHECK(division.recording.notes == std::vector<midi_note_t>{
        {0, 96, 48, 100}, {192, 48, 60, 100}, {384, 96, 60, 40}, {576, 100, 60, 102}});
    CHECK(division.end_tick == 864);
    CHECK(division.voices == std::vector<std::size_t>{1, 1, 1, 1});
}

TEST_CASE("a longer tail moves the recorded notes apart", "[core][midi]") {
    const auto division = midi_division_t::from(phrase({{0, 96, 60, 100}, {96, 96, 62, 100}}), {.tail_beats = 4});
    CHECK(division.recording.notes.back().tick == 5 * 96);
    CHECK(division.end_tick == 10 * 96);
}

TEST_CASE("a note that repeats before its tail is over gets another copy", "[core][midi]") {
    const auto roll = phrase({{0, 24, 60, 100}, {24, 24, 60, 100}, {48, 24, 60, 100}, {96, 24, 60, 100}});
    const auto overlapped = midi_division_t::from(roll, {});
    CHECK(voices(overlapped) == std::vector<std::size_t>{0, 1, 2, 0});
    CHECK(overlapped.voices == std::vector<std::size_t>{3});
    const auto single = midi_division_t::from(roll, {.overlap_repeats = false});
    CHECK(voices(single) == std::vector<std::size_t>{0, 0, 0, 0});
    CHECK(single.voices == std::vector<std::size_t>{1});
}
