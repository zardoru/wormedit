#include "nuklear_event_harness.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_waveform_axis.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <optional>
#include <source_location>
#include <utility>
#include <vector>

namespace {
using cuts_t = std::vector<std::uint64_t>;

void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}

// Ten seconds of sound with a grid line every second.
struct fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    float below_header{100.0f}; // inside the waveform

    fixture_t() {
        auto& workspace = harness.view();
        workspace.active_tab = wormedit::workspace_tab_t::audio_slices;
        workspace.compose.visible = false;
        auto& view = audio();
        view.visible = true;
        view.usage_song_id = workspace.project_id;
        view.document_revision = workspace.document_revision;
        view.has_chart = true;
        view.chart_id = workspace.selected_chart_id;
        view.offset_denominator = 1;
        view.sound_rows.push_back({.resource_id = wormedit::resource_id_t{101}, .asset_id = wormedit::asset_id_t{11},
                                   .name = "Stem", .kind = wormedit::sound_kind_t::stem});
        view.has_selected_asset = true;
        view.selected_asset_id = wormedit::asset_id_t{11};
        view.selected_resource_id = wormedit::resource_id_t{101};
        view.waveform_available = true;
        view.total_frames = view.waveform_end_frame = 480'000;
        view.sample_rate = 48'000;
        view.waveform_rows.resize(8);
        for (std::uint64_t second = 1; second < 10; ++second) view.slicer.snap_frames.push_back(second * 48'000);
        view.slicer.cut_frames = view.slicer.snap_frames;
        (void)harness.frame();
        (void)harness.frame();
    }
    auto audio() -> wormedit::ui::audio_slices_view_t& { return *harness.view().audio_slices; }

    void place(cuts_t cuts) {
        audio().slicer.cut_frames = std::move(cuts);
        audio().slicer.has_placed_cuts = true;
        (void)harness.frame();
    }
    // Where the waveform starts; its right edge and an arrow's strip end at the Fit button's.
    auto left() -> float {
        const auto fit = harness.drawn_text_center("Fit");
        REQUIRE(fit);
        return fit->first + 22.0f - wormedit::ui::audio_waveform_edge_width -
               static_cast<float>(worm_ui_nuklear_audio_state().waveform_viewport.pixel_width);
    }
    // Screen position of a source frame.
    auto point(double frame) -> std::pair<float, float> {
        const auto fit = harness.drawn_text_center("Fit");
        REQUIRE(fit);
        const auto& viewport = worm_ui_nuklear_audio_state().waveform_viewport;
        return {left() + static_cast<float>((frame - static_cast<double>(viewport.begin_frame)) / viewport.frames_per_pixel), fit->second + below_header};
    }
    static auto edit_of(const workspace_action_snapshot_t& snapshot) -> const wormedit::ui::audio_cuts_edit_t* {
        const auto& action = snapshot.get().audio_slicer;
        return action ? std::get_if<wormedit::ui::audio_cuts_edit_t>(&*action) : nullptr;
    }
    static auto cuts_of(const workspace_action_snapshot_t& snapshot) -> std::optional<cuts_t> {
        const auto& action = snapshot.get().audio_slicer;
        const auto* edit = action ? std::get_if<wormedit::ui::audio_cuts_edit_t>(&*action) : nullptr;
        if (!edit || edit->resource.value != 101) return std::nullopt;
        return edit->cut_frames;
    }
    auto button(bool down, double frame, std::uint8_t clicks, SDL_Keymod modifiers) -> workspace_action_snapshot_t {
        const auto [x, y] = point(frame);
        auto event = wormedit::test::mouse_button(down, x, y);
        event.button.clicks = clicks;
        return harness.frame({&event, 1}, modifiers);
    }
    auto move(double frame, SDL_Keymod modifiers) -> workspace_action_snapshot_t {
        const auto [x, y] = point(frame);
        const auto event = wormedit::test::mouse_motion(x, y);
        return harness.frame({&event, 1}, modifiers);
    }
    auto double_click(double frame, SDL_Keymod modifiers = SDL_KMOD_NONE) -> std::optional<cuts_t> {
        (void)move(frame, modifiers);
        (void)button(true, frame, 1, modifiers);
        (void)button(false, frame, 1, modifiers);
        auto cuts = cuts_of(button(true, frame, 2, modifiers));
        (void)button(false, frame, 2, modifiers);
        return cuts;
    }
    auto drag(double from, double to, SDL_Keymod modifiers = SDL_KMOD_NONE) -> std::optional<cuts_t> {
        (void)move(from, modifiers);
        (void)button(true, from, 1, modifiers);
        (void)move(to, modifiers);
        return cuts_of(button(false, to, 1, modifiers));
    }
    // Drags the start and returns where it was let go, with the cuts it leaves.
    auto drag_start(double from, double to, SDL_Keymod modifiers = SDL_KMOD_NONE)
        -> std::optional<std::pair<std::uint64_t, cuts_t>> {
        (void)move(from, modifiers);
        (void)button(true, from, 1, modifiers);
        (void)move(to, modifiers);
        const auto released = button(false, to, 1, modifiers);
        const auto* edit = edit_of(released);
        if (!edit || !edit->start_frame) return std::nullopt;
        return std::pair{*edit->start_frame, edit->cut_frames};
    }
    auto click_label(const char* label) -> std::optional<cuts_t> {
        const auto at = harness.drawn_text_center(label);
        REQUIRE(at);
        for (const auto& snapshot : wormedit::test::click_at(harness, at->first, at->second))
            if (auto cuts = cuts_of(snapshot)) return cuts;
        return std::nullopt;
    }
};
} // namespace

TEST_CASE("Double-click on the waveform places a cut on the grid, or freely with Alt",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    // The first one starts a list of its own; the proposals are not cuts yet.
    check(fixture.double_click(100'000) == cuts_t{96'000});
    fixture.place({96'000});
    check(fixture.double_click(300'000) == cuts_t{96'000, 288'000});
    const auto free = fixture.double_click(300'000, SDL_KMOD_LALT);
    REQUIRE(free);
    REQUIRE(free->size() == 2);
    check(free->back() > 299'000 && free->back() < 301'000);
    check(fixture.double_click(96'000) == cuts_t{});
}

TEST_CASE("Dragging a placed cut moves it and leaves the view alone",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    fixture.place({96'000, 288'000});
    check(fixture.drag(96'000, 200'000) == cuts_t{288'000, 192'000});
    check(!worm_ui_nuklear_audio_state().waveform_pan_active);
    check(!fixture.drag(96'000, 96'000));

    (void)fixture.button(true, 288'000, 1, SDL_KMOD_NONE);
    (void)fixture.move(400'000, SDL_KMOD_NONE);
    SDL_Event escape{};
    escape.type = escape.key.type = SDL_EVENT_KEY_DOWN;
    escape.key.down = true;
    escape.key.key = SDLK_ESCAPE;
    escape.key.scancode = SDL_SCANCODE_ESCAPE;
    (void)fixture.harness.frame({&escape, 1});
    check(!worm_ui_nuklear_audio_state().cut_drag.has_value());
    check(!fixture.cuts_of(fixture.button(false, 400'000, 1, SDL_KMOD_NONE)));
}

TEST_CASE("Edit cuts by hand stores the grid's proposals and Clear cuts drops them",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    using enum wormedit::ui::audio_slicer_piece_kind_t;
    check(!fixture.harness.drawn_text_center("Clear cuts"));
    fixture.audio().slicer.pieces = {{0, 144'000, sound}, {144'000, 288'000, silence}, {288'000, 480'000, sound}};
    (void)fixture.harness.frame();
    check(fixture.click_label("Edit cuts by hand") == cuts_t{144'000, 288'000});
    fixture.place({144'000, 288'000});
    check(!fixture.harness.drawn_text_center("Edit cuts by hand"));
    check(fixture.click_label("Clear cuts") == cuts_t{});
}

TEST_CASE("The notes of a MIDI file leave no cuts to place by hand",
          "[event-harness][sounds-workflow][slicer-ui][slicer-midi]") {
    using namespace wormedit::ui;
    fixture_t fixture;
    const auto at = fixture.harness.drawn_text_center("MIDI notes");
    REQUIRE(at);
    std::optional<audio_slicer_settings_t> chosen;
    for (const auto& snapshot : wormedit::test::click_at(fixture.harness, at->first, at->second))
        if (const auto& action = snapshot.get().audio_slicer) chosen = std::get<audio_slicer_settings_t>(*action);
    REQUIRE(chosen);
    check(chosen->tempo == audio_slicer_tempo_t::midi);

    auto& slicer = fixture.audio().slicer;
    slicer.draft = *chosen;
    slicer.midi.summary = "lead.mid · 5 notes, 3 to record";
    (void)fixture.harness.frame();
    check(fixture.harness.drawn_text_center("lead.mid · 5 notes, 3 to record").has_value());
    check(fixture.harness.drawn_text_center("Save notes…").has_value());
    check(!fixture.harness.drawn_text_center("Edit cuts by hand"));
    check(!fixture.double_click(100'000));
}

TEST_CASE("Without a recording the notes of a MIDI file and those to record are shown",
          "[event-harness][sounds-workflow][slicer-ui][slicer-midi]") {
    using namespace wormedit::ui;
    fixture_t fixture;
    auto& audio = fixture.audio();
    audio.has_selected_asset = audio.waveform_available = false;
    audio.waveform_rows.clear();
    audio.slicer.draft.tempo = audio_slicer_tempo_t::midi;
    audio.slicer.midi = {.summary = "lead.mid · 3 notes, 2 to record",
        .file = {.notes = {{0, 24'000, 60, 100, 0}, {24'000, 48'000, 64, 100, 1}, {48'000, 72'000, 60, 100, 0}}, .end_frame = 72'000},
        .recording = {.notes = {{0, 24'000, 60, 100, 0}, {48'000, 72'000, 64, 100, 1}}, .end_frame = 96'000},
        .uses = {{2, 2}, {1, 1}}, .frames_per_beat = 24'000, .sample_rate = 48'000};
    (void)fixture.harness.frame();
    const auto header = fixture.harness.drawn_text_center("Above: the file. Below, to record: 2 notes · 4 beats · 2.0 s");
    REQUIRE(header);
    // The start of the first note of the file, and of the roll under it.
    const auto left = header->first - 225.0f;
    const auto motion = wormedit::test::mouse_motion(left + 8.0f, header->second + 40.0f);
    (void)fixture.harness.frame({&motion, 1});
    (void)fixture.harness.frame();
    check(fixture.harness.drawn_text().contains("C4 · 1 beat · velocity 100"));
    check(fixture.harness.drawn_text().contains("Recorded once for 2 notes of the file, with 2 sounds"));

    const auto tail = fixture.harness.drawn_text_center("1 beat of silence");
    REQUIRE(tail);
    (void)wormedit::test::click_at(fixture.harness, tail->first, tail->second);
    (void)fixture.harness.frame();
    const auto longer = fixture.harness.drawn_text_center("8 beats of silence");
    REQUIRE(longer);
    std::optional<audio_slicer_settings_t> chosen;
    for (const auto& snapshot : wormedit::test::click_at(fixture.harness, longer->first, longer->second))
        if (const auto& action = snapshot.get().audio_slicer) chosen = std::get<audio_slicer_settings_t>(*action);
    REQUIRE(chosen);
    check(chosen->midi == wormedit::midi_division_options_t{.tail_beats = 8});
}

TEST_CASE("The first slice shows its start, and dragging it takes the cuts along",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    check(fixture.harness.drawn_text_center("Start").has_value());
    // The first slice needs no cut in front, so none lands there.
    check(!fixture.double_click(500));
    check(!worm_ui_nuklear_audio_state().waveform_pan_active);

    fixture.place({96'000, 288'000});
    const auto near = [](std::uint64_t frame, std::uint64_t expected) { return frame + 1'500 > expected && frame < expected + 1'500; };
    const auto moved = fixture.drag_start(0, 20'000);
    REQUIRE(moved);
    check(near(moved->first, 20'000));
    check(moved->second == cuts_t{96'000 + moved->first, 288'000 + moved->first});
    const auto alone = fixture.drag_start(0, 20'000, SDL_KMOD_LALT);
    REQUIRE(alone);
    check(near(alone->first, 20'000) && alone->second == cuts_t{96'000, 288'000});

    auto& slicer = fixture.audio().slicer;
    slicer.placement.offers_stem = slicer.draft.place_in_chart = true;
    (void)fixture.harness.frame();
    check(fixture.drag_start(0, 20'000).has_value());
    slicer.placement.is_cut_stem = true;
    (void)fixture.harness.frame();
    check(!fixture.drag_start(0, 20'000));
    slicer.placement.is_cut_stem = false;
    slicer.first_note_frame = 20'400;
    (void)fixture.harness.frame();
    const auto caught = fixture.drag_start(0, 20'000);
    REQUIRE(caught);
    check(caught->first == 20'400);
}

TEST_CASE("Skip gap in front moves the start to the first note's grid line",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    check(!fixture.click_label("Skip gap in front"));
    fixture.audio().slicer.aligned_start_frame = 1'200;
    fixture.place({96'000});
    check(fixture.click_label("Skip gap in front") == cuts_t{97'200});
}

TEST_CASE("The overview under the waveform moves the view",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    fixture.audio().overview_peaks = {0.2f, 0.8f, 0.4f};
    (void)fixture.harness.frame();
    check(fixture.harness.drawn_text_center("Whole sound").has_value());
    check(fixture.harness.drawn_text_center("End").has_value());
    auto& viewport = worm_ui_nuklear_audio_state().waveform_viewport;
    viewport.frames_per_pixel /= 8.0;
    viewport.begin_frame = 0;
    (void)fixture.harness.frame();
    const auto status = fixture.harness.drawn_text_center("Dotted lines: proposed cuts");
    REQUIRE(status);
    check(!fixture.harness.drawn_text_center("Whole sound"));
    check(!fixture.harness.drawn_text_center("End"));
    const auto left = fixture.left();
    const auto y = status->second - 22.0f;
    const auto send = [&](SDL_Event event) { (void)fixture.harness.frame({&event, 1}); };
    send(wormedit::test::mouse_motion(left + 20.0f, y));
    send(wormedit::test::mouse_button(true, left + 20.0f, y));
    check(viewport.begin_frame == 0);
    send(wormedit::test::mouse_motion(left + 20.0f + static_cast<float>(viewport.pixel_width) * 0.5f, y));
    check(viewport.begin_frame > 200'000 && viewport.begin_frame < 280'000);
    send(wormedit::test::mouse_button(false, left + 20.0f, y));
    const auto scrolled = viewport.begin_frame;
    send(wormedit::test::mouse_motion(left + 20.0f, y));
    check(viewport.begin_frame == scrolled);
}

TEST_CASE("The arrows beside the waveform show where the sound goes on",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    auto& viewport = worm_ui_nuklear_audio_state().waveform_viewport;
    const auto click_beside = [&](bool is_left) {
        const auto y = fixture.point(0).second;
        const auto edge = is_left ? fixture.left() - 7.0f : fixture.left() + static_cast<float>(viewport.pixel_width) + 7.0f;
        (void)wormedit::test::click_at(fixture.harness, edge, y);
    };
    click_beside(false);
    check(viewport.begin_frame == 0);
    viewport.frames_per_pixel /= 8.0;
    (void)fixture.harness.frame();
    click_beside(false);
    check(viewport.begin_frame > 47'000 && viewport.begin_frame < 49'000);
    click_beside(true);
    check(viewport.begin_frame < 100);
}

TEST_CASE("The notes of a whole part show over its waveform, and line up with it",
          "[event-harness][sounds-workflow][slicer-ui][slicer-midi]") {
    using namespace wormedit::ui;
    fixture_t fixture;
    auto& slicer = fixture.audio().slicer;
    slicer.draft.tempo = audio_slicer_tempo_t::midi;
    slicer.draft.midi_sound = audio_midi_sound_t::whole_part;
    slicer.midi = {.summary = "lead.mid · 3 notes",
        .file = {.notes = {{48'000, 96'000, 60, 100, 0}, {48'000, 96'000, 64, 90, 0}, {96'000, 144'000, 62, 100, 1}}, .end_frame = 144'000},
        .uses = {{2, 1}, {1, 1}}, .frames_per_beat = 24'000, .sample_rate = 48'000, .aligned_offset = "0.2500"};
    (void)fixture.harness.frame();
    check(!fixture.harness.drawn_text_center("Save notes…"));
    // Right above the waveform, in step with it.
    fixture.below_header = 45.0f;
    const auto [x, y] = fixture.point(50'000);
    const auto motion = wormedit::test::mouse_motion(x, y);
    (void)fixture.harness.frame({&motion, 1});
    (void)fixture.harness.frame();
    check(fixture.harness.drawn_text().contains("Cut 1 of 2, for 2 notes"));
    fixture.below_header = 190.0f;
    fixture.place({96'000});
    check(fixture.double_click(300'000) == cuts_t{96'000, 288'000});

    const auto button = fixture.harness.drawn_text_center("Line up first note");
    REQUIRE(button);
    std::optional<audio_slicer_settings_t> chosen;
    for (const auto& snapshot : wormedit::test::click_at(fixture.harness, button->first, button->second))
        if (const auto& action = snapshot.get().audio_slicer) chosen = std::get<audio_slicer_settings_t>(*action);
    REQUIRE(chosen);
    check(chosen->offset == "0.2500");
}

TEST_CASE("The notes to record follow the zoom and pan of their recording",
          "[event-harness][sounds-workflow][slicer-ui][slicer-midi]") {
    using namespace wormedit::ui;
    fixture_t fixture;
    auto& slicer = fixture.audio().slicer;
    slicer.draft.tempo = audio_slicer_tempo_t::midi;
    slicer.midi = {.summary = "lead.mid · 3 notes, 2 to record",
        .recording = {.notes = {{0, 24'000, 60, 100, 0}, {240'000, 264'000, 64, 100, 1}}, .end_frame = 288'000},
        .uses = {{2, 1}, {1, 1}}, .frames_per_beat = 24'000, .sample_rate = 48'000};
    auto& viewport = worm_ui_nuklear_audio_state().waveform_viewport;
    viewport.frames_per_pixel /= 8.0;
    viewport.begin_frame = 230'000;
    (void)fixture.harness.frame();
    // On the notes, which are right above the waveform.
    fixture.below_header = 45.0f;
    (void)fixture.move(245'000, SDL_KMOD_NONE);
    (void)fixture.harness.frame();
    check(fixture.harness.drawn_text().contains("E4 · 1 beat · velocity 100"));
    // A drag there takes the waveform along.
    const auto [x, y] = fixture.point(245'000);
    const auto begin = viewport.begin_frame;
    for (const auto& event : {wormedit::test::mouse_button(true, x, y), wormedit::test::mouse_motion(x + 100.0f, y),
                              wormedit::test::mouse_button(false, x + 100.0f, y)})
        (void)fixture.harness.frame({&event, 1});
    check(viewport.begin_frame < begin);
}

namespace {
auto recording_action(const std::vector<workspace_action_snapshot_t>& snapshots)
    -> std::optional<wormedit::resource_id_t> {
    for (const auto& snapshot : snapshots)
        if (const auto& action = snapshot.get().audio_slicer)
            if (const auto* recording = std::get_if<wormedit::ui::audio_midi_recording_t>(&*action)) return recording->resource;
    return std::nullopt;
}
} // namespace

TEST_CASE("The steps to a recording stay until the user names one",
          "[event-harness][sounds-workflow][slicer-ui][slicer-midi]") {
    using namespace wormedit::ui;
    fixture_t fixture;
    auto& slicer = fixture.audio().slicer;
    const auto shows = [&](const char* text) { return fixture.harness.drawn_text().contains(text); };
    slicer.draft.tempo = audio_slicer_tempo_t::midi;
    (void)fixture.harness.frame();
    check(shows("You need: a MIDI file of the part"));
    check(shows("Import recording…") && !shows("Double-click: cut"));
    slicer.midi = {.summary = "lead.mid · 3 notes, 2 to record", .awaits_recording = true};
    (void)fixture.harness.frame();
    check(shows("Writes a new MIDI file") && shows("Selected now: Stem"));
    slicer.midi.saved_name = "lead-notes.mid";
    (void)fixture.harness.frame();
    check(shows("Saved as lead-notes.mid."));
    slicer.midi.is_saved_outdated = true;
    (void)fixture.harness.frame();
    check(shows("Save the notes again."));
    const auto button = fixture.harness.drawn_text_center("Use selected sound");
    REQUIRE(button);
    check(recording_action(wormedit::test::click_at(fixture.harness, button->first, button->second)) == wormedit::resource_id_t{101});
    slicer.midi.awaits_recording = false;
    (void)fixture.harness.frame();
    check(!shows("You need:"));
}

TEST_CASE("A recording imported from the steps is selected and used",
          "[event-harness][sounds-workflow][slicer-ui][slicer-midi]") {
    using namespace wormedit::ui;
    fixture_t fixture;
    auto& slicer = fixture.audio().slicer;
    slicer.draft.tempo = audio_slicer_tempo_t::midi;
    slicer.midi = {.summary = "lead.mid · 3 notes, 2 to record", .awaits_recording = true};
    (void)fixture.harness.frame();
    const auto button = fixture.harness.drawn_text_center("Import recording…");
    REQUIRE(button);
    const auto clicked = wormedit::test::click_at(fixture.harness, button->first, button->second);
    check(std::ranges::any_of(clicked, [](const auto& snapshot) { return snapshot.get().sound_import.pick_requested; }));
    fixture.audio().sound_rows.push_back({.resource_id = wormedit::resource_id_t{102}, .asset_id = wormedit::asset_id_t{12}, .name = "rec"});
    const auto imported = fixture.harness.frame();
    check(imported.get().asset_selection.audio_asset_id == wormedit::asset_id_t{12});
    check(recording_action({imported}) == wormedit::resource_id_t{102});
    // Later imports are the user's own business.
    fixture.audio().sound_rows.push_back({.resource_id = wormedit::resource_id_t{103}, .asset_id = wormedit::asset_id_t{13}, .name = "kick"});
    check(!recording_action({fixture.harness.frame()}));
}

TEST_CASE("The steps to cut a whole part ask for the part and its notes",
          "[event-harness][sounds-workflow][slicer-ui][slicer-midi]") {
    using namespace wormedit::ui;
    fixture_t fixture;
    auto& slicer = fixture.audio().slicer;
    const auto shows = [&](const char* text) { return fixture.harness.drawn_text().contains(text); };
    slicer.draft.tempo = audio_slicer_tempo_t::midi;
    slicer.draft.midi_sound = audio_midi_sound_t::whole_part;
    (void)fixture.harness.frame();
    check(shows("You need: the finished part as a sound"));
    check(shows("Stem. If this is not the part, select another sound."));
    check(!shows("Import the part…"));
    fixture.audio().has_selected_asset = fixture.audio().waveform_available = false;
    fixture.audio().waveform_rows.clear();
    (void)fixture.harness.frame();
    check(shows("Import the part…"));
    fixture.audio().has_selected_asset = true;
    slicer.midi.summary = "lead.mid · 3 notes";
    (void)fixture.harness.frame();
    check(!shows("You need:"));
}

TEST_CASE("A keysound has the stem's result settings, less the cut",
          "[event-harness][sounds-workflow][slicer-ui]") {
    fixture_t fixture;
    auto& slicer = fixture.audio().slicer;
    const auto shows = [&](const char* text) {
        (void)fixture.harness.frame();
        return fixture.harness.drawn_text_center(text).has_value();
    };
    const auto click = [&](const char* label) {
        const auto at = fixture.harness.drawn_text_center(label);
        REQUIRE(at);
        return std::ranges::any_of(wormedit::test::click_at(fixture.harness, at->first, at->second),
                                   [](const auto& snapshot) { return snapshot.get().audio_slicer.has_value(); });
    };
    check(shows("Place in BGM from the first measure") && shows("Result"));
    slicer.placement.difficulty = "ANOTHER";
    check(shows("Result in ANOTHER"));
    slicer.placement.copies = 3;
    check(shows("Also replace the copies in the chart"));
    check(!click("Cut the stem") && !click("Make sounds"));
    check(click("Also replace the copies in the chart"));
    slicer.placement.offers_stem = true;
    (void)fixture.harness.frame();
    check(click("Make sounds"));
}

TEST_CASE("The waveform says when a stem's cuts are not in the chart yet",
          "[event-harness][sounds-workflow][slicer-ui][sound-cuts]") {
    fixture_t fixture;
    auto& slicer = fixture.audio().slicer;
    slicer.placement.missing_cuts = 9;
    const auto shows = [&](const char* text) {
        (void)fixture.harness.frame();
        return fixture.harness.drawn_text_center(text).has_value();
    };
    check(shows("Dotted lines: proposed cuts, not in the chart yet"));
    fixture.place({96'000});
    check(shows("Your cuts, not in the chart yet"));
    slicer.placement.missing_cuts = 0;
    check(!shows("Your cuts, not in the chart yet"));
}

namespace {
// The overview's sound, above the strip that scrolls, at a frame of the fixture's ten seconds.
auto overview_point(fixture_t& fixture, double frame) -> std::pair<float, float> {
    const auto status = fixture.harness.drawn_text_center("Dotted lines: proposed cuts");
    REQUIRE(status);
    const auto width = static_cast<float>(worm_ui_nuklear_audio_state().waveform_viewport.pixel_width);
    return {fixture.left() + static_cast<float>(frame / 480'000.0) * width, status->second - 45.0f};
}
auto press_overview(fixture_t& fixture, bool down, double frame) -> workspace_action_snapshot_t {
    const auto [x, y] = overview_point(fixture, frame);
    const auto motion = wormedit::test::mouse_motion(x, y);
    (void)fixture.harness.frame({&motion, 1});
    const auto event = wormedit::test::mouse_button(down, x, y);
    return fixture.harness.frame({&event, 1});
}
auto press_space(fixture_t& fixture) -> workspace_action_snapshot_t {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = SDLK_SPACE;
    event.key.scancode = SDL_SCANCODE_SPACE;
    event.key.down = true;
    auto pressed = fixture.harness.frame({&event, 1});
    event.type = SDL_EVENT_KEY_UP;
    event.key.down = false;
    (void)fixture.harness.frame({&event, 1});
    return pressed;
}
auto auditioned(const workspace_action_snapshot_t& snapshot) -> std::optional<wormedit::ui::audio_slicer_audition_t> {
    const auto& action = snapshot.get().audio_slicer;
    const auto* heard = action ? std::get_if<wormedit::ui::audio_slicer_audition_t>(&*action) : nullptr;
    return heard ? std::optional{*heard} : std::nullopt;
}
auto stops_sound(const workspace_action_snapshot_t& snapshot) -> bool {
    const auto& action = snapshot.get().audio_slicer;
    return action && std::holds_alternative<wormedit::ui::audio_slicer_stop_t>(*action);
}
auto is_near(std::uint64_t frame, std::uint64_t expected) -> bool { return frame + 2'000 > expected && frame < expected + 2'000; }
} // namespace

TEST_CASE("A playhead goes back where it began, unless it was paused or put elsewhere", "[sounds-workflow][sound-playhead]") {
    using wormedit::ui::audio_playhead_view_t;
    constexpr wormedit::asset_id_t sound{1};
    wormedit::ui::audio_playhead_t playhead;
    const auto play = [&](std::uint64_t begin, std::uint64_t frame) {
        const audio_playhead_view_t playing{.begin_frame = begin, .end_frame = 1'000, .frame = frame};
        playhead.follow(sound, &playing);
    };
    play(100, 300);
    check(playhead.frame() == 300 && playhead.is_playing());
    playhead.follow(sound, nullptr);
    check(playhead.frame() == 100 && !playhead.is_playing());
    // Paused, it stays, and playing on from there keeps where playing began.
    play(100, 400);
    playhead.pause();
    playhead.follow(sound, nullptr);
    check(playhead.resume() == 400);
    play(400, 900);
    playhead.follow(sound, nullptr);
    check(playhead.frame() == 100);
    // What still plays does not move a playhead that was put elsewhere.
    play(100, 200);
    playhead.place(700);
    play(100, 250);
    playhead.follow(sound, nullptr);
    check(playhead.frame() == 700);
    playhead.follow(wormedit::asset_id_t{2}, nullptr);
    check(playhead.frame() == 0);
}

TEST_CASE("Space plays the shown sound from the playhead in the overview, and pauses it",
          "[event-harness][sounds-workflow][sound-playhead]") {
    fixture_t fixture;
    auto& playhead = worm_ui_nuklear_audio_state().playhead;
    (void)press_overview(fixture, true, 240'000);
    check(!fixture.harness.drawn_text_center("Stem · 0.00 / 10.00 s · 48000 Hz"));
    const auto released = press_overview(fixture, false, 240'000);
    check(!released.get().audio_slicer);
    check(is_near(playhead.frame(), 240'000));
    const auto heard = auditioned(press_space(fixture));
    REQUIRE(heard);
    check(heard->resource.value == 101 && heard->begin_frame == playhead.frame() && heard->end_frame == 480'000);
    fixture.audio().playhead = {.begin_frame = heard->begin_frame, .end_frame = 480'000, .frame = 300'000};
    (void)fixture.harness.frame();
    check(stops_sound(press_space(fixture)));
    fixture.audio().playhead.reset();
    (void)fixture.harness.frame();
    check(playhead.frame() == 300'000);
    // Space belongs to the chart while that plays.
    fixture.harness.view().transport_playing = true;
    (void)fixture.harness.frame();
    check(!press_space(fixture).get().audio_slicer);
}

TEST_CASE("Moving the playhead of a playing sound goes on from there", "[event-harness][sounds-workflow][sound-playhead]") {
    fixture_t fixture;
    auto& viewport = worm_ui_nuklear_audio_state().waveform_viewport;
    viewport.frames_per_pixel /= 8.0;
    fixture.audio().playhead = {.begin_frame = 0, .end_frame = 480'000, .frame = 10'000};
    (void)fixture.harness.frame();
    check(stops_sound(press_overview(fixture, true, 240'000)));
    fixture.audio().playhead.reset();
    check(viewport.begin_frame > 200'000 && viewport.begin_frame < 240'000);
    const auto heard = auditioned(press_overview(fixture, false, 360'000));
    REQUIRE(heard);
    check(is_near(heard->begin_frame, 360'000));
    check(wormedit::audio::waveform_viewport_end_frame(viewport) >= heard->begin_frame);
}

TEST_CASE("The chart's seek bar is not on Audio Slices", "[event-harness][sounds-workflow][sound-playhead]") {
    fixture_t fixture;
    auto& workspace = fixture.harness.view();
    workspace.transport_available = workspace.sound_playing = true;
    workspace.transport_end_frame = 480'000;
    workspace.compose.scene_available = true;
    // Its row, right under the tabs.
    const auto seeks = [&] {
        bool found = false;
        for (float y = 60.0f; y < 130.0f; y += 6.0f)
            for (const auto& snapshot : wormedit::test::click_at(fixture.harness, 1'100.0f, y))
                found |= snapshot.get().kind == WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK;
        return found;
    };
    check(!seeks());
    workspace.active_tab = wormedit::workspace_tab_t::metadata;
    fixture.audio().visible = false;
    check(seeks());
}
