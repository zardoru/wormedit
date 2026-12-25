#include "sys/audio/audio_slicer_runtime.h"
#include "sys/audio/sound_cut_actions.h"
#include "../support/temporary_directory.h"
#include "ui/frontend/audio_slices_view.h"
#include <wormedit/audio/decoder.h>
#include <wormedit/core/bms_slot.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/osu_mania.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <fstream>
#include <source_location>
#include <thread>
using namespace wormedit;
namespace {
auto slicer_document() -> song_document_t {
    const std::string source = "osu file format v14\n[General]\nMode:3\nAudioFilename:keysound-c4.ogg\n"
        "[Difficulty]\nCircleSize:4\n[TimingPoints]\n0,500,4,1,0,100,1,0\n"
        "[HitObjects]\n64,192,100,1,0,0:0:0:0:keysound-c4.ogg\n";
    auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span{source.data(), source.size()}));
    REQUIRE(parsed.value);
    return std::move(*parsed.value);
}
auto slicer_source() -> std::filesystem::path {
    return std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio/keysound-c4.ogg";
}
void finish_slicing(sys::runtime::audio_slicer_t& runtime, document_history_t& history,
    workspace_controller_t& workspace) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (runtime.is_busy() && std::chrono::steady_clock::now() < deadline) {
        runtime.poll(history, workspace);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    REQUIRE_FALSE(runtime.is_busy());
    CHECK_FALSE(runtime.view().cancelling);
}
void check_cancellation_pending(const ui::file_job_view_t& view) {
    CHECK(view.active);
    CHECK(view.cancelling);
}
constexpr auto typed = ui::audio_slicer_tempo_t::typed;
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
    runtime.populate(view, {.document = document, .asset_base = {}, .can_write_files = true});
    CHECK(view.slicer.can_slice);
    CHECK(view.slicer.draft == settings);
    REQUIRE(view.slicer.cut_frames.size() == 8);
    CHECK(view.slicer.cut_frames.front() == 3'000);
}
void check_slice(const std::filesystem::path& project, const bulk_sound_import_entry_t& entry) {
    CHECK(entry.kind == sound_kind_t::keysound);
    audio::decoder_t decoder;
    REQUIRE(entry.asset.project_path);
    REQUIRE(decoder.open(project / *entry.asset.project_path));
    CHECK(decoder.info()->output_frame_count == entry.asset.audio_stream->frame_count);
}
auto render_unpublished(const sys::audio_slicer_request_t& request) -> std::filesystem::path {
    auto prepared = sys::prepare_audio_slices(request, {});
    INFO((prepared ? "prepared" : prepared.error().message));
    REQUIRE(prepared);
    const auto output = (*prepared)->directory;
    REQUIRE_FALSE((*prepared)->import.entries.empty());
    for (const auto& entry : (*prepared)->import.entries) {
        check_slice(request.project_directory, entry);
    }
    return output;
}
void check_discarded(const document_history_t& history, std::size_t before, const std::filesystem::path& directory) {
    CHECK(history.document.resources.size() == before);
    CHECK(history.undo.empty());
    // Cancellation may stop the worker before it creates the output parent.
    const auto assets = directory / "assets";
    CHECK((!std::filesystem::exists(assets) || std::filesystem::is_empty(assets)));
}
auto bgm_event_count(const song_document_t& document) -> std::size_t {
    std::size_t count{};
    for (const auto& measure : document.charts.front().measures) count += measure.bgm_events.size();
    return count;
}
struct imported_state_t {
    std::size_t resources{}, events{};
    static auto from(const song_document_t& document) -> imported_state_t {
        return {.resources = document.resources.size(), .events = bgm_event_count(document)};
    }
    auto operator==(const imported_state_t&) const -> bool = default;
};
void check_slice_files(const song_document_t& document, const std::filesystem::path& base) {
    const auto& imported = document.audio_assets.back().source_path;
    CHECK(imported.is_relative());
    CHECK(std::filesystem::exists(base / imported));
}
// The slices and their places in the chart are one Undo step, which keeps the files for Redo.
void check_imported(document_history_t& history, const imported_state_t& before, const std::filesystem::path& base) {
    REQUIRE(history.undo.size() == 1);
    CHECK(bgm_event_count(history.document) > before.events);
    CHECK(std::ranges::equal(history.document.sound_groups, std::array{"keysound-c4"}, {}, &sound_group_t::name));
    check_slice_files(history.document, base);
    const auto sliced = history.document.audio_assets.back().source_path;
    CHECK(undo_document_command(history));
    CHECK(imported_state_t::from(history.document) == before);
    CHECK(std::filesystem::exists(base / sliced));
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
TEST_CASE("Slicer background rendering cleans unpublished WAVs and preserves its source", "[unit][audio][slicer-ui]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto original_size = std::filesystem::file_size(slicer_source());
    sys::audio_slicer_request_t request{.settings = {}, .source = slicer_source(),
        .project_directory = directory->path(), .relative_directory = "audio",
        .cuts = {{0, 2'000}, {2'000, 4'000}}, .chart = chart_id_t{1},
        .progress = std::make_shared<job_progress_t>()};
    const auto output = render_unpublished(request);
    CHECK_FALSE(std::filesystem::exists(output));
    CHECK(std::filesystem::file_size(slicer_source()) == original_size);
    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(sys::prepare_audio_slices(request, stop.get_token()));
    CHECK(std::filesystem::is_empty(directory->path() / "audio"));
}
namespace {
auto slicer_source_view(const song_document_t& document) -> ui::audio_slices_view_t {
    const auto& resource = document.resources.front();
    audio::decoder_t decoder;
    REQUIRE(decoder.open(slicer_source()));
    return {.selected_resource_id = resource.id, .usage_song_id = document.id,
        .selected_asset_id = resource.asset, .total_frames = decoder.info()->output_frame_count,
        .sample_rate = audio::output_sample_rate, .chart_id = document.charts.front().id,
        .document_revision = document.revision};
}
// Shows the plan until the sound has been read, as the open tab does each frame.
void populate_until_read(sys::runtime::audio_slicer_t& runtime, ui::audio_slices_view_t& view,
                         const song_document_t& document, const std::filesystem::path& base,
                         bool can_write_files = true) {
    view.visible = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    do {
    runtime.populate(view, {.document = document, .asset_base = base, .can_write_files = can_write_files});
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    } while (view.slicer.pieces.empty() && std::chrono::steady_clock::now() < deadline);
    REQUIRE_FALSE(view.slicer.pieces.empty());
}
void check_stale_plan(sys::runtime::audio_slicer_t& runtime, const song_document_t& document,
                      ui::audio_slicer_plan_key_t key, const std::filesystem::path& base) {
    const auto rejected = runtime.start(document, key, document.charts.front().id, base);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == failure_code_t::stale_generation);
    CHECK_FALSE(runtime.is_busy());
}
auto start_reviewed_slice(sys::runtime::audio_slicer_t& runtime, const song_document_t& document,
                          const std::filesystem::path& base) -> ui::audio_slicer_view_t {
    auto view = slicer_source_view(document);
    populate_until_read(runtime, view, document, base);
    REQUIRE(view.slicer.plan_key);
    const auto original = *view.slicer.plan_key;
    runtime.revise_draft({.tempo = typed, .division = 4, .bpm = "600"});
    check_stale_plan(runtime, document, original, base);
    populate_until_read(runtime, view, document, base);
    REQUIRE(view.slicer.can_slice);
    REQUIRE(view.slicer.plan_key);
    CHECK(*view.slicer.plan_key != original);
    REQUIRE(runtime.start(document, *view.slicer.plan_key, view.chart_id, base));
    return std::move(view.slicer);
}
} // namespace

TEST_CASE("Slicer imports one batch with Undo and discards stale or cancelled work", "[unit][audio][slicer-ui]") {
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    std::filesystem::copy_file(slicer_source(), directory->path() / "keysound-c4.ogg");
    auto history = document_history_t::from(slicer_document());
    const auto before = imported_state_t::from(history.document);
    auto bound = workspace_controller_t::from(history);
    REQUIRE(bound.value);
    auto workspace = std::move(*bound.value);
    task_scheduler_t scheduler{1, 1};
    notification_center_t center;
    sys::runtime::audio_slicer_t runtime{scheduler, notification_sink_t{center}};
    const auto reviewed = start_reviewed_slice(runtime, history.document, directory->path());
    bool discard{};
    SECTION("accepted") {}
    SECTION("stale revision") { ++history.document.revision; discard = true; }
    SECTION("changed chart") { workspace.selected_chart.reset(); discard = true; }
    SECTION("cancelled") {
        runtime.cancel();
        check_cancellation_pending(runtime.view());
        discard = true;
    }
    finish_slicing(runtime, history, workspace);
    center.drain_inbox(notification_time_t{});
    const auto messages = center.snapshot(notification_capacity);
    REQUIRE(messages.size() == 1);
    INFO(messages.front().message);
    if (discard) {
        check_discarded(history, before.resources, directory->path());
    } else {
        const auto sounds = std::ranges::count(reviewed.pieces, ui::audio_slicer_piece_kind_t::sound,
                                               &ui::audio_slicer_piece_t::kind);
        CHECK(history.document.resources.size() == before.resources + static_cast<std::size_t>(sounds));
        check_imported(history, before, directory->path());
    }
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
    CHECK(view.slicer.message == "2 sounds need a WAV ID each, and the chart has 1 free. Use fewer cuts.");
}

namespace {
// The stem plays once, from the second beat of a 120 BPM chart.
auto stem_document() -> song_document_t {
    const std::string source = R"({"version":"1.0.0","info":{"title":"t","artist":"a","genre":"g","level":1,
        "init_bpm":120,"resolution":240,"mode_hint":"beat-7k"},"lines":[{"y":960}],
        "sound_channels":[{"name":"keysound-c4.ogg","notes":[{"x":0,"y":240,"l":0,"c":false}]}]})";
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
        // Cutting a stem writes nothing, so an unsaved project will do.
        populate_until_read(runtime, view, history.document, slicer_source().parent_path(), false);
        return std::move(view.slicer);
    }
};
auto audible_pieces(const ui::audio_slicer_view_t& view) -> std::size_t {
    return view.pieces.size() - static_cast<std::size_t>(std::ranges::count(
        view.pieces, ui::audio_slicer_piece_kind_t::silence, &ui::audio_slicer_piece_t::kind));
}
} // namespace

TEST_CASE("Slicer cuts a BMSON stem where it plays, without files", "[unit][audio][slicer-ui]") {
    stem_session_t session;
    session.runtime.revise_draft({.division = 64});
    const auto plan = session.read_plan();
    REQUIRE(plan.can_slice);

    const auto sounds = session.history.document.resources.size();
    session.runtime.cut_stem(session.history, session.workspace, *plan.plan_key);
    // The first piece keeps the event the stem already had.
    CHECK(bgm_event_count(session.history.document) == audible_pieces(plan));
    CHECK(plan.slice_label == "Cut the stem in " + std::to_string(audible_pieces(plan) - 1) + " places");
    CHECK(session.history.document.resources.size() == sounds);

    // Reading the same grid again finds nothing left to cut.
    const auto again = session.read_plan();
    CHECK((!again.can_slice && again.message == "The stem already has these cuts."));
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

namespace {
void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}
} // namespace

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
