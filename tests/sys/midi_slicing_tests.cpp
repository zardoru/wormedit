#include "../support/temporary_directory.h"

#include "sys/audio/audio_slicer_runtime.h"
#include "ui/frontend/audio_slices_view.h"

#include <wormedit/audio/decoder.h>
#include <wormedit/audio/slice_render.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bmson.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>
#include <thread>

using namespace wormedit;

namespace {

constexpr std::uint32_t rate = audio::output_sample_rate;

void write_file(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream{path, std::ios::binary} << bytes;
}

auto read_phrase(const std::filesystem::path& path) -> midi_phrase_t {
    std::ifstream file{path, std::ios::binary};
    const std::string bytes{std::istreambuf_iterator{file}, {}};
    auto phrase = midi_phrase_t::from(std::as_bytes(std::span{bytes}));
    REQUIRE(phrase);
    return std::move(*phrase);
}

// Plays the notes as a DAW would, at 120 BPM: half a second a beat, with a 50 ms release.
auto record(const midi_phrase_t& phrase) -> std::vector<float> {
    std::vector<float> samples;
    for (const auto& note : phrase.notes) {
        const auto begin = note.tick * rate / 2 / phrase.ticks_per_beat;
        const auto length = note.length * rate / 2 / phrase.ticks_per_beat + rate / 20;
        samples.resize(std::max<std::size_t>(samples.size(), (begin + length) * 2));
        const auto frequency = 440.0 * std::exp2((note.pitch - 69) / 12.0);
        for (std::uint64_t frame = 0; frame < length; ++frame)
            samples[(begin + frame) * 2] = samples[(begin + frame) * 2 + 1] = static_cast<float>(
                0.4 * std::sin(2.0 * std::numbers::pi * frequency * static_cast<double>(frame + 1) / rate));
    }
    samples.resize(samples.size() + rate * 2); // a second of silence
    return samples;
}

auto bms_song() -> song_document_t {
    const std::string source = "#PLAYER 1\n#BPM 120\n#WAV01 lead.wav\n#00011:01\n";
    auto parsed = parse_bms_bytes(std::as_bytes(std::span{source}), {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    return std::move(*parsed.value.song);
}

auto bmson_song() -> song_document_t {
    const std::string source = R"({"version":"1.0.0","info":{"title":"t","artist":"a","genre":"g","level":1,
        "init_bpm":120,"resolution":240,"mode_hint":"beat-7k"},"lines":[{"y":960}],
        "sound_channels":[{"name":"lead.wav","notes":[{"x":0,"y":240,"l":0,"c":false}]}]})";
    auto parsed = parse_bmson_bytes(std::as_bytes(std::span{source}));
    REQUIRE(parsed.value);
    return std::move(*parsed.value);
}

auto open_history(song_document_t song) -> document_history_t {
    auto history = document_history_t::from(std::move(song));
    if (history.document.prepared_bms_programs.empty()) return history;
    const auto& owner = *history.document.prepared_bms_programs.front();
    history.bms_edit_target = {.difficulty = owner.difficulty(),
        .chart = *owner.prepared().program.target_chart(owner.prepared().program.root())};
    return history;
}

// A beat of A4 and C5 together, then two quick A4 sixteenths and another beat of A4.
auto lead_phrase() -> midi_phrase_t {
    return {.ticks_per_beat = 96, .beats_per_minute = 120.0,
            .notes = {{0, 96, 69, 100}, {0, 96, 72, 100}, {96, 24, 69, 100}, {120, 24, 69, 100}, {192, 96, 69, 100}}};
}

struct midi_session_t {
    explicit midi_session_t(song_document_t song) : history(open_history(std::move(song))) {
        REQUIRE(directory);
        write_file(base() / "lead.mid", lead_phrase().to_bytes());
        settings.tempo = ui::audio_slicer_tempo_t::midi;
        settings.bpm = "90";
        runtime.revise_draft(settings);
        runtime.open_midi({(base() / "lead.mid").string()});
        settings.bpm = "120"; // from the file
        runtime.use_recording({document().resources.front().id});
    }

    [[nodiscard]] auto base() const -> const std::filesystem::path& { return directory->path(); }
    [[nodiscard]] auto document() const -> const song_document_t& { return history.document; }
    [[nodiscard]] auto chart() const -> const chart_document_t& { return *document().read_charts().front(); }

    // Saves the notes to record and records them.
    void record_notes() {
        runtime.save_midi({(base() / "notes.mid").string()});
        write_file(base() / "lead.wav", audio::encode_wav_pcm16(record(read_phrase(base() / "notes.mid")), rate));
    }
    // Shows the plan until the recording has been read, or for good when there is nothing to read.
    [[nodiscard]] auto review() -> ui::audio_slicer_view_t {
        audio::decoder_t decoder;
        REQUIRE(decoder.open(base() / "lead.wav"));
        const auto& resource = document().resources.front();
        ui::audio_slices_view_t view{.selected_resource_id = resource.id, .usage_song_id = document().id,
            .selected_asset_id = resource.asset, .total_frames = decoder.info()->output_frame_count,
            .sample_rate = rate, .chart_id = chart().id, .document_revision = document().revision};
        view.visible = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        do {
            runtime.populate(view, {.document = document(), .asset_base = base()});
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        } while (view.slicer.message.ends_with("…") && std::chrono::steady_clock::now() < deadline);
        return std::move(view.slicer);
    }

    result_t<test::temporary_directory_t, std::string> directory = test::temporary_directory_t::from();
    document_history_t history;
    workspace_controller_t workspace = std::move(*workspace_controller_t::from(history).value);
    task_scheduler_t scheduler{1, 1};
    sys::runtime::audio_slicer_t runtime{scheduler};
    ui::audio_slicer_settings_t settings;
};

struct played_t {
    std::uint64_t sixteenth{};
    std::string sound;
    auto operator<=>(const played_t&) const = default;
};
// What the BGM area plays, by sixteenth note from the chart's start.
auto played_sounds(const song_document_t& song) -> std::vector<played_t> {
    const auto& chart = *song.read_charts().front();
    const auto measures = measure_index_t::from(chart);
    std::vector<played_t> played;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events) {
            const auto sound = std::ranges::find(song.resources, event.sound, &resource_entry_t::id);
            played.push_back({*measures->row_of(event.position) * 16 / chart.divisions_per_standard_measure, sound->name});
        }
    std::ranges::sort(played);
    return played;
}

} // namespace

TEST_CASE("A MIDI file's notes are recorded once and play where the file has them", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.record_notes();
    // A4 long and short and C5, each on a beat of its own.
    CHECK(read_phrase(session.base() / "notes.mid").notes ==
          std::vector<midi_note_t>{{0, 96, 69, 100}, {192, 24, 69, 100}, {384, 96, 72, 100}});

    auto settings = session.settings;
    settings.start_measure = "1";
    session.runtime.revise_draft(settings);
    const auto plan = session.review();
    CHECK(plan.midi.summary == "lead.mid · 5 notes, 3 to record");
    CHECK(plan.message == "4 sounds · plays 5 notes");
    REQUIRE(plan.can_slice);
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);

    // The second sixteenth starts before the first one's tail is over, so it has a sound of its own.
    CHECK(played_sounds(session.document()) == std::vector<played_t>{
        {16, "lead_001"}, {16, "lead_004"}, {20, "lead_002"}, {21, "lead_003"}, {24, "lead_001"}});
    CHECK(session.history.undo.size() == 1);
}

TEST_CASE("A recorded note ends with its tail and not with the silence after it", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.record_notes();
    const auto plan = session.review();
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    const auto& part = session.document().audio_assets.back().part;
    REQUIRE(part);
    CHECK(part->begin_frame == 2 * rate);
    // A beat and the release. Dither and the last cycle leave a few frames open.
    const auto length = part->end_frame - part->begin_frame;
    CHECK(length <= rate / 2 + rate / 20);
    CHECK(length + 100 > rate / 2 + rate / 20);
}

TEST_CASE("Quick repeats share a sound when they need not overlap", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.record_notes();
    session.settings.midi.repeat_gap.reset();
    session.runtime.revise_draft(session.settings);
    CHECK(session.review().message == "3 sounds · plays 5 notes");
}

TEST_CASE("The slicer says what a MIDI recording lacks", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.record_notes();
    SECTION("the recording is slower than the tempo says") {
        session.settings.bpm = "30";
        session.runtime.revise_draft(session.settings);
        CHECK(session.review().message == "The recording ends before note 2 of 3. Check the BPM, the offset and the sound.");
    }
    SECTION("no such measure") {
        session.settings.start_measure = "x";
        session.runtime.revise_draft(session.settings);
        CHECK(session.review().message == "Enter the number of the measure where the phrase starts.");
    }
    SECTION("the instrument has no sound for a note") {
        auto notes = read_phrase(session.base() / "notes.mid");
        notes.notes.erase(notes.notes.begin() + 1);
        write_file(session.base() / "lead.wav", audio::encode_wav_pcm16(record(notes), rate));
        CHECK(session.review().message == "2 sounds · plays 3 notes · 1 recorded note is silent");
    }
}

TEST_CASE("The notes of a MIDI recording play in a BMSON chart too", "[unit][audio][slicer-midi]") {
    midi_session_t session{bmson_song()};
    session.record_notes();
    const auto before = played_sounds(session.document());
    const auto plan = session.review();
    CHECK_FALSE(plan.placement.offers_stem);
    CHECK(plan.message == "4 sounds · plays 5 notes");
    REQUIRE(plan.can_slice);
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    CHECK(played_sounds(session.document()) == std::vector<played_t>{
        {0, "lead_001"}, {0, "lead_004"}, {4, "lead_002"}, {5, "lead_003"}, {8, "lead_001"}});
    CHECK(undo_document_command(session.history));
    CHECK(played_sounds(session.document()) == before);
}

TEST_CASE("A file that is no MIDI file leaves the open one alone", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.record_notes();
    for (const auto* name : {"lead.wav", "missing.mid"}) session.runtime.open_midi({(session.base() / name).string()});
    CHECK(session.review().midi.summary == "lead.mid · 5 notes, 3 to record");
}

TEST_CASE("The slicer shows the notes of a MIDI file and where each is recorded", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.settings.midi.lead_beats = 2;
    session.settings.midi.order = midi_recording_order_t::as_played;
    session.runtime.revise_draft(session.settings);
    session.record_notes();
    const auto plan = session.review();
    const auto& midi = plan.midi;
    CHECK(midi.frames_per_beat == rate / 2);
    // The first one to record waits two beats, and the first cut with it.
    CHECK(midi.recording.notes.front() == ui::audio_midi_view_t::note_t{rate, rate + rate / 2, 69, 100, 0});
    CHECK(plan.cut_frames.front() == rate);
    using note_t = ui::audio_midi_view_t::note_t;
    CHECK(std::ranges::equal(midi.file.notes, std::vector<std::size_t>{0, 1, 2, 2, 0}, {}, &note_t::group));
    CHECK(midi.uses == std::vector<ui::audio_midi_view_t::use_t>{{2, 1}, {1, 1}, {2, 2}});
    CHECK(plan.message == "4 sounds · plays 5 notes");
}

TEST_CASE("The notes to record show before there is a recording", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    ui::audio_slices_view_t view{.usage_song_id = session.document().id, .chart_id = session.chart().id,
                                 .document_revision = session.document().revision};
    view.visible = true;
    session.runtime.populate(view, {.document = session.document(), .asset_base = session.base()});
    CHECK(view.slicer.midi.recording.notes.size() == 3);
    CHECK_FALSE(view.slicer.can_slice);
    session.settings.bpm = "0";
    session.runtime.revise_draft(session.settings);
    session.runtime.populate(view, {.document = session.document(), .asset_base = session.base()});
    CHECK(view.slicer.midi.recording.notes.empty());
    CHECK(view.slicer.midi.summary == "lead.mid · 5 notes, 3 to record");
}

TEST_CASE("The selected sound is no recording before the user says so", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.record_notes();
    // The recording of one file says nothing about the next.
    session.runtime.open_midi({(session.base() / "lead.mid").string()});
    const auto plan = session.review();
    CHECK((plan.midi.awaits_recording && !plan.can_slice && plan.cut_frames.empty()));
    CHECK(plan.message == "Needs your recording of the notes. The steps are below.");
    CHECK(plan.midi.recording.notes.size() == 3);
    session.runtime.use_recording({session.document().resources.front().id});
    const auto used = session.review();
    CHECK((used.can_slice && !used.midi.awaits_recording));
}

TEST_CASE("The slicer knows when the saved notes are no longer the ones to record", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    session.record_notes();
    const auto saved = session.review().midi;
    CHECK(saved.saved_name == "notes.mid");
    CHECK_FALSE(saved.is_saved_outdated);
    // The offset is about the recording and not about the notes.
    session.settings.offset = "0.01";
    session.runtime.revise_draft(session.settings);
    CHECK_FALSE(session.review().midi.is_saved_outdated);
    session.settings.midi.tail_beats = 2;
    session.runtime.revise_draft(session.settings);
    CHECK(session.review().midi.is_saved_outdated);
}

namespace {
// Records the whole part, `delay` ticks into the sound, and says so to the slicer.
void record_part(midi_session_t& session, std::uint64_t delay = 0) {
    auto part = lead_phrase();
    for (auto& note : part.notes) note.tick += delay;
    write_file(session.base() / "lead.wav", audio::encode_wav_pcm16(record(part), rate));
    session.settings.midi_sound = ui::audio_midi_sound_t::whole_part;
    session.runtime.revise_draft(session.settings);
}
} // namespace

TEST_CASE("A stem of the whole part is cut where the notes of its MIDI file start", "[unit][audio][slicer-midi]") {
    midi_session_t session{bmson_song()};
    record_part(session);
    const auto plan = session.review();
    // The first two notes start together, where the stem does.
    CHECK(plan.cut_frames == std::vector<std::uint64_t>{rate / 2, (rate * 5 + 4) / 8, rate});
    CHECK(plan.midi.uses == std::vector<ui::audio_midi_view_t::use_t>{{2, 1}, {1, 1}, {1, 1}, {1, 1}});
    CHECK(plan.midi.aligned_offset.empty());
}

TEST_CASE("Cutting a stem at its MIDI notes adds events and no sounds", "[unit][audio][slicer-midi]") {
    midi_session_t session{bmson_song()};
    record_part(session);
    const auto plan = session.review();
    REQUIRE(plan.can_slice);
    const auto sounds = session.document().resources.size();
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    CHECK(session.document().resources.size() == sounds);
    const auto playback = sys::whole_playback_t::find(session.chart(), session.document().resources.front().id);
    REQUIRE(playback);
    CHECK(playback->stem_rows == std::vector<std::uint64_t>{240, 480, 540, 720});
}

TEST_CASE("A recording of the whole part becomes sounds in a BMS chart", "[unit][audio][slicer-midi]") {
    midi_session_t session{bms_song()};
    record_part(session);
    const auto plan = session.review();
    REQUIRE(plan.can_slice);
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    const auto played = played_sounds(session.document());
    CHECK(std::ranges::equal(played, std::vector<std::uint64_t>{0, 4, 5, 8}, {}, &played_t::sixteenth));
}

TEST_CASE("A MIDI file is lined up with the first note a stem plays", "[unit][audio][slicer-midi]") {
    midi_session_t session{bmson_song()};
    record_part(session, 96);
    const auto offset = session.review().midi.aligned_offset;
    REQUIRE_FALSE(offset.empty());
    CHECK(std::abs(std::stod(offset) - 0.5) < 0.005);
    session.settings.offset = offset;
    session.runtime.revise_draft(session.settings);
    const auto plan = session.review();
    CHECK(plan.midi.aligned_offset.empty());
    CHECK(plan.midi.file.notes.front().begin_frame == plan.cut_frames.front());
    CHECK(plan.cut_frames.size() == 4);
}

TEST_CASE("A strummed chord is lined up by its first note", "[unit][audio][slicer-midi]") {
    auto strummed = lead_phrase();
    strummed.notes[1].tick = 3; // 16 ms later
    const auto tempo = sys::typed_tempo_t{.beats_per_minute = {120, 1}};
    const auto part = sys::midi_part_t::from(strummed, tempo, 1'000, 0);
    CHECK(part.aligned_offset(200, 216, {1, 16}) == "0.2000");
    CHECK(part.aligned_offset(200, 400, {1, 16}) == "0.4000"); // a swell, and then the chord
    CHECK(part.aligned_offset(200, 216, {0, 1}) == "0.2160");  // two notes, not a chord
}

TEST_CASE("The slicer says why a MIDI file does not cut a stem", "[unit][audio][slicer-midi]") {
    midi_session_t session{bmson_song()};
    record_part(session);
    session.settings.offset = "60";
    session.runtime.revise_draft(session.settings);
    CHECK(session.review().message == "No note of the MIDI file starts inside the sound. Check the BPM and the offset.");
}
