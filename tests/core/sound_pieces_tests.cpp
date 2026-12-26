#include <wormedit/core/bmson_lane_mode.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/chart_editor.h>
#include <wormedit/core/semantic_layer_editor.h>
#include <wormedit/core/sound_cuts.h>
#include <wormedit/core/sound_export.h>
#include <wormedit/core/sound_import.h>
#include <wormedit/core/sound_pieces.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/conversion.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit;
namespace {

void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}

using rows_t = std::vector<std::uint64_t>;

auto rows_of(const chart_document_t& chart, std::span<const object_id_t> events) -> rows_t {
    const auto index = measure_index_t::from(chart);
    rows_t rows;
    for (const auto id : events)
        if (const auto* event = chart.find_bgm_event(id)) rows.push_back(*index->row_of(event->position));
    std::ranges::sort(rows);
    return rows;
}

// At 120 BPM a beat is 22050 frames. The loop's slices play on beats 1, 2 and 4, the first
// one again on beat 3.
constexpr std::uint64_t beat = 22'050;

auto slice(std::string_view folder, std::string name, std::uint64_t begin, std::uint64_t end, rows_t repeats = {})
    -> bulk_sound_import_entry_t {
    return {.asset = {.source_path = std::string{folder} + "/" + name + ".wav",
                .part = audio_part_t{.file = "loop.ogg", .begin_frame = begin, .end_frame = end,
                                     .repeat_frames = std::move(repeats)},
                .name = name,
                .audio_stream = audio_stream_info_t{sound_cut_rate, 2, end - begin, true}}};
}

struct loop_project_t {
    document_history_t history = document_history_t::from(chart());
    chart_id_t id = history.document.read_charts().front()->id;
    resource_id_t loop = history.document.resources.front().id;

    loop_project_t() {
        const auto& owner = *history.document.prepared_bms_programs.front();
        history.bms_edit_target = {.difficulty = owner.difficulty(),
                                   .chart = *owner.prepared().program.target_chart(owner.prepared().program.root())};
    }
    [[nodiscard]] static auto chart() -> song_document_t {
        const std::string source = "#PLAYER 1\n#TITLE t\n#BPM 120\n#WAV01 loop.ogg\n#00101:01\n";
        auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
                                      {.lane_profile_id = "bme-7k-outside-scratch"});
        REQUIRE(parsed.value.song);
        return std::move(*parsed.value.song);
    }
    void import(std::vector<bulk_sound_import_entry_t> slices) {
        const auto imported = apply_bulk_sound_import(history, {.chart = id, .entries = std::move(slices)});
        INFO((imported.diagnostics.empty() ? "applied" : imported.diagnostics.front().message));
        REQUIRE(imported.applied);
    }
    void slice_loop() {
        import({slice("loop-slices", "loop_001", 0, beat, {2 * beat}), slice("loop-slices", "loop_002", beat, 2 * beat),
                slice("loop-slices", "loop_003", 3 * beat, 4 * beat)});
    }
    [[nodiscard]] auto view() const -> const chart_document_t& { return *history.document.read_chart(id); }
    [[nodiscard]] auto place(std::uint64_t row) -> placed_sound_pieces_t {
        document_command_transaction_t transaction(history);
        return place_sound_pieces(transaction, {.chart = id, .sound = loop,
            .position = *measure_index_t::from(view())->position_at(row), .source_lane = view().bgm_source_lanes.front().id});
    }
    // The WAV IDs of the slices in the chart, in their order; empty for one without.
    [[nodiscard]] auto wav_ids() const -> std::vector<std::string> {
        std::vector<std::string> ids;
        for (const auto& resource : history.document.resources) {
            if (resource.id == loop) continue;
            const auto* bound = history.document.prepared_bms_programs.front()->read_bound_resource(resource.id);
            ids.push_back(bound && !bound->target_identities.empty() ? bound->target_identities.front().identifier : "");
        }
        return ids;
    }
    [[nodiscard]] auto draw(std::size_t slice, std::size_t lane, std::uint64_t row) -> document_command_result_t {
        return apply_resource_placement(history, {.chart = id, .resource = history.document.resources[slice + 1].id,
            .position = *measure_index_t::from(view())->position_at(row), .lane = view().lane_layouts.front().layout.lanes[lane].id});
    }
    [[nodiscard]] auto exported() const -> std::string {
        const auto written = write_bms_program(history.document.prepared_bms_programs.front()->prepared());
        REQUIRE(written.value);
        return *written.value;
    }
    [[nodiscard]] auto piece_frames() const -> rows_t {
        rows_t frames;
        for (const auto& piece : find_sound_pieces(history.document, loop)) frames.push_back(piece.begin_frame);
        return frames;
    }
};

auto lane_of(const chart_document_t& chart, const placed_sound_pieces_t& placed) -> object_id_t {
    const auto lane = chart.find_bgm_event(placed.events.front())->source_lane;
    check(std::ranges::all_of(placed.events, [&](auto id) { return chart.find_bgm_event(id)->source_lane == lane; }));
    return lane;
}

} // namespace

TEST_CASE("A sound knows the slices that play it", "[unit][sound-pieces]") {
    loop_project_t project;
    check(project.piece_frames().empty());
    project.slice_loop();
    check(project.piece_frames() == rows_t{0, beat, 2 * beat, 3 * beat});
    const auto pieces = find_sound_pieces(project.history.document, project.loop);
    check(pieces[0].sound == pieces[2].sound && pieces[0].sound != pieces[1].sound);

    SECTION("slicing a slice again leaves the loop's own slices alone") {
        project.import({slice("loop_002-slices", "a", beat, beat + 100), slice("loop_002-slices", "b", beat + 100, 2 * beat)});
        check(project.piece_frames() == rows_t{0, beat, 2 * beat, 3 * beat});
        const auto inner = find_sound_pieces(project.history.document, pieces[1].sound);
        check(inner.size() == 2 && inner[0].begin_frame == 0 && inner[1].begin_frame == 100);
    }
    SECTION("slicing the loop again takes over") {
        project.import({slice("loop-slices-2", "a", 0, 2 * beat), slice("loop-slices-2", "b", 2 * beat, 4 * beat)});
        check(project.piece_frames() == rows_t{0, 2 * beat});
    }
    SECTION("repeats survive saving") {
        const auto written = write_native_project(project.history.document);
        REQUIRE(written.value);
        const auto read = parse_native_project(*written.value);
        REQUIRE(read.value);
        check(find_sound_pieces(*read.value, project.loop) == pieces);
        // A build from before slices refuses the file, where it would lose them with the next save.
        check(read.value->schema_version >= 30);
    }
}

TEST_CASE("Placing a sliced loop puts every slice down in one step", "[unit][sound-pieces]") {
    loop_project_t project;
    project.slice_loop();
    const auto index = measure_index_t::from(project.view());
    const auto quarter = index->row_of({project.view().measures[1].id, 0}).value() / 4;
    const auto undo_depth = project.history.undo.size();

    const auto first = project.place(0);
    REQUIRE(first.command.applied);
    check(rows_of(project.view(), first.events) == rows_t{0, quarter, 2 * quarter, 3 * quarter});
    check(project.history.undo.size() == undo_depth + 1);
    check(lane_of(project.view(), first) == project.view().bgm_source_lanes.front().id);

    // The same place again: the column is taken there, so another one holds the second copy.
    const auto second = project.place(0);
    REQUIRE(second.command.applied);
    check(lane_of(project.view(), second) != project.view().bgm_source_lanes.front().id);

    // From the middle of the last measure on, the chart has to grow.
    const auto measures = project.view().measures.size();
    const auto third = project.place(6 * quarter);
    check(rows_of(project.view(), third.events) == rows_t{6 * quarter, 7 * quarter, 8 * quarter, 9 * quarter});
    check(project.view().measures.size() == measures + 1);

    check(undo_document_command(project.history) && undo_document_command(project.history) && undo_document_command(project.history));
    check(rows_of(project.view(), first.events).empty());
}

namespace {
using ids_t = std::vector<std::string>;

struct drawn_project_t : loop_project_t {
    drawn_project_t() {
        slice_loop();
        check(wav_ids() == ids_t{"", "", ""} && !exported().contains("loop_00"));
        const auto drawn = draw(1, 0, 0);
        INFO((drawn.diagnostics.empty() ? "applied" : drawn.diagnostics.front().message));
        REQUIRE(drawn.applied);
        check(wav_ids() == ids_t{"", "02", ""});
    }
};
} // namespace

TEST_CASE("A slice gets its WAV ID when the chart first plays it", "[unit][sound-pieces][bms-program]") {
    drawn_project_t project;
    const auto text = project.exported();
    check(text.contains("#WAV02 loop-slices/loop_002.wav"));
    check(!text.contains("loop_001") && !text.contains("loop_003"));
    check(project.draw(1, 1, 0).applied && project.wav_ids() == ids_t{"", "02", ""});
    check(project.place(0).command.applied && project.wav_ids() == ids_t{"03", "02", "04"});
    check(undo_document_command(project.history) && undo_document_command(project.history));
    check(undo_document_command(project.history) && project.wav_ids() == ids_t{"", "", ""});
}

namespace {
// The project of drawn_project_t with a second difficulty, which is the open one.
struct two_charts_t : drawn_project_t {
    chart_id_t first = id;
    two_charts_t() {
        REQUIRE(apply_duplicate_chart_command(history, id).command.applied);
        open(history.document.prepared_bms_programs.back()->difficulty());
    }
    void open(chart_id_t chart) {
        const auto& owner = *history.document.find_bms_program(chart);
        id = chart;
        history.bms_edit_target = {.difficulty = chart,
                                   .chart = *owner.prepared().program.target_chart(owner.prepared().program.root())};
    }
    [[nodiscard]] auto wav_id(std::size_t slice) const -> std::string {
        const auto* bound = history.document.find_bms_program(id)->read_bound_resource(history.document.resources[slice + 1].id);
        return bound && !bound->target_identities.empty() ? bound->target_identities.front().identifier : "";
    }
    [[nodiscard]] auto used_ids() const -> std::size_t { return bms_wav_capacity(history.document, &view()).used; }
};
} // namespace

TEST_CASE("Every difficulty has WAV IDs of its own", "[unit][sound-pieces][bms-program]") {
    two_charts_t project;
    // Both start with the loop and one slice.
    check(project.used_ids() == 2);
    REQUIRE(project.draw(0, 3, 0).applied);
    check(project.wav_id(0) == "03" && project.used_ids() == 3);
    project.open(project.first);
    check(project.used_ids() == 2 && project.wav_id(0).empty());

    // The ID that the sound has in the other difficulty is free here too.
    REQUIRE(project.draw(2, 1, 0).applied);
    check(project.wav_id(2) == "04");
    REQUIRE(project.draw(0, 2, 0).applied);
    check(project.wav_id(0) == "03" && project.used_ids() == 4);
}

TEST_CASE("Renumbering one difficulty leaves sounds without an ID and other difficulties alone", "[unit][sound-pieces][bms-program]") {
    two_charts_t project;
    REQUIRE(project.draw(0, 3, 0).applied);
    const auto text = project.exported();
    REQUIRE(apply_bms_identifier_renumber(project.history, {.name_space = "WAV", .resources = {}}).applied);
    // By name: loop.ogg, loop_001 and loop_002. Nothing plays loop_003.
    check(project.wav_id(0) == "02" && project.wav_id(1) == "03" && project.wav_id(2).empty());
    check(project.exported() == text);
    check(!apply_bms_identifier_renumber(project.history,
        {.name_space = "WAV", .resources = {project.history.document.resources[3].id}}).applied);
}

TEST_CASE("A slice gets its WAV ID when a note changes to it", "[unit][sound-pieces][bms-program]") {
    drawn_project_t project;
    const auto slice = project.history.document.resources[3].id;
    const auto& note = project.view().measures.front().notes.front();
    REQUIRE(apply_resource_assignment(project.history, {.chart = project.id, .resource = slice,
        .objects = {{editor_selection_object_kind_t::note, note.id}}}).applied);
    check(project.wav_ids() == ids_t{"", "02", "03"});
    check(project.view().measures.front().notes.front().sound == slice);
}

TEST_CASE("A sound that only has a WAV ID is unused and can be deleted", "[unit][sound-pieces][bms-program]") {
    drawn_project_t project;
    const auto slice = project.history.document.resources[2].id;
    const auto uses = [&](resource_id_t sound) { return count_resource_references(project.history.document)[sound.value]; };
    check(uses(slice) == 1 && uses(project.loop) == 1);
    check(!apply_resource_deletion(project.history, slice).applied);

    REQUIRE(apply_resource_assignment(project.history, {.chart = project.id, .resource = project.history.document.resources[3].id,
        .objects = {{editor_selection_object_kind_t::note, project.view().measures.front().notes.front().id}}}).applied);
    check(uses(slice) == 0 && project.wav_ids() == ids_t{"", "02", "03"});
    REQUIRE(apply_resource_deletion(project.history, slice).applied);
    check(project.wav_ids() == ids_t{"", "03"} && !project.exported().contains("#WAV02"));
    REQUIRE(undo_document_command(project.history));
    check(project.wav_ids() == ids_t{"", "02", "03"});
}

TEST_CASE("A slice that is not played yet takes layers", "[unit][sound-pieces][bms-program]") {
    loop_project_t project;
    project.slice_loop();
    REQUIRE(apply_semantic_layer_edit(project.history, insert_edit_t<semantic_layer_edit_value_t>{.chart = project.id,
        .value = {.name = "Lead", .color = {.red = 1.0, .alpha = 1.0}}}).applied);
    const auto layer = project.view().semantic_layers.front().id;
    const auto slice = project.history.document.resources[1].id;
    const auto added = apply_sound_layer_membership(project.history, {.chart = project.id, .resources = {slice}, .layer = layer});
    INFO((added.diagnostics.empty() ? "applied" : added.diagnostics.front().message));
    REQUIRE(added.applied);
    check(sound_default_layers_for_placement(project.view(), slice) == std::vector{layer});
    check(project.wav_ids().front().empty());
}

TEST_CASE("Slices after a gap in front land on the beat", "[unit][sound-pieces]") {
    loop_project_t project;
    constexpr std::uint64_t gap = 1'500;
    REQUIRE(apply_sound_cuts(project.history, {.sound = project.loop, .cut_frames = {}, .start_frame = gap}).applied);
    project.import({slice("loop-slices", "a", gap, gap + beat), slice("loop-slices", "b", gap + beat, gap + 2 * beat)});
    const auto index = measure_index_t::from(project.view());
    const auto quarter = index->row_of({project.view().measures[1].id, 0}).value() / 4;
    const auto placed = project.place(0);
    REQUIRE(placed.command.applied);
    check(rows_of(project.view(), placed.events) == rows_t{0, quarter});
}

TEST_CASE("The part of a sound before its start leads into the beat", "[unit][sound-pieces]") {
    loop_project_t project;
    REQUIRE(apply_sound_cuts(project.history, {.sound = project.loop, .cut_frames = {}, .start_frame = beat}).applied);
    project.import({slice("loop-slices", "swell", beat / 2, beat), slice("loop-slices", "a", beat, 2 * beat)});
    const auto measure = measure_index_t::from(project.view())->row_of({project.view().measures[1].id, 0}).value();
    const auto placed = project.place(measure);
    REQUIRE(placed.command.applied);
    check(rows_of(project.view(), placed.events) == rows_t{measure - measure / 8, measure});
    // Nothing can play before the chart does.
    const auto first = project.place(0);
    REQUIRE(first.command.applied);
    check(rows_of(project.view(), first.events) == rows_t{0});

    const auto lead_in = lead_in_t::from(project.view(), beat / 2 + 100, beat, sound_cut_rate, measure);
    REQUIRE(lead_in);
    // Whole 192nds: 459.4 frames each.
    check(lead_in->row == measure - 25 * (measure / 192) && lead_in->frames == 11'484);
    check(!lead_in_t::from(project.view(), beat, beat, sound_cut_rate, 0));
}

namespace {
void set_exported(document_history_t& history, resource_id_t sound, bool is_exported) {
    const auto& resource = *std::ranges::find(history.document.resources, sound, &resource_entry_t::id);
    REQUIRE(apply_resource_sound_metadata(history, {.resource = sound, .kind = resource.sound_kind,
        .tags = resource.tags, .is_exported = is_exported}).applied);
}

auto exported_song(const song_document_t& song) -> song_document_t {
    auto exported = song_for_export(song);
    INFO((exported ? "exported" : exported.error()));
    REQUIRE(exported);
    return std::move(*exported);
}

auto exported_bms(const song_document_t& song) -> std::string {
    const auto written = write_bms_program(exported_song(song).prepared_bms_programs.front()->prepared());
    REQUIRE(written.value);
    return *written.value;
}

auto exported_names(const song_document_t& song) -> std::vector<std::string> {
    std::vector<std::string> names;
    for (const auto& resource : exported_song(song).resources) names.push_back(resource.name);
    return names;
}
} // namespace

TEST_CASE("A sound that nothing plays yet does not get in the way of an export", "[unit][sound-pieces][sound-export]") {
    drawn_project_t project;
    auto song = project.history.document;
    song.audio_assets.push_back({asset_id_t{9'000}, "spare.wav", {}});
    song.resources.push_back({.id = resource_id_t{9'001}, .name = "spare.wav", .asset = asset_id_t{9'000}});
    const auto converted = convert_document(exported_song(song), {.target = format_family_t::bms, .chart = project.id});
    INFO((converted.diagnostics.empty() ? "converted" : converted.diagnostics.front().message));
    REQUIRE(converted);
    const std::string_view text = converted.outputs.front().bytes;
    check(text.contains("loop_002") && !text.contains("spare"));
}

TEST_CASE("Exported charts leave out slices that nothing plays", "[unit][sound-pieces][sound-export]") {
    drawn_project_t project;
    const auto& song = project.history.document;
    check(exported_names(song) == ids_t{song.resources[0].name, "loop_002"});
    const auto text = exported_bms(song);
    check(text.contains("#WAV01 loop.ogg") && text.contains("#WAV02 loop-slices/loop_002.wav"));
    check(song.resources.size() == 4);
}

TEST_CASE("Exported charts leave out a local sound and its BGM", "[unit][sound-pieces][sound-export]") {
    drawn_project_t project;
    set_exported(project.history, project.loop, false);
    const auto saved = write_native_project(project.history.document);
    REQUIRE(saved.value);
    const auto read = parse_native_project(*saved.value);
    REQUIRE(read.value);
    check(!read.value->resources[0].is_exported && read.value->resources[1].is_exported);
    const auto text = exported_bms(project.history.document);
    check(!text.contains("loop.ogg") && !text.contains("#00101:"));
    check(text.contains("#WAV02 loop-slices/loop_002.wav"));
    check(project.exported().contains("#WAV01 loop.ogg"));
    REQUIRE(undo_document_command(project.history));
    check(exported_bms(project.history.document).contains("#WAV01 loop.ogg"));
}

TEST_CASE("A sound that a note plays is exported all the same", "[unit][sound-pieces][sound-export]") {
    drawn_project_t project;
    set_exported(project.history, project.history.document.resources[2].id, false);
    check(exported_bms(project.history.document) == project.exported());
}

TEST_CASE("A sound without slices cannot be placed as slices", "[unit][sound-pieces]") {
    loop_project_t project;
    const auto placed = project.place(0);
    check(!placed.command.applied && placed.events.empty() && !placed.command.diagnostics.empty());
}

namespace {
// Four measures of 960 rows at 120 BPM: a beat is 240 rows. One stem of eight beats plays at 0.
struct stem_project_t {
    document_history_t history = document_history_t::from(chart());

    [[nodiscard]] static auto chart() -> song_document_t {
        const std::string source = R"({"version":"1.0.0","info":{"title":"t","artist":"a","genre":"g","level":1,
            "init_bpm":120,"resolution":240,"mode_hint":"beat-7k"},
            "lines":[{"y":960},{"y":1920},{"y":2880},{"y":3840}],
            "sound_channels":[{"name":"lead.wav","notes":[{"x":0,"y":0,"l":0,"c":false}]}]})";
        auto parsed = parse_bmson_bytes(std::as_bytes(std::span{source.data(), source.size()}));
        REQUIRE(parsed.value);
        parsed.value->audio_assets.front().stream = {sound_cut_rate, 2, 8 * beat, true};
        parsed.value->resources.front().missing = false;
        auto& chart = parsed.value->charts.front();
        chart.bgm_source_lanes.front().stem_channel = chart.sound_channels.front().id;
        return std::move(*parsed.value);
    }
    [[nodiscard]] auto view() const -> const chart_document_t& { return history.document.charts.front(); }
    [[nodiscard]] auto sound() const -> const resource_entry_t& {
        return *std::ranges::find(history.document.resources, stem().sound, &resource_entry_t::id);
    }
    [[nodiscard]] auto stem() const -> const bgm_event_t& { return view().measures.front().bgm_events.front(); }
    [[nodiscard]] auto place(std::uint64_t row, bool restart = true) -> placed_sound_pieces_t {
        const auto index = measure_index_t::from(view());
        return insert_bmson_cut_stem(history, view().id, view().sound_channels.front().id, *index->position_at(row), restart);
    }
};
} // namespace

TEST_CASE("A stem with cuts of its own comes down cut", "[unit][bmson][sound-pieces]") {
    stem_project_t project;
    const auto uncut = project.place(1'920);
    INFO((uncut.command.diagnostics.empty() ? "applied" : uncut.command.diagnostics.front().message));
    REQUIRE(uncut.command.applied);
    check(uncut.events.size() == 1);
    REQUIRE(undo_document_command(project.history));

    REQUIRE(apply_sound_cuts(project.history, {.sound = project.sound().id, .cut_frames = {beat, 3 * beat}}).applied);
    const auto undo_depth = project.history.undo.size();
    const auto placed = project.place(1'920);
    REQUIRE(placed.command.applied);
    check(rows_of(project.view(), placed.events) == rows_t{1'920, 2'160, 2'640});
    check(project.history.undo.size() == undo_depth + 1);

    // A point that continues the stem is one cut, and a start before another keeps to its own stretch.
    const auto continued = project.place(480, false);
    check(continued.command.applied && continued.events.size() == 1);
    const auto shortened = project.place(1'600);
    check(rows_of(project.view(), shortened.events) == rows_t{1'600, 1'840});
}

namespace {
// The stem's sound cut on beats 1, 2 and 4, the first slice again on beat 3.
struct sliced_stem_t : stem_project_t {
    explicit sliced_stem_t(std::vector<imported_sound_event_t> events = {}, std::vector<object_id_t> replaced = {}) {
        const auto imported = apply_bulk_sound_import(history, {.chart = view().id,
            .entries = {cut("a", 0, beat, {2 * beat}), cut("b", beat, 2 * beat), cut("c", 3 * beat, 8 * beat)},
            .bgm_events = std::move(events), .replaced_events = std::move(replaced), .sliced_sound = source});
        INFO((imported.diagnostics.empty() ? "applied" : imported.diagnostics.front().message));
        REQUIRE(imported.applied);
    }
    [[nodiscard]] static auto cut(std::string name, std::uint64_t begin, std::uint64_t end, rows_t repeats = {})
        -> bulk_sound_import_entry_t {
        auto entry = slice("lead-slices", std::move(name), begin, end, std::move(repeats));
        entry.asset.part->file = "lead.wav";
        return entry;
    }
    [[nodiscard]] auto ordinary_columns() const -> std::vector<object_id_t> {
        std::vector<object_id_t> columns;
        for (const auto& lane : view().bgm_source_lanes)
            if (!lane.stem_channel) columns.push_back(lane.id);
        return columns;
    }
    [[nodiscard]] auto draw(std::uint64_t row) -> placed_sound_pieces_t {
        document_command_transaction_t transaction(history);
        return place_sound_pieces(transaction, {.chart = view().id, .sound = source,
            .position = *measure_index_t::from(view())->position_at(row), .source_lane = ordinary_columns().front()});
    }
    [[nodiscard]] auto sound_of(object_id_t event) const -> std::string {
        return std::ranges::find(history.document.resources, *view().find_bgm_event(event)->sound, &resource_entry_t::id)->name;
    }
    resource_id_t source = sound().id;
};
} // namespace

TEST_CASE("The slices of a BMSON stem play in an ordinary column", "[unit][bmson][sound-pieces]") {
    sliced_stem_t project;
    // The stem still plays, so it keeps its column and the slices get another.
    REQUIRE(project.ordinary_columns().size() == 1);
    check(project.view().bgm_source_lanes.size() == 2);

    const auto placed = project.draw(1'920);
    INFO((placed.command.diagnostics.empty() ? "applied" : placed.command.diagnostics.front().message));
    REQUIRE(placed.command.applied);
    check(rows_of(project.view(), placed.events) == rows_t{1'920, 2'160, 2'400, 2'640});
    check(rows_of(project.view(), placed.events) ==
          drawn_pieces_t::of_sound(project.history.document, project.view(), project.source, 1'920)->rows);
    check(std::ranges::all_of(placed.events, [&](auto event) {
        return project.view().find_bgm_event(event)->source_lane == project.ordinary_columns().front();
    }));
    // The repeat is the same sound in the same channel.
    check(project.view().sound_channels.size() == 4);
    check(exported_names(project.history.document) == std::vector<std::string>{"lead.wav", "a", "b", "c"});
    check(write_bmson(exported_song(project.history.document)).value.has_value());

    const auto again = project.draw(1'920);
    check(!again.command.applied && !again.command.diagnostics.empty());
    check(project.draw(2'880).command.applied && project.view().sound_channels.size() == 4);
}

TEST_CASE("The slices of a BMSON stem take its place and its column", "[unit][bmson][sound-pieces]") {
    const auto stem = stem_project_t{}.stem();
    sliced_stem_t project{{{.row = 0, .entry = 0}, {.row = 0, .entry = 0}, {.row = 240, .entry = 1}}, {stem.id}};
    check(project.ordinary_columns() == std::vector{stem.source_lane});
    check(project.view().bgm_source_lanes.size() == 1 && project.view().sound_channels.size() == 2);
    const auto& played = project.view().measures.front().bgm_events;
    REQUIRE(played.size() == 2);
    check(project.sound_of(played.front().id) == "a" && project.sound_of(played.back().id) == "b");

    // Draw puts down the slices now, until the sound is cut as a stem again.
    const auto resource = [&]() -> const resource_entry_t& {
        return *std::ranges::find(project.history.document.resources, project.source, &resource_entry_t::id);
    };
    check(resource().sound_kind == sound_kind_t::keysound);
    REQUIRE(save_bmson_stem_cuts(project.history, project.view().id, project.source, {beat}).applied);
    check(resource().sound_kind == sound_kind_t::stem && project.view().bgm_source_lanes.size() == 2);
    const auto channel = project.view().sound_channels.back().id;
    const auto position = *measure_index_t::from(project.view())->position_at(960);
    const auto cut = insert_bmson_cut_stem(project.history, project.view().id, channel, position, true);
    check(cut.command.applied && rows_of(project.view(), cut.events) == rows_t{960, 1'200});
}

TEST_CASE("Exported BMSON leaves out the channel of a local stem", "[unit][bmson][sound-export]") {
    stem_project_t project;
    check(exported_names(project.history.document) == std::vector{project.sound().name});
    set_exported(project.history, project.sound().id, false);
    const auto exported = exported_song(project.history.document);
    check(exported.resources.empty() && exported.charts.front().sound_channels.empty());
    const auto written = write_bmson(exported);
    REQUIRE(written.value);
    check(!written.value->contains("lead.wav"));
}

TEST_CASE("Cutting a stem in place keeps the cuts for the next time", "[unit][bmson][sound-pieces]") {
    stem_project_t project;
    const auto cut = cut_bmson_stem(project.history, project.view().id, project.stem().id, rows_t{240, 720}, {beat, 3 * beat});
    REQUIRE(cut.applied);
    check(project.sound().cut_frames == rows_t{beat, 3 * beat});
    check(count_resource_references(project.history.document).at(project.sound().id.value) == 3);
    const auto placed = project.place(1'920);
    check(rows_of(project.view(), placed.events) == rows_t{1'920, 2'160, 2'640});
    check(undo_document_command(project.history) && undo_document_command(project.history));
    check(project.sound().cut_frames.empty());
}

TEST_CASE("Cutting a sound in a shared column gives it a stem column", "[unit][bmson][sound-pieces]") {
    stem_project_t project;
    const auto channel = project.view().sound_channels.front().id;
    REQUIRE(set_bmson_channel_lane_mode(project.history, project.view().id, channel, bmson_channel_lane_mode_t::packed).applied);
    const auto undo_depth = project.history.undo.size();
    REQUIRE(cut_bmson_stem(project.history, project.view().id, project.stem().id, rows_t{240, 720}, {beat, 3 * beat}).applied);
    const auto& lanes = project.view().bgm_source_lanes;
    const auto lane = std::ranges::find(lanes, std::optional{channel}, &bgm_source_lane_t::stem_channel);
    REQUIRE(lane != lanes.end());
    check(project.sound().sound_kind == sound_kind_t::stem);
    const auto& events = project.view().measures.front().bgm_events;
    check(events.size() == 3 && std::ranges::all_of(events, [&](const auto& event) { return event.source_lane == lane->id; }));
    const auto placed = project.place(1'920);
    check(rows_of(project.view(), placed.events) == rows_t{1'920, 2'160, 2'640});
    // The cut and the column are one step.
    check(project.history.undo.size() == undo_depth + 2);
    check(undo_document_command(project.history) && undo_document_command(project.history));
    check(std::ranges::none_of(project.view().bgm_source_lanes, [](const auto& other) { return other.stem_channel.has_value(); }));
}

TEST_CASE("The cuts of one copy of a stem are used for the next", "[unit][bmson][sound-pieces]") {
    stem_project_t project;
    const auto channel = project.view().sound_channels.front().id;
    const auto keep = [&](std::optional<object_id_t> event = {}) {
        return keep_bmson_stem_cuts(project.history, project.view().id, channel, event);
    };
    const auto uncut = keep();
    check(!uncut.applied && !uncut.diagnostics.empty());
    REQUIRE(project.place(240, false).command.applied);
    REQUIRE(project.place(1'920).command.applied);
    const auto second_cut = project.place(2'640, false);
    REQUIRE(second_cut.events.size() == 1);

    REQUIRE(keep().applied);
    check(project.sound().cut_frames == rows_t{beat});
    REQUIRE(keep(second_cut.events.front()).applied);
    check(project.sound().cut_frames == rows_t{3 * beat});
    const auto placed = project.place(2'880);
    check(rows_of(project.view(), placed.events) == rows_t{2'880, 3'600});
    const auto again = keep(second_cut.events.front());
    check(!again.applied && again.diagnostics.empty());
}

TEST_CASE("Drawn slices are known before the click", "[unit][bmson][sound-pieces]") {
    stem_project_t project;
    const auto drawn_at = [&](std::uint64_t row, bool restart) {
        const auto position = *measure_index_t::from(project.view())->position_at(row);
        return drawn_pieces_t::of_stem(project.history.document, project.view().id,
                                       project.view().sound_channels.front().id, position, restart);
    };
    REQUIRE(apply_sound_cuts(project.history, {.sound = project.sound().id,
                                               .cut_frames = {beat / 2 + beat}, .start_frame = beat / 2}).applied);
    const auto continues = drawn_at(480, false);
    REQUIRE(continues);
    check(*continues == drawn_pieces_t{.rows = {480}, .continues = true});
    const auto starts = drawn_at(1'920, true);
    REQUIRE(starts);
    const auto placed = project.place(1'920);
    check(!starts->continues && starts->rows == rows_of(project.view(), placed.events));
    // No room for what comes before the stem's start, and a row that is taken.
    check(!drawn_at(60, true) && !drawn_at(0, true));
}

TEST_CASE("The start of a stem lands where the stem is placed", "[unit][bmson][sound-pieces]") {
    stem_project_t project;
    const auto stem = project.stem().id;
    const auto lead_in = beat / 2;
    REQUIRE(apply_sound_cuts(project.history, {.sound = project.sound().id, .cut_frames = {lead_in + beat}, .start_frame = lead_in}).applied);
    const auto placed = project.place(1'920);
    INFO((placed.command.diagnostics.empty() ? "applied" : placed.command.diagnostics.front().message));
    REQUIRE(placed.command.applied);
    check(rows_of(project.view(), placed.events) == rows_t{1'800, 1'920, 2'160});
    const auto undo_depth = project.history.undo.size();
    const auto too_early = project.place(60);
    check(!too_early.command.applied && !too_early.command.diagnostics.empty());
    check(project.history.undo.size() == undo_depth);
    // The stem at the chart's first row has no room for what comes before its start either.
    check(!recut_bmson_stem(project.history, project.view().id, stem, {}).command.applied);
}

TEST_CASE("Cutting a stem with a start moves it there", "[unit][bmson][sound-pieces]") {
    stem_project_t project;
    const auto first = project.stem().id;
    REQUIRE(project.place(1'920).command.applied);
    REQUIRE(delete_bmson_bgm_marker(project.history, project.view().id, first).applied);
    const auto& events = project.view().measures[2].bgm_events;
    REQUIRE(events.size() == 1);
    const auto stem = events.front().id;
    const auto sound = *events.front().sound;
    REQUIRE(apply_sound_cuts(project.history, {.sound = sound, .cut_frames = {}, .start_frame = beat}).applied);
    const auto undo_depth = project.history.undo.size();
    const auto cut = recut_bmson_stem(project.history, project.view().id, stem, {2 * beat, 4 * beat});
    INFO((cut.command.diagnostics.empty() ? "applied" : cut.command.diagnostics.front().message));
    REQUIRE(cut.command.applied);
    check(rows_of(project.view(), cut.events) == rows_t{1'680, 1'920, 2'160, 2'640});
    check(project.history.undo.size() == undo_depth + 1);
    const auto& stored = *std::ranges::find(project.history.document.resources, sound, &resource_entry_t::id);
    check(stored.start_frame == beat && stored.cut_frames == rows_t{2 * beat, 4 * beat});
}
