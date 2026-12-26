#include <wormedit/core/bms_program_edit.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/conversion.h>
#include <wormedit/formats/osu_mania.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <span>

using namespace wormedit;
namespace {
// A chart with everything that only helps while editing: a locked anchor, a bookmark and a section.
auto marked_song() -> song_document_t {
    constexpr std::string_view source =
        "osu file format v14\n\n[General]\nAudioFilename: a.ogg\nMode: 3\n\n[Metadata]\nTitle:Marked\nVersion:Hard\n\n"
        "[Difficulty]\nCircleSize:7\n\n[TimingPoints]\n0,500,4,2,0,80,1,0\n\n[HitObjects]\n"
        "36,192,1000,1,0,0:0:0:0:\n109,192,2000,1,0,0:0:0:0:\n";
    const auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span{source}));
    REQUIRE(parsed.value);
    auto song = *parsed.value;
    song.resources.clear();
    auto& chart = song.charts.front();
    const auto begin = chart.measures.front().notes.front().position;
    const local_position_t end{begin.measure, begin.row + 1};
    // Not every format has these, or notes without a sound.
    chart.scrolls.clear();
    chart.kiai.clear();
    for (auto& measure : chart.measures) measure.notes.clear();
    chart.timing_anchors = {{.id = object_id_t{9001}, .position = begin, .source_sample_frame = 44100, .locked = true}};
    chart.bookmarks = {{.id = object_id_t{9002}, .label = "Drop", .position = begin}};
    chart.sections = {{.id = object_id_t{9003}, .label = "Chorus", .beat_span = position_span_t{begin, end}}};
    return song;
}

void check_exports(const song_document_t& song, format_family_t target) {
    const auto converted = convert_document(song, {.target = target,
        .stepmania = target == format_family_t::stepmania ? std::optional{stepmania_export_policy_t{}} : std::nullopt,
        .loss_policy = loss_policy_t::warn});
    for (const auto& diagnostic : converted.diagnostics) UNSCOPED_INFO(diagnostic.message);
    CHECK(std::ranges::none_of(converted.diagnostics, [](const auto& diagnostic) {
        return diagnostic.severity == diagnostic_severity_t::error;
    }));
    const auto says = [&](std::string_view word) {
        return std::ranges::any_of(converted.diagnostics, [&](const auto& diagnostic) {
            return diagnostic.message.find(word) != std::string::npos;
        });
    };
    // Names the author wrote are reported missing; an anchor is not content.
    CHECK(says("sections"));
    CHECK_FALSE(says("anchor"));
}
} // namespace

TEST_CASE("Anchors, bookmarks and sections never stop an export", "[unit][format][conversion][editor-markers]") {
    auto song = marked_song();
    check_exports(song, GENERATE(format_family_t::osu_mania, format_family_t::stepmania, format_family_t::bms,
                                 format_family_t::bmson));
}

TEST_CASE("A BMS difficulty with editing markers can be exported", "[unit][format][bms][conversion][editor-markers]") {
    auto song = marked_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    const auto owner = bms_program_document_t::from_native_chart(chart, song, object_id_t{10'000});
    REQUIRE(owner.value);
    song.prepared_bms_programs.push_back(*owner.value);
    song.charts.clear();
    check_exports(song, GENERATE(format_family_t::osu_mania, format_family_t::bms));
}
