#include "sys/audio/audio_slicer_runtime.h"
#include "sys/audio/sound_cut_actions.h"
#include "ui/frontend/audio_slices_view.h"
#include <wormedit/audio/decoder.h>
#include <wormedit/core/bms_slot.h>
#include <wormedit/core/chart_editor.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/osu_mania.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <source_location>
#include <thread>
using namespace wormedit;
namespace {
auto slicer_document() -> song_document_t {
    const std::string source = "osu file format v14\n[General]\nMode:3\nAudioFilename:keysound-c4.ogg\n"
        "[Difficulty]\nCircleSize:4\n[TimingPoints]\n0,500,4,1,0,100,1,0\n"
        "[HitObjects]\n64,192,100,1,0,0:0:0:0:\n";
    auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span{source.data(), source.size()}));
    REQUIRE(parsed.value);
    return std::move(*parsed.value);
}
auto slicer_source() -> std::filesystem::path {
    return std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio/keysound-c4.ogg";
}
constexpr auto typed = ui::audio_slicer_tempo_t::typed;
void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}
void check_plan_ranges(const ui::audio_slicer_settings_t& settings) {
    auto plan = sys::build_audio_slicer_plan(settings, nullptr, 48'000, 48'000);
    REQUIRE(plan);
    REQUIRE(plan->ranges.size() == 9);
    CHECK(plan->ranges.front().end_frame == 3'000);
}
void check_preview(const ui::audio_slicer_settings_t& settings) {
    task_scheduler_t scheduler{1, 1};
    sys::runtime::audio_slicer_t runtime{scheduler};
    runtime.revise_draft(settings);
    ui::audio_slices_view_t view{.selected_resource_id = {1}, .selected_asset_id = {1},
                                  .total_frames = 48'000, .sample_rate = 48'000};
    const song_document_t document;
    runtime.populate(view, {.document = document, .asset_base = {}});
    CHECK(view.slicer.draft == settings);
    REQUIRE(view.slicer.cut_frames.size() == 8);
    CHECK(view.slicer.cut_frames.front() == 3'000);
}
auto bgm_event_count(const song_document_t& document) -> std::size_t {
    std::size_t count{};
    for (const auto& measure : document.read_charts().front()->measures) count += measure.bgm_events.size();
    return count;
}
struct imported_state_t {
    std::size_t resources{}, events{};
    static auto from(const song_document_t& document) -> imported_state_t {
        return {.resources = document.resources.size(), .events = bgm_event_count(document)};
    }
    auto operator==(const imported_state_t&) const -> bool = default;
};
auto shown_sounds(const ui::audio_slicer_view_t& view) -> std::size_t {
    return static_cast<std::size_t>(std::ranges::count(view.pieces, ui::audio_slicer_piece_kind_t::sound,
                                                       &ui::audio_slicer_piece_t::kind));
}
auto has_length_of_part(const audio_asset_t& asset) -> bool {
    return asset.part && asset.stream.frame_count == asset.part->end_frame - asset.part->begin_frame;
}
// Each slice is a stretch of the recording under a name of its own.
void check_slices(const song_document_t& document, std::size_t count) {
    const auto slices = std::span{document.audio_assets}.last(count);
    const auto& recording = document.audio_assets.front().source_path;
    REQUIRE(std::ranges::all_of(slices, has_length_of_part));
    CHECK(std::ranges::all_of(slices, [&](const auto& asset) { return asset.part->file == recording; }));
    CHECK(std::ranges::is_sorted(slices, {}, [](const auto& asset) { return asset.part->begin_frame; }));
    CHECK(slices.back().source_path.parent_path() == "assets/keysound-c4-slices");
}
}
TEST_CASE("Slicer controls validate exact parameters and preview the native-rate cut grid", "[unit][audio][slicer-ui]") {
    ui::audio_slicer_settings_t settings{.tempo = typed, .division = 16, .bpm = "120", .offset = "-0.0625"};
    check_plan_ranges(settings);
    check_preview(settings);
    SECTION("zero tempo") { settings.bpm = "0"; }
    SECTION("nonfinite tempo") { settings.bpm = "nan"; }
    SECTION("no chart to follow") { settings.tempo = ui::audio_slicer_tempo_t::chart; }
    SECTION("invalid offset") { settings.offset = "--1"; }
    SECTION("capacity bound") { settings.bpm = "60000000"; settings.division = 64; }
    CHECK_FALSE(sys::build_audio_slicer_plan(settings, nullptr, 48'000, 48'000));
}
TEST_CASE("Slicer follows the chart's own tempo by default", "[unit][audio][slicer-ui]") {
    const auto document = slicer_document();
    // The chart runs at 120 BPM, so sixteenths are 0.125 s apart.
    const auto plan = sys::build_audio_slicer_plan({}, &document.charts.front(), 48'000, 48'000);
    REQUIRE(plan);
    REQUIRE(plan->ranges.size() == 8);
    CHECK(plan->ranges[1] == audio_slice_range_t{6'000, 12'000});
}
namespace {
auto slicer_source_view(const song_document_t& document) -> ui::audio_slices_view_t {
    const auto& resource = document.resources.front();
    audio::decoder_t decoder;
    REQUIRE(decoder.open(slicer_source()));
    return {.selected_resource_id = resource.id, .usage_song_id = document.id,
        .selected_asset_id = resource.asset, .total_frames = decoder.info()->output_frame_count,
        .sample_rate = audio::output_sample_rate, .chart_id = document.read_charts().front()->id,
        .document_revision = document.revision};
}
// Shows the plan until the sound has been read, as the open tab does each frame.
void populate_until_read(sys::runtime::audio_slicer_t& runtime, ui::audio_slices_view_t& view,
                         const song_document_t& document, const std::filesystem::path& base) {
    view.visible = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    do {
        runtime.populate(view, {.document = document, .asset_base = base});
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    } while (view.slicer.pieces.empty() && std::chrono::steady_clock::now() < deadline);
    REQUIRE_FALSE(view.slicer.pieces.empty());
}
auto audible_pieces(const ui::audio_slicer_view_t& view) -> std::size_t {
    return view.pieces.size() - static_cast<std::size_t>(std::ranges::count(
        view.pieces, ui::audio_slicer_piece_kind_t::silence, &ui::audio_slicer_piece_t::kind));
}
struct slicer_session_t {
    document_history_t history = document_history_t::from(slicer_document());
    workspace_controller_t workspace = std::move(*workspace_controller_t::from(history).value);
    task_scheduler_t scheduler{1, 1};
    sys::runtime::audio_slicer_t runtime{scheduler};

    [[nodiscard]] auto read_plan() -> ui::audio_slicer_view_t {
        auto view = slicer_source_view(history.document);
        populate_until_read(runtime, view, history.document, slicer_source().parent_path());
        return std::move(view.slicer);
    }
    // The plan for a coarse typed grid, read from the recording.
    [[nodiscard]] auto review() -> ui::audio_slicer_view_t {
        runtime.revise_draft({.tempo = typed, .division = 4, .bpm = "600"});
        auto plan = read_plan();
        REQUIRE(plan.can_slice);
        return plan;
    }
};
} // namespace

TEST_CASE("Slicer makes every piece a sound at once, in one Undo step", "[unit][audio][slicer-ui]") {
    slicer_session_t session;
    const auto& document = session.history.document;
    const auto before = imported_state_t::from(document);
    const auto plan = session.review();
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);

    CHECK(document.resources.size() == before.resources + shown_sounds(plan));
    CHECK(bgm_event_count(document) > before.events);
    CHECK(std::ranges::equal(document.sound_groups, std::array{"keysound-c4"}, {}, &sound_group_t::name));
    check_slices(document, shown_sounds(plan));

    CHECK(undo_document_command(session.history));
    CHECK(imported_state_t::from(document) == before);
}

TEST_CASE("Slicer does not make the same slices twice", "[unit][audio][slicer-ui]") {
    slicer_session_t session;
    const auto first = session.review();
    session.runtime.slice(session.history, session.workspace, *first.plan_key);

    const auto again = session.read_plan();
    CHECK_FALSE(again.can_slice);
    CHECK(again.message == "This sound already has these slices. To place them again, draw the sound in Compose.");
    CHECK(undo_document_command(session.history));
    CHECK(session.read_plan().can_slice);
}

TEST_CASE("Slicer says in which measure the slices begin", "[unit][audio][slicer-ui]") {
    const std::string source = "#PLAYER 1\n#BPM 120\n#WAV01 keysound-c4.ogg\n#00201:01\n";
    auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    slicer_session_t session{.history = document_history_t::from(std::move(*parsed.value.song))};
    CHECK(session.review().message.contains(" · in BGM from #002"));
}

namespace {
// A BMS chart that has the slicer's source as WAV 01.
auto bms_session(const std::string& objects) -> slicer_session_t {
    const std::string source = "#PLAYER 1\n#BPM 120\n#WAV01 keysound-c4.ogg\n" + objects;
    auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    return {.history = document_history_t::from(std::move(*parsed.value.song))};
}
} // namespace

TEST_CASE("Slicer puts the slices of a keysound in place of every copy", "[unit][audio][slicer-ui]") {
    auto session = bms_session("#00201:01\n#00401:01\n#00511:01\n");
    const auto plan = session.review();
    CHECK(plan.placement.copies == 2);
    CHECK(plan.message.contains(" · in place of 2 copies"));
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    const auto& document = session.history.document;
    CHECK(bgm_event_count(document) == 2 * audible_pieces(plan));
    CHECK(undo_document_command(session.history));
    CHECK(bgm_event_count(document) == 2);
}

namespace {
// Slices the keysound, and opens a second difficulty that plays the whole sound.
struct two_charts_t : slicer_session_t {
    explicit two_charts_t(slicer_session_t session) : slicer_session_t{.history = std::move(session.history)} {
        REQUIRE(apply_duplicate_chart_command(history, first).command.applied);
        const auto plan = review();
        runtime.slice(history, workspace, *plan.plan_key);
        workspace.selected_chart = second = history.document.read_charts().back()->id;
        select_chart();
    }
    void select_chart() {
        const auto& program = *history.document.find_bms_program(second);
        history.bms_edit_target = {.difficulty = second,
                                   .chart = *program.prepared().program.target_chart(program.prepared().program.root())};
    }
    [[nodiscard]] auto read_second() -> ui::audio_slicer_view_t {
        auto view = slicer_source_view(history.document);
        view.chart_id = second;
        populate_until_read(runtime, view, history.document, slicer_source().parent_path());
        return std::move(view.slicer);
    }
    [[nodiscard]] auto second_events() const -> std::size_t {
        std::size_t count{};
        for (const auto& measure : history.document.read_chart(second)->measures) count += measure.bgm_events.size();
        return count;
    }
    chart_id_t first = history.document.read_charts().front()->id, second;
};
} // namespace

TEST_CASE("Slicer uses the slices of a sound again in another difficulty", "[unit][audio][slicer-ui]") {
    two_charts_t session{bms_session("#00201:01\n#00401:01\n")};
    const auto resources = session.history.document.resources.size();
    const auto plan = session.read_second();
    REQUIRE(plan.can_slice);
    check(plan.placement.difficulty == session.history.document.read_chart(session.second)->metadata.name);
    check(!plan.placement.difficulty.empty());
    check(plan.slice_label.starts_with("Place its "));
    check(plan.message.contains("no new sounds"));
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    check(session.second_events() == bgm_event_count(session.history.document));
    check(session.history.document.resources.size() == resources);
    check(!session.read_second().can_slice);
    check(undo_document_command(session.history));
    check(session.second_events() == 2);
}

TEST_CASE("Slicer places slices that were made without a place", "[unit][audio][slicer-ui]") {
    auto session = bms_session("");
    auto settings = ui::audio_slicer_settings_t{.tempo = typed, .division = 4, .bpm = "600", .place_in_chart = false};
    session.runtime.revise_draft(settings);
    session.runtime.slice(session.history, session.workspace, *session.read_plan().plan_key);
    const auto resources = session.history.document.resources.size();
    CHECK_FALSE(session.read_plan().can_slice);

    settings.place_in_chart = true;
    session.runtime.revise_draft(settings);
    const auto plan = session.read_plan();
    REQUIRE(plan.can_slice);
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    CHECK(session.history.document.resources.size() == resources);
    CHECK(bgm_event_count(session.history.document) == audible_pieces(plan));
}

TEST_CASE("Slicer leaves the notes of a keysound alone", "[unit][audio][slicer-ui]") {
    auto session = bms_session("#00201:01\n#00511:01\n");
    const auto plan = session.review();
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    const auto& document = session.history.document;
    const auto& notes = document.read_charts().front()->measures[5].notes;
    REQUIRE(notes.size() == 1);
    CHECK(notes.front().sound == document.resources.front().id);
}

TEST_CASE("Slicer ends a keysound's slices where the sound starts again", "[unit][audio][slicer-ui]") {
    // The second copy starts a sixteenth, 125 ms, after the first.
    auto session = bms_session("#00201:01010000000000000000000000000000\n");
    const auto plan = session.review();
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    const auto placed = bgm_event_count(session.history.document);
    CHECK((placed > audible_pieces(plan) && placed < 2 * audible_pieces(plan)));
}

TEST_CASE("Slicer leaves a keysound alone that only notes play", "[unit][audio][slicer-ui]") {
    auto session = bms_session("#00211:01\n");
    const auto plan = session.review();
    CHECK(plan.placement.blocked == "Only notes play this sound. They stay as they are.");
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    CHECK(bgm_event_count(session.history.document) == 0);
}

TEST_CASE("Slicer slices a sound again on another grid", "[unit][audio][slicer-ui]") {
    slicer_session_t session;
    const auto first = session.review();
    session.runtime.slice(session.history, session.workspace, *first.plan_key);
    session.runtime.revise_draft({.tempo = typed, .division = 8, .bpm = "600"});
    CHECK(session.read_plan().can_slice);
}

TEST_CASE("Slicer has nothing to do for a sound shorter than its grid", "[unit][audio][slicer-ui]") {
    slicer_session_t session;
    session.runtime.revise_draft({.tempo = typed, .division = 4, .bpm = "1"});
    const auto plan = session.read_plan();
    CHECK_FALSE(plan.can_slice);
    CHECK(plan.slice_label == "Slice");
    CHECK(plan.message.starts_with("Nothing to cut: "));
}

TEST_CASE("Slicer applies only the cuts the author looked at", "[unit][audio][slicer-ui]") {
    slicer_session_t session;
    auto key = *session.review().plan_key;
    SECTION("changed document") { ++session.history.document.revision; }
    SECTION("changed chart") { session.workspace.selected_chart.reset(); }
    SECTION("changed options") { ++key.generation; }
    session.runtime.slice(session.history, session.workspace, key);
    CHECK(session.history.undo.empty());
}

TEST_CASE("Slicing a slice reads the same recording", "[unit][audio][slicer-ui]") {
    slicer_session_t session;
    auto& source = session.history.document.audio_assets.front();
    source.part = audio_part_t{.file = "keysound-c4.ogg", .begin_frame = 1'000, .end_frame = 9'000};
    source.source_path = "audio/lead.wav";
    session.runtime.revise_draft({.tempo = typed, .division = 4, .bpm = "600"});
    auto view = slicer_source_view(session.history.document);
    view.total_frames = 8'000;
    populate_until_read(session.runtime, view, session.history.document, slicer_source().parent_path());
    session.runtime.slice(session.history, session.workspace, *view.slicer.plan_key);

    const auto& last = session.history.document.audio_assets.back();
    REQUIRE(last.part);
    CHECK(last.part->file == "keysound-c4.ogg");
    CHECK(last.part->end_frame == 9'000);
    CHECK(last.source_path.parent_path() == "assets/lead-slices");
}

namespace {
// Every WAV ID but one is taken, and the first plays the slicer's source.
auto crowded_bms_document() -> song_document_t {
    std::string source = "#PLAYER 1\n#BPM 120\n#WAV01 keysound-c4.ogg\n#00001:01\n#00011:01\n";
    for (std::uint16_t slot = 2; slot < 36 * 36 - 1; ++slot)
        source += "#WAV" + bms_slot_t::from(slot)->to_text() + " taken" + std::to_string(slot) + ".wav\n";
    auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    return std::move(*parsed.value.song);
}
} // namespace

TEST_CASE("Slicer says before slicing when a BMS chart has too few WAV IDs left", "[unit][audio][slicer-ui]") {
    const auto document = crowded_bms_document();
    task_scheduler_t scheduler{1, 1};
    sys::runtime::audio_slicer_t runtime{scheduler};
    ui::audio_slices_view_t view{.selected_resource_id = document.resources.front().id, .usage_song_id = document.id,
        .selected_asset_id = document.resources.front().asset, .total_frames = 9'600,
        .sample_rate = audio::output_sample_rate, .chart_id = document.read_charts().front()->id,
        .document_revision = document.revision};
    populate_until_read(runtime, view, document, slicer_source().parent_path());
    CHECK_FALSE(view.slicer.can_slice);
    CHECK(view.slicer.message == "2 sounds need a WAV ID each, and the chart has 1 free. "
          "Use fewer cuts, or do not place the sounds in the chart.");
}

namespace {
// The stem plays once, from the second beat of a 120 BPM chart.
auto stem_document(const std::string& notes = R"({"x":0,"y":240,"l":0,"c":false})") -> song_document_t {
    const std::string source = R"({"version":"1.0.0","info":{"title":"t","artist":"a","genre":"g","level":1,
        "init_bpm":120,"resolution":240,"mode_hint":"beat-7k"},"lines":[{"y":960},{"y":1920}],
        "sound_channels":[{"name":"keysound-c4.ogg","notes":[)" + notes + "]}]}";
    auto parsed = parse_bmson_bytes(std::as_bytes(std::span{source.data(), source.size()}));
    REQUIRE(parsed.value);
    return std::move(*parsed.value);
}
auto open_workspace(document_history_t& history) -> workspace_controller_t {
    auto bound = workspace_controller_t::from(history);
    REQUIRE(bound.value);
    return std::move(*bound.value);
}
struct stem_session_t {
    document_history_t history = document_history_t::from(stem_document());
    workspace_controller_t workspace = open_workspace(history);
    task_scheduler_t scheduler{1, 1};
    sys::runtime::audio_slicer_t runtime{scheduler};

    [[nodiscard]] auto read_plan() -> ui::audio_slicer_view_t {
        auto view = slicer_source_view(history.document);
        populate_until_read(runtime, view, history.document, slicer_source().parent_path());
        return std::move(view.slicer);
    }
    auto slice() -> ui::audio_slicer_view_t {
        auto plan = read_plan();
        REQUIRE(plan.can_slice);
        runtime.slice(history, workspace, *plan.plan_key);
        return plan;
    }
    [[nodiscard]] auto sound() const -> const resource_entry_t& { return history.document.resources.front(); }
};

// The button is off because the stem has the cuts, and says so.
void check_nothing_left(const ui::audio_slicer_view_t& plan, std::string_view reason) {
    CHECK_FALSE(plan.can_slice);
    CHECK(plan.slice_label == "New copies get these cuts");
    CHECK(plan.message.starts_with(reason));
}
} // namespace

TEST_CASE("Slicer cuts a BMSON stem where it plays, without new sounds", "[unit][audio][slicer-ui]") {
    stem_session_t session;
    session.runtime.revise_draft({.division = 64});
    const auto plan = session.read_plan();
    REQUIRE(plan.can_slice);

    const auto sounds = session.history.document.resources.size();
    session.runtime.slice(session.history, session.workspace, *plan.plan_key);
    // The first piece keeps the event the stem already had.
    CHECK(bgm_event_count(session.history.document) == audible_pieces(plan));
    CHECK(plan.slice_label == "Cut the stem in the chart · " + std::to_string(audible_pieces(plan) - 1) + " places");
    CHECK(session.history.document.resources.size() == sounds);

    // Reading the same grid again finds nothing left to cut.
    check_nothing_left(session.read_plan(), "New copies of the stem come with these cuts.");
}

TEST_CASE("Slicer keeps cuts for a stem that is not in the chart yet", "[unit][audio][slicer-ui]") {
    stem_session_t session{.history = document_history_t::from(stem_document(""))};
    session.runtime.revise_draft({.division = 64});
    const auto plan = session.slice();
    CHECK(plan.slice_label == "Use these cuts for new copies");
    CHECK(plan.placement.blocked.starts_with("The stem is not in this chart yet."));
    CHECK(session.sound().cut_frames.size() == audible_pieces(plan) - 1);
    CHECK(session.sound().sound_kind == sound_kind_t::stem);
    CHECK(bgm_event_count(session.history.document) == 0);
    check_nothing_left(session.read_plan(), "The stem comes with these cuts when you draw it in Compose.");
}

namespace {
// Two whole copies of the stem, and one that has a cut of its own.
struct copies_session_t : stem_session_t {
    copies_session_t() : stem_session_t{.history = document_history_t::from(stem_document(
        R"({"x":0,"y":0,"l":0,"c":false},{"x":0,"y":480,"l":0,"c":false},{"x":0,"y":960,"l":0,"c":false},{"x":0,"y":1000,"l":0,"c":true})"))} {}
    [[nodiscard]] auto events() const -> std::size_t { return bgm_event_count(history.document); }
};
} // namespace

TEST_CASE("Slicer cuts every whole copy of a stem", "[unit][audio][slicer-ui]") {
    copies_session_t session;
    const auto before = session.events();
    session.runtime.revise_draft({.division = 64});
    const auto plan = session.slice();
    const auto cuts = audible_pieces(plan) - 1;
    CHECK(plan.slice_label == "Cut 2 copies in the chart · " + std::to_string(2 * cuts) + " places");
    CHECK(session.events() == before + 2 * cuts);
    CHECK(session.sound().cut_frames.size() == cuts);
    CHECK(undo_document_command(session.history));
    CHECK(session.events() == before);
}

TEST_CASE("Slicer leaves the copies of a stem in the chart alone on request", "[unit][audio][slicer-ui]") {
    copies_session_t session;
    const auto before = session.events();
    session.runtime.revise_draft({.division = 64, .place_in_chart = false});
    CHECK(session.slice().slice_label == "Use these cuts for new copies");
    CHECK(session.events() == before);
    CHECK_FALSE(session.sound().cut_frames.empty());
}

TEST_CASE("Slicer makes sounds of a stem on request", "[unit][audio][slicer-ui]") {
    stem_session_t session;
    session.runtime.revise_draft({.division = 64, .makes_sounds = true});
    const auto plan = session.slice();
    CHECK(plan.slice_label.starts_with("Slice into "));
    CHECK(plan.message.contains(" · in BGM from M1"));
    CHECK(plan.message.ends_with("one WAV each on export"));
    CHECK_FALSE(session.read_plan().can_slice);
}

TEST_CASE("Slicer puts the sounds of a stem in its place", "[unit][audio][slicer-ui]") {
    stem_session_t session;
    session.runtime.revise_draft({.division = 64, .makes_sounds = true});
    const auto sounds = session.history.document.resources.size();
    const auto plan = session.slice();
    CHECK(session.history.document.resources.size() == sounds + shown_sounds(plan));
    CHECK(bgm_event_count(session.history.document) == audible_pieces(plan));
    CHECK(session.sound().sound_kind == sound_kind_t::keysound);
    CHECK(undo_document_command(session.history));
    CHECK(bgm_event_count(session.history.document) == 1);
}

TEST_CASE("Slicer puts sounds in place of every whole copy of a stem", "[unit][audio][slicer-ui]") {
    copies_session_t session;
    session.runtime.revise_draft({.division = 64, .makes_sounds = true});
    const auto plan = session.slice();
    CHECK(plan.placement.copies == 2);
    // The copy that has a cut keeps both of its events.
    CHECK(session.events() == 2 * audible_pieces(plan) + 2);
}

TEST_CASE("Slicer makes sounds of a stem for Draw", "[unit][audio][slicer-ui]") {
    stem_session_t session{.history = document_history_t::from(stem_document(""))};
    session.runtime.revise_draft({.division = 64, .makes_sounds = true});
    const auto plan = session.slice();
    CHECK(plan.placement.blocked.contains("comes down as its slices"));
    CHECK(plan.message.ends_with("draw the sound in Compose to place them"));
    CHECK(bgm_event_count(session.history.document) == 0);
    CHECK(session.read_plan().message == "This sound already has these slices. To place them again, draw the sound in Compose.");
}

TEST_CASE("Slicer finds where a chart plays a whole recording", "[unit][audio][slicer-ui]") {
    auto document = stem_document();
    auto& chart = document.charts.front();
    const auto sound = document.resources.front().id;
    const auto playback = sys::whole_playback_t::find(chart, sound);
    REQUIRE(playback);
    CHECK((playback->row == 240 && playback->is_stem()));

    // A recording that starts over has no single place in the chart.
    auto again = chart.sound_channels.front().events.front();
    again.id = object_id_t{90'000};
    again.position.row = 480;
    chart.sound_channels.front().events.push_back(again);
    CHECK_FALSE(sys::whole_playback_t::find(chart, sound));
    CHECK_FALSE(sys::whole_playback_t::find(chart, resource_id_t{999}));
}

TEST_CASE("Slicer follows the cuts placed on a sound instead of its grid", "[unit][audio][slicer-ui][sound-cuts]") {
    stem_session_t session;
    const auto sound = session.history.document.resources.front().id;
    session.runtime.revise_draft({.division = 64, .join_held = true});
    const auto proposed = session.read_plan();
    check(!proposed.has_placed_cuts);
    check(proposed.snap_frames == proposed.cut_frames);

    const ui::audio_cuts_edit_t edit{.resource = sound, .document_revision = session.history.document.revision,
                                     .cut_frames = {2'000, 5'000, 1'000'000'000}};
    sys::apply_sound_cut_edit(session.history, session.workspace, edit, notification_sink_t::muted());
    const auto placed = session.read_plan();
    check(placed.has_placed_cuts);
    // One past the end of the sound does nothing.
    check(placed.cut_frames == std::vector<std::uint64_t>{2'000, 5'000});
    check(placed.snap_frames == proposed.snap_frames);
    check(placed.message.starts_with("2 cuts by hand · "));

    // Drawn before that edit: the cuts it would replace are not the ones the author saw.
    sys::apply_sound_cut_edit(session.history, session.workspace, edit, notification_sink_t::muted());
    check(undo_document_command(session.history));
    check(!undo_document_command(session.history));
}

TEST_CASE("Slicer needs no tempo for cuts placed by hand", "[unit][audio][slicer-ui][sound-cuts]") {
    stem_session_t session;
    session.history.document.resources.front().cut_frames = {3'000};
    session.runtime.revise_draft({.tempo = typed, .bpm = "", .place_in_chart = false});
    const auto plan = session.read_plan();
    CHECK(plan.snap_frames.empty());
    CHECK(plan.cut_frames == std::vector<std::uint64_t>{3'000});
}
