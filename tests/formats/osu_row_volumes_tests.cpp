#include <wormedit/core/hitsound_editor.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/osu_mania.h>
#include <catch2/catch_test_macros.hpp>
#include <map>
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

// Four notes at one second, one of them with a finish, and a lone note later. The timing point is at 80%.
auto read_chord() -> song_document_t {
    constexpr std::string_view source =
        "osu file format v14\n\n[General]\nAudioFilename: a.ogg\nMode: 3\n\n[Difficulty]\nCircleSize:4\n\n"
        "[TimingPoints]\n0,500,4,2,0,80,1,0\n\n[HitObjects]\n"
        "64,192,1000,1,0,0:0:0:0:\n192,192,1000,1,0,0:0:0:0:\n320,192,1000,1,0,0:0:0:40:\n"
        "448,192,1000,1,4,0:0:0:0:\n64,192,2000,1,0,0:0:0:0:\n";
    const auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span{source}));
    REQUIRE(parsed.value);
    return *parsed.value;
}

// The volume field each exported note has, by its x and time. Empty when all of its sample fields are inherited.
auto exported_volumes(const song_document_t& song) -> std::map<std::string, std::string> {
    const auto written = write_osu_mania(song);
    REQUIRE(written.value);
    std::map<std::string, std::string> result;
    auto lines = written.value->substr(written.value->find("[HitObjects]\n") + 13);
    while (!lines.empty()) {
        const auto line = lines.substr(0, lines.find('\n'));
        lines.erase(0, line.size() + 1);
        const auto sample = line.substr(line.rfind(',') + 1);
        auto field = sample;
        for (int skipped = 0; skipped < 3; ++skipped) field.erase(0, field.find(':') + 1);
        result.emplace(line.substr(0, line.find(",1,")), field.substr(0, field.find(':')));
    }
    return result;
}
} // namespace

TEST_CASE("Normalized hitsounds make a chord as loud as one note", "[unit][format][osu-mania][hitsound]") {
    auto song = read_chord();
    const auto as_written = exported_volumes(song);
    check(as_written.at("64,192,1000").empty());
    check(as_written.at("320,192,1000") == "40");
    song.charts.front().normalize_hitsound_volume = true;
    const auto shared = exported_volumes(song);
    // 80% inherited over three notes, and the third one's own 40% over the same three.
    check(shared.at("64,192,1000") == "27");
    check(shared.at("192,192,1000") == "27");
    check(shared.at("320,192,1000") == "13");
    // The finish is the only one on its row and a lone note has nothing to share.
    check(shared.at("448,192,1000").empty());
    check(shared.at("64,192,2000").empty());
}

TEST_CASE("Only notes that play the same hitsound share its volume", "[unit][format][hitsound]") {
    chart_document_t chart{.id = chart_id_t{1}, .measures = {{.id = measure_id_t{2}}}};
    chart.normalize_hitsound_volume = true;
    auto& notes = chart.measures.front().notes;
    const auto add = [&](std::uint64_t id, osu_hitsample_t sample) -> note_t& {
        return notes.edit().emplace_back(note_t{.id = object_id_t{id}, .position = {measure_id_t{2}, 0},
            .lane = lane_id_t{id}, .osu_hitsample = std::move(sample)});
    };
    const auto shares = [&] { return osu_row_volumes_t::from(chart).shares; };
    add(10, {.volume = 1});
    SECTION("a set chosen by hand is the set it inherits") {
        add(11, {.normal_set = osu_sample_set_t::normal, .volume = 100});
        check(shares().at(11) == osu_row_volumes_t::share_t{.volume = 50, .note_count = 2});
        // Volume zero would mean "inherit".
        check(shares().at(10).volume == 1);
    }
    SECTION("an addition set without additions is not heard") {
        add(11, {.addition_set = osu_sample_set_t::drum});
        check(shares().size() == 2);
    }
    SECTION("another set, index, file or sound is another hitsound") {
        add(11, {.normal_set = osu_sample_set_t::drum});
        add(12, {.custom_index = 4});
        add(13, {.filename = "kick.wav"});
        add(14, {}).sound = resource_id_t{9};
        check(shares().empty());
    }
    SECTION("a mine plays nothing") {
        add(11, {}).kind = note_kind_t::mine;
        check(shares().empty());
    }
    SECTION("off") {
        add(11, {});
        chart.normalize_hitsound_volume = false;
        check(shares().empty());
    }
}

TEST_CASE("Normalizing hitsound volume is one Undo step and is saved with the project", "[unit][hitsound][native-project]") {
    auto history = document_history_t::from(read_chord());
    const auto chart = history.document.charts.front().id;
    const auto plain = write_native_project(history.document);
    require(plain.value.has_value());
    check(!plain.value->contains("normalize_hitsound_volume"));
    require(apply_hitsound_volume_normalization(history, chart, true).applied);
    const auto saved = write_native_project(history.document);
    require(saved.value.has_value());
    const auto reopened = parse_native_project(*saved.value);
    require(reopened.value.has_value());
    check(reopened.value->charts.front().normalize_hitsound_volume);
    require(undo_document_command(history));
    check(!history.document.charts.front().normalize_hitsound_volume);
    check(!apply_hitsound_volume_normalization(history, chart_id_t{999}, true).applied);
}
