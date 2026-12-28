// Charts opened from .osu, .sm and .ssc files cover the whole song they name.
#include "sys/project/project_open.h"
#include "../support/temporary_directory.h"

#include <wormedit/core/bpm_editor.h>
#include <wormedit/core/chart_import.h>
#include <wormedit/core/command.h>
#include <wormedit/core/timing.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {
using namespace wormedit;

void write_text(const std::filesystem::path& path, std::string_view text) {
    std::ofstream(path, std::ios::binary) << text;
}

// A silent 8-bit mono WAV.
void write_song(const std::filesystem::path& path, std::uint32_t seconds) {
    constexpr std::uint32_t rate = 8'000;
    const auto bytes = seconds * rate;
    std::ofstream out(path, std::ios::binary);
    const auto u32 = [&](std::uint32_t value) { out.write(reinterpret_cast<const char*>(&value), 4); };
    const auto u16 = [&](std::uint16_t value) { out.write(reinterpret_cast<const char*>(&value), 2); };
    out.write("RIFF", 4); u32(36 + bytes); out.write("WAVEfmt ", 8);
    u32(16); u16(1); u16(1); u32(rate); u32(rate); u16(1); u16(8);
    out.write("data", 4); u32(bytes);
    out << std::string(bytes, '\x80');
}

// 120 BPM with one note on the first beat, so the file itself ends after one bar.
auto osu_chart(std::string_view audio, int beats_per_bar) -> std::string {
    return "osu file format v14\n\n[General]\nAudioFilename: " + std::string{audio} +
           "\nMode: 3\n\n[Metadata]\nTitle:Song\nArtist:Test\nCreator:Test\nVersion:Test\n\n"
           "[Difficulty]\nCircleSize:4\n\n[TimingPoints]\n0,500," + std::to_string(beats_per_bar) +
           ",2,0,100,1,0\n\n[HitObjects]\n64,192,0,1,0,0:0:0:0:\n";
}

constexpr std::string_view stepmania_chart =
    "#TITLE:Song;\n#MUSIC:song.wav;\n#OFFSET:0.000;\n#BPMS:0.000=120.000;\n"
    "#NOTES:\n     dance-single:\n     :\n     Easy:\n     1:\n     0,0,0,0,0:\n1000\n0000\n0000\n0000\n;\n";

auto open_chart(const std::filesystem::path& path) -> song_document_t {
    auto opened = sys::open_project_file(path);
    INFO(opened.error);
    REQUIRE(opened.document);
    REQUIRE(opened.document->charts.size() == 1);
    return std::move(*opened.document);
}

auto end_seconds(const chart_document_t& chart) -> double {
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto end = timing.value->latest_seconds();
    return static_cast<double>(end.numerator) / static_cast<double>(end.denominator);
}

auto timing_point_count(const song_document_t& song) -> std::size_t {
    const auto written = write_osu_mania(song);
    REQUIRE(written.value);
    const auto begin = written.value->find("[TimingPoints]");
    const auto end = written.value->find("[HitObjects]");
    REQUIRE(begin != std::string::npos);
    std::size_t count{};
    for (auto at = begin; at < end; ++at) count += (*written.value)[at] == ',' ? 1 : 0;
    return count / 7;
}
}  // namespace

TEST_CASE("Opening a chart file adds measures through the end of its song",
          "[sys][project-open][audio-extent]") {
    struct chart_file_t { std::string_view name; std::string text; };
    const auto file = GENERATE(chart_file_t{"song.osu", osu_chart("song.wav", 4)},
                               chart_file_t{"song.sm", std::string{stepmania_chart}});
    const auto folder = test::temporary_directory_t::from();
    REQUIRE(folder);
    write_song(folder->path() / "song.wav", 9);
    write_text(folder->path() / file.name, file.text);

    const auto song = open_chart(folder->path() / file.name);
    CHECK(song.charts.front().measures.size() == 5);
    CHECK(end_seconds(song.charts.front()) == 10.0);
    // The canvas past the song's end was only there while its length was unknown.
    CHECK(document_history_t::from(song).document.charts.front().virtual_tail_measures == 0);
}

TEST_CASE("Measures added for an osu song keep its meter and write no timing point",
          "[sys][project-open][audio-extent][osu-mania]") {
    const auto folder = test::temporary_directory_t::from();
    REQUIRE(folder);
    write_song(folder->path() / "song.wav", 9);
    write_text(folder->path() / "waltz.osu", osu_chart("song.wav", 3));

    const auto song = open_chart(folder->path() / "waltz.osu");
    const auto& measures = song.charts.front().measures;
    CHECK(measures.size() == 6);
    CHECK(measures.back().definition == measures.front().definition);
    CHECK(timing_point_count(song) == 1);
}

TEST_CASE("A chart file whose song is missing or unreadable opens as written",
          "[sys][project-open][audio-extent]") {
    const auto unreadable = GENERATE(false, true);
    const auto folder = test::temporary_directory_t::from();
    REQUIRE(folder);
    if (unreadable) write_text(folder->path() / "song.wav", "not audio");
    write_text(folder->path() / "song.osu", osu_chart("song.wav", 4));

    const auto song = open_chart(folder->path() / "song.osu");
    CHECK(song.charts.front().measures.size() == 1);
    CHECK_FALSE(song.audio_assets.front().stream.frame_count);
}

TEST_CASE("A faster BPM on an opened osu chart still reaches the end of the song",
          "[sys][project-open][audio-extent][bpm-editor]") {
    const auto folder = test::temporary_directory_t::from();
    REQUIRE(folder);
    write_song(folder->path() / "song.wav", 9);
    write_text(folder->path() / "song.osu", osu_chart("song.wav", 4));
    auto history = document_history_t::from(open_chart(folder->path() / "song.osu"));
    const auto& chart = history.document.charts.front();
    REQUIRE(apply_bpm_edit(history, update_edit_t<bpm_edit_value_t>{
        .chart = chart.id, .id = chart.bpms.front().id,
        .value = bpm_edit_value_t::from({chart.measures.front().id, 0}, timing_bpm_value_t{{240, 1}})}));
    CHECK(end_seconds(history.document.charts.front()) == 9.0);
}

TEST_CASE("A chart imported into a project reaches the end of the project's song",
          "[sys][chart-import][audio-extent]") {
    const auto folder = test::temporary_directory_t::from();
    REQUIRE(folder);
    write_song(folder->path() / "song.wav", 9);
    write_text(folder->path() / "song.osu", osu_chart("song.wav", 4));
    write_text(folder->path() / "silent.osu", osu_chart("missing.wav", 4));
    auto history = document_history_t::from(open_chart(folder->path() / "song.osu"));
    const auto source = open_chart(folder->path() / "silent.osu");
    const std::array selected{source.charts.front().id};

    REQUIRE(apply_chart_import(history, source, {folder->path(), folder->path()}, selected).command.applied);
    REQUIRE(history.document.charts.size() == 2);
    CHECK(end_seconds(history.document.charts.back()) == 10.0);
    CHECK(history.undo.size() == 1);
}
