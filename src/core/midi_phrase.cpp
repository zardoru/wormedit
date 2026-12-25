#include <wormedit/core/midi_phrase.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <utility>

namespace wormedit {
namespace {

constexpr double microseconds_per_minute = 60'000'000.0;
constexpr std::uint8_t note_off = 0x80, note_on = 0x90, tempo_meta = 0x51, end_of_track_meta = 0x2F;

// Reads big-endian values. Past the end it returns zeros and stays failed.
class midi_reader_t {
  public:
    explicit midi_reader_t(std::span<const std::byte> bytes) : bytes_(bytes) {}

    [[nodiscard]] auto is_done() const -> bool { return failed_ || bytes_.empty(); }
    [[nodiscard]] auto has_failed() const -> bool { return failed_; }

    auto take(std::size_t count) -> std::span<const std::byte> {
        if (count > bytes_.size()) {
            failed_ = true;
            return {};
        }
        const auto taken = bytes_.first(count);
        bytes_ = bytes_.subspan(count);
        return taken;
    }
    auto take_number(std::size_t count) -> std::uint32_t {
        std::uint32_t value{};
        for (const auto byte : take(count)) value = value << 8U | std::to_integer<std::uint32_t>(byte);
        return value;
    }
    auto take_byte() -> std::uint8_t { return static_cast<std::uint8_t>(take_number(1)); }
    // Seven bits a byte, at most four of them.
    auto take_variable_length() -> std::uint32_t {
        std::uint32_t value{};
        for (int count = 0; count < 4; ++count) {
            const auto byte = take_byte();
            value = value << 7U | (byte & 0x7FU);
            if (byte < 0x80) return value;
        }
        failed_ = true;
        return value;
    }
    [[nodiscard]] auto peek_byte() const -> std::uint8_t {
        return bytes_.empty() ? std::uint8_t{} : std::to_integer<std::uint8_t>(bytes_.front());
    }

  private:
    std::span<const std::byte> bytes_;
    bool failed_{};
};

// Turns one track's events into notes.
class track_reader_t {
  public:
    track_reader_t(std::span<const std::byte> bytes, midi_phrase_t& phrase) : reader_(bytes), phrase_(phrase) {}

    [[nodiscard]] auto read() -> bool {
        while (!reader_.is_done() && !is_ended_) {
            tick_ += reader_.take_variable_length();
            if (reader_.peek_byte() >= 0x80) status_ = reader_.take_byte();
            if (status_ < 0x80) return false;
            read_event();
        }
        // A note without an end lasts as long as the track.
        for (std::size_t key = 0; key < sounding_.size(); ++key) end_note(key);
        return !reader_.has_failed();
    }

  private:
    void read_event() {
        const auto kind = static_cast<std::uint8_t>(status_ & 0xF0U);
        if (kind == 0xF0) return read_system_event();
        const auto first = reader_.take_byte();
        const bool has_second = kind != 0xC0 && kind != 0xD0; // all but program change and channel pressure
        const auto velocity = static_cast<std::uint8_t>(has_second ? reader_.take_byte() & 0x7FU : 0U);
        if (reader_.has_failed() || (kind != note_on && kind != note_off)) return;
        const auto pitch = static_cast<std::uint8_t>(first & 0x7FU);
        const auto key = (status_ & 0x0FU) * std::size_t{128} + pitch;
        end_note(key); // also when the same key starts again
        if (kind == note_on && velocity != 0)
            sounding_[key] = midi_note_t{.tick = tick_, .pitch = pitch, .velocity = velocity};
    }

    void read_system_event() {
        const bool is_meta = status_ == 0xFF;
        const auto type = is_meta ? reader_.take_byte() : std::uint8_t{};
        midi_reader_t data{reader_.take(reader_.take_variable_length())};
        status_ = 0; // running status ends here
        is_ended_ = is_meta && type == end_of_track_meta;
        if (!is_meta || type != tempo_meta || phrase_.beats_per_minute) return;
        if (const auto microseconds_per_beat = data.take_number(3))
            phrase_.beats_per_minute = microseconds_per_minute / microseconds_per_beat;
    }

    void end_note(std::size_t key) {
        auto& note = sounding_[key];
        if (!note) return;
        note->length = std::max<std::uint64_t>(1, tick_ - note->tick);
        phrase_.notes.push_back(*note);
        note.reset();
    }

    midi_reader_t reader_;
    midi_phrase_t& phrase_;
    std::array<std::optional<midi_note_t>, std::size_t{16} * 128> sounding_{}; // by channel and pitch
    std::uint64_t tick_{};
    std::uint8_t status_{};
    bool is_ended_{};
};

// Sorts the notes and keeps the longest of those that start together at one pitch.
void merge_doubled_notes(std::vector<midi_note_t>& notes) {
    std::ranges::sort(notes, {}, [](const auto& note) {
        return std::tuple{note.tick, note.pitch, -static_cast<std::int64_t>(note.length), -note.velocity};
    });
    const auto doubled = std::ranges::unique(notes, {}, [](const auto& note) { return std::pair{note.tick, note.pitch}; });
    notes.erase(doubled.begin(), doubled.end());
}

void append_number(std::string& bytes, std::uint32_t value, int count) {
    while (count-- > 0) bytes.push_back(static_cast<char>(value >> (8U * static_cast<unsigned>(count)) & 0xFFU));
}

void append_variable_length(std::string& bytes, std::uint32_t value) {
    for (auto shift = 21U; shift > 0; shift -= 7)
        if (value >> shift) bytes.push_back(static_cast<char>((value >> shift & 0x7FU) | 0x80U));
    bytes.push_back(static_cast<char>(value & 0x7FU));
}

struct key_event_t {
    std::uint64_t tick{};
    std::uint8_t velocity{}; // 0 ends the note
    std::uint8_t pitch{};
    auto operator<=>(const key_event_t&) const = default; // at one tick, notes end before others start
};

// The index of the first note of each recorded note's group, in `order`: notes of one pitch whose
// lengths, and then velocities, stay within the tolerance of the group's first.
auto group_begins(const midi_phrase_t& phrase, std::vector<std::size_t>& order) -> std::vector<std::size_t> {
    const auto length_tolerance = phrase.ticks_per_beat / 8;
    constexpr int velocity_tolerance = 5;
    const auto note = [&](std::size_t index) -> const midi_note_t& { return phrase.notes[index]; };
    std::ranges::sort(order, {}, [&](auto index) { return std::tuple{note(index).pitch, note(index).length, index}; });
    std::vector<std::size_t> begins;
    for (std::size_t begin = 0; begin < order.size();) {
        const auto& shortest = note(order[begin]);
        auto end = begin;
        while (end < order.size() && note(order[end]).pitch == shortest.pitch &&
               note(order[end]).length - shortest.length <= length_tolerance) ++end;
        const auto group = std::span{order}.subspan(begin, end - begin);
        std::ranges::sort(group, {}, [&](auto index) { return std::pair{note(index).velocity, index}; });
        for (std::size_t index = begin; index < end; ++index)
            if (index == begin || note(order[index]).velocity - note(order[begins.back()]).velocity > velocity_tolerance)
                begins.push_back(index);
        begin = end;
    }
    return begins;
}

// One note that stands for the whole group: as long as the longest, so none is cut short.
auto recorded_note(const midi_phrase_t& phrase, std::span<const std::size_t> group, std::uint64_t tick) -> midi_note_t {
    midi_note_t recorded{.tick = tick, .pitch = phrase.notes[group.front()].pitch};
    std::size_t velocities{};
    for (const auto index : group) {
        recorded.length = std::max(recorded.length, phrase.notes[index].length);
        velocities += phrase.notes[index].velocity;
    }
    recorded.velocity = static_cast<std::uint8_t>(velocities / group.size());
    return recorded;
}

// Hands every note of a group the first copy that has been quiet for half a beat, and returns how
// many copies that takes.
auto assign_voices(const midi_phrase_t& phrase, std::span<std::size_t> group,
                   std::vector<midi_division_t::use_t>& uses) -> std::size_t {
    std::ranges::sort(group); // the order they play in
    std::vector<std::uint64_t> free_at;
    for (const auto index : group) {
        const auto& note = phrase.notes[index];
        auto voice = std::ranges::find_if(free_at, [&](auto tick) { return tick <= note.tick; });
        if (voice == free_at.end()) voice = free_at.insert(voice, 0);
        *voice = note.tick + note.length + phrase.ticks_per_beat / 2;
        uses[index].voice = static_cast<std::size_t>(voice - free_at.begin());
    }
    return free_at.size();
}

} // namespace

auto midi_phrase_t::from(std::span<const std::byte> bytes) -> result_t<midi_phrase_t, std::string> {
    constexpr std::uint32_t header_chunk = 0x4D546864, track_chunk = 0x4D54726B; // MThd, MTrk
    midi_reader_t file{bytes};
    if (bytes.size() > maximum_midi_file_bytes) return std::unexpected("The MIDI file is too large.");
    if (file.take_number(4) != header_chunk) return std::unexpected("This is not a MIDI file.");
    midi_reader_t header{file.take(file.take_number(4))};
    const auto format = header.take_number(2);
    header.take_number(2); // the track count: the file ends when it ends
    const auto division = header.take_number(2);
    if (header.has_failed() || division == 0) return std::unexpected("The MIDI file is damaged.");
    if (format > 1) return std::unexpected("The MIDI file holds separate patterns. Export it as one song.");
    if (division >= 0x8000) return std::unexpected("The MIDI file counts video frames, not beats. Export it with beats.");
    midi_phrase_t phrase{.ticks_per_beat = division};
    while (!file.is_done()) {
        const auto kind = file.take_number(4);
        const auto chunk = file.take(file.take_number(4));
        if (file.has_failed() || (kind == track_chunk && !track_reader_t{chunk, phrase}.read()))
            return std::unexpected("The MIDI file is damaged.");
    }
    if (phrase.notes.empty()) return std::unexpected("The MIDI file has no notes.");
    merge_doubled_notes(phrase.notes);
    return phrase;
}

auto midi_phrase_t::to_bytes() const -> std::string {
    std::string track;
    if (beats_per_minute) {
        track.append({'\0', '\xFF', static_cast<char>(tempo_meta), '\x03'});
        const auto tempo = std::clamp(std::round(microseconds_per_minute / *beats_per_minute), 1.0, 16'777'215.0);
        append_number(track, static_cast<std::uint32_t>(tempo), 3);
    }
    std::vector<key_event_t> events;
    for (const auto& note : notes) {
        events.push_back({note.tick, note.velocity, note.pitch});
        events.push_back({note.tick + note.length, 0, note.pitch});
    }
    std::ranges::sort(events);
    std::uint64_t tick{};
    for (const auto& event : events) {
        append_variable_length(track, static_cast<std::uint32_t>(event.tick - tick));
        for (const auto byte : {note_on, event.pitch, event.velocity}) track.push_back(static_cast<char>(byte));
        tick = event.tick;
    }
    track.append({'\0', '\xFF', static_cast<char>(end_of_track_meta), '\0'});

    std::string bytes = "MThd";
    append_number(bytes, 6, 4);
    append_number(bytes, 0, 2); // format 0
    append_number(bytes, 1, 2); // track
    append_number(bytes, ticks_per_beat, 2);
    bytes += "MTrk";
    append_number(bytes, static_cast<std::uint32_t>(track.size()), 4);
    return bytes + track;
}

auto midi_division_t::from(const midi_phrase_t& phrase, const midi_division_options_t& options) -> midi_division_t {
    midi_division_t division{.recording = {.ticks_per_beat = phrase.ticks_per_beat,
                                           .beats_per_minute = phrase.beats_per_minute},
                             .uses = std::vector<use_t>(phrase.notes.size())};
    std::vector<std::size_t> order(phrase.notes.size());
    for (std::size_t index = 0; index < order.size(); ++index) order[index] = index;
    const auto begins = group_begins(phrase, order);
    const std::uint64_t beat = phrase.ticks_per_beat;
    for (std::size_t number = 0; number < begins.size(); ++number) {
        const auto end = number + 1 < begins.size() ? begins[number + 1] : order.size();
        const auto group = std::span{order}.subspan(begins[number], end - begins[number]);
        const auto note = recorded_note(phrase, group, division.end_tick);
        division.recording.notes.push_back(note);
        division.end_tick = (note.tick + note.length + options.tail_beats * beat + beat - 1) / beat * beat;
        for (const auto index : group) division.uses[index].recorded_note = number;
        division.voices.push_back(options.overlap_repeats ? assign_voices(phrase, group, division.uses) : 1);
    }
    return division;
}

} // namespace wormedit
