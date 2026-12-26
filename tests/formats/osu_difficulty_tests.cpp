#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/chart_editor.h>
#include <wormedit/core/metadata_editor.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/osu_mania.h>
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <source_location>

using namespace wormedit;
namespace {
void check(bool condition, std::source_location where = std::source_location::current()) {
    INFO(where.file_name() << ':' << where.line());
    CHECK(condition);
}

void require(bool condition, std::source_location where = std::source_location::current()) {
    INFO(where.file_name() << ':' << where.line());
    REQUIRE(condition);
}

auto read_song(std::string_view difficulty) -> song_document_t {
    const auto source = "osu file format v14\n\n[General]\nAudioFilename: a.ogg\nMode: 3\n\n[Metadata]\nVersion:Hard\n\n"
        "[Difficulty]\n" + std::string{difficulty} + "CircleSize:4\n\n[TimingPoints]\n0,500,4,2,0,80,1,0\n\n"
        "[HitObjects]\n64,192,1000,1,0,0:0:0:0:\n";
    const auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span{source}));
    require(parsed.value.has_value());
    return *parsed.value;
}

// The values of every line the exported difficulty has for a key, joined with '|'.
auto exported(const song_document_t& song, chart_id_t chart, std::string_view key) -> std::string {
    auto one = song;
    one.charts = {*song.read_chart(chart)};
    one.prepared_bms_programs.clear();
    one.output_groups.clear();
    const auto written = write_osu_mania(one);
    require(written.value.has_value());
    std::string result;
    const auto prefix = "\n" + std::string{key} + ":";
    for (auto at = written.value->find(prefix); at != std::string::npos; at = written.value->find(prefix, at + 1)) {
        const auto begin = at + prefix.size();
        result += (result.empty() ? "" : "|") + written.value->substr(begin, written.value->find('\n', begin) - begin);
    }
    return result;
}
auto exported_hp_od(const song_document_t& song, chart_id_t chart) -> std::string {
    return exported(song, chart, "HPDrainRate") + ' ' + exported(song, chart, "OverallDifficulty");
}

// Creates an osu! target for the difficulty, as saving the target's form does.
auto save(document_history_t& history, chart_id_t chart, osu_difficulty_t value) -> document_command_result_t {
    const std::array edits{osu_difficulty_edit_t{.chart = chart, .value = std::move(value)}};
    const auto name = "osu" + std::to_string(history.document.output_groups.size());
    return apply_set_output_group_command(history, {}, {.name = name, .family = format_family_t::osu_mania,
        .charts = {chart}, .relative_output_path = "exports/" + name}, edits);
}
} // namespace

TEST_CASE("Saving an osu! target sets HP and OD in one Undo step", "[unit][format][osu-mania][osu-difficulty]") {
    auto song = read_song("");
    const auto chart = song.charts.front().id;
    auto history = document_history_t::from(std::move(song));
    check(exported_hp_od(history.document, chart) == " ");
    require(save(history, chart, {.hp_drain = "7.5", .overall_difficulty = "8"}).applied);
    check(exported_hp_od(history.document, chart) == "7.5 8");
    check(history.document.output_groups.size() == 1);
    require(undo_document_command(history));
    check(exported_hp_od(history.document, chart) == " ");
    check(history.document.output_groups.empty());
}

TEST_CASE("An osu! value that the game cannot read changes nothing", "[unit][format][osu-mania][osu-difficulty]") {
    auto song = read_song("HPDrainRate:6\nOverallDifficulty:7\n");
    const auto chart = song.charts.front().id;
    auto history = document_history_t::from(std::move(song));
    for (const auto* value : {"11", "8,5", "-1", "hard"}) {
        const auto result = save(history, chart, {.hp_drain = "3", .overall_difficulty = value});
        check(!result.applied && !result.diagnostics.empty());
    }
    check(exported_hp_od(history.document, chart) == "6 7");
    check(history.document.output_groups.empty());
}

TEST_CASE("Difficulties copied from one osu! file keep their own HP and OD",
          "[unit][format][osu-mania][osu-difficulty]") {
    auto song = read_song("HPDrainRate:6\nOverallDifficulty:7\n");
    const auto hard = song.charts.front().id;
    auto history = document_history_t::from(std::move(song));
    const auto copied = apply_duplicate_chart_command(history, hard);
    require(static_cast<bool>(copied));
    const auto easy = history.document.charts.back().id;
    require(easy != hard);
    require(save(history, easy, {.hp_drain = "3", .overall_difficulty = "4"}).applied);
    check(exported_hp_od(history.document, hard) == "6 7");
    check(exported_hp_od(history.document, easy) == "3 4");
    require(save(history, hard, {.hp_drain = "9", .overall_difficulty = "7"}).applied);
    check(exported_hp_od(history.document, hard) == "9 7");
    check(exported_hp_od(history.document, easy) == "3 4");

    const auto text = write_native_project(history.document);
    require(text.value.has_value());
    const auto reopened = parse_native_project(*text.value);
    require(reopened.value.has_value());
    check(exported_hp_od(*reopened.value, hard) == "9 7");
    check(exported_hp_od(*reopened.value, easy) == "3 4");
}

TEST_CASE("Clearing an osu! value returns the difficulty to osu!'s default",
          "[unit][format][osu-mania][osu-difficulty]") {
    auto song = read_song("HPDrainRate:6\nOverallDifficulty:7\n");
    const auto chart = song.charts.front().id;
    SECTION("the file's own value goes away") {
        auto history = document_history_t::from(std::move(song));
        require(save(history, chart, {.overall_difficulty = "7"}).applied);
        check(exported_hp_od(history.document, chart) == " 7");
    }
    SECTION("a value the whole song has is replaced by the default") {
        song.charts.front().metadata.format_groups.clear();
        auto history = document_history_t::from(std::move(song));
        require(save(history, chart, {.overall_difficulty = "7"}).applied);
        check(exported_hp_od(history.document, chart) == "5 7");
    }
}

TEST_CASE("A song-wide HP leaves a difficulty's own one alone", "[unit][format][osu-mania][osu-difficulty]") {
    auto song = read_song("HPDrainRate:6\n");
    const auto hard = song.charts.front().id;
    auto history = document_history_t::from(std::move(song));
    require(static_cast<bool>(apply_duplicate_chart_command(history, hard)));
    const auto easy = history.document.charts.back().id;
    require(save(history, easy, {.hp_drain = "3"}).applied);
    const auto& fields = history.document.metadata.format_groups.front().ordered_fields;
    const auto index = std::ranges::find(fields, "Difficulty.HPDrainRate", &std::pair<std::string, std::string>::first);
    require(index != fields.end());
    require(apply_metadata_edit(history, edit_format_metadata_field_action_t{
        .target = {.family = format_family_t::osu_mania}, .index = static_cast<std::size_t>(index - fields.begin()),
        .name = "Difficulty.HPDrainRate", .value = "8", .mode = format_metadata_field_mode_t::replace}).applied);
    check(exported(history.document, hard, "HPDrainRate") == "8");
    check(exported(history.document, easy, "HPDrainRate") == "3");
}

TEST_CASE("A BMS difficulty keeps the HP and OD of its osu! export", "[unit][format][bms][osu-difficulty]") {
    auto song = read_song("HPDrainRate:6\nOverallDifficulty:7\n");
    auto& chart = song.charts.front();
    const auto id = chart.id;
    chart.source_family = format_family_t::bms;
    const auto owner = bms_program_document_t::from_native_chart(chart, song, object_id_t{1000});
    require(owner.value.has_value());
    song.prepared_bms_programs.push_back(*owner.value);
    song.charts.clear();
    auto history = document_history_t::from(std::move(song));
    check(osu_difficulty_t::from(history.document, *history.document.read_chart(id)) ==
          osu_difficulty_t{.hp_drain = "6", .overall_difficulty = "7"});
    require(save(history, id, {.hp_drain = "8.2", .overall_difficulty = "9"}).applied);
    const auto text = write_native_project(history.document);
    require(text.value.has_value());
    const auto reopened = parse_native_project(*text.value);
    require(reopened.value.has_value());
    check(exported_hp_od(*reopened.value, id) == "8.2 9");
    require(undo_document_command(history));
    check(exported_hp_od(history.document, id) == "6 7");
}
