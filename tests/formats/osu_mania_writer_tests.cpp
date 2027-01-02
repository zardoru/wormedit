#include "osu_mania_test_fixture.h"

#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::osu_mania_test;

TEST_CASE("osu!mania writer round-trips metadata, timing, holds, bookmarks and assets",
          "[unit][format][osu-mania][writer]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
AudioFilename: music.ogg
Mode:3
PreviewTime:12500
[Editor]
Bookmarks:-1000,2500
[Metadata]
Title:Writer roundtrip
Artist:Wormedit
Creator:Codec tests
Version:Layered fixture
Tags:one two-three
BeatmapID:57
[Difficulty]
CircleSize:4
OverallDifficulty:8
[Events]
0,2000,"background one.jpg",0,0
Video,3000,"preview.mp4",0,0
Sample,2300,0,"clap.wav",100
[TimingPoints]
0,500,3,2,1,70,1,1
1000,-50,4,3,2,80,0,9
1500,400,3,2,1,70,1,0
[HitObjects]
64,192,0,1,2,0:0:0:0:tap custom.wav
384,192,1000,128,0,4500:0:0:0:0:hold.wav
512,192,2500,1,0,
)osu";
    auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    auto& imported_chart = imported.value->charts.front();
    const auto hold_resource = std::ranges::find_if(
        imported.value->resources, [](const auto& item) { return item.name == "hold.wav"; });
    REQUIRE(hold_resource != imported.value->resources.end());
    const auto hold_asset = std::ranges::find(imported.value->audio_assets, hold_resource->asset,
                                              &wormedit::audio_asset_t::id);
    REQUIRE(hold_asset != imported.value->audio_assets.end());
    const auto hold_note = std::ranges::find_if(imported_chart.measures, [](const auto& measure) {
        return std::ranges::any_of(measure.notes, [](const auto& note) {
            return note.kind == wormedit::note_kind_t::hold;
        });
    });
    REQUIRE(hold_note != imported_chart.measures.end());
    const auto projected_note = std::ranges::find_if(hold_note->notes, [](const auto& note) {
        return note.kind == wormedit::note_kind_t::hold;
    });
    REQUIRE(projected_note != hold_note->notes.end());
    imported_chart.sound_channels.push_back(
        {.id = wormedit::object_id_t{900'000},
         .name = "hold.wav",
         .source_clip = {.id = wormedit::clip_id_t{900'001}, .source = hold_asset->id},
         .events = {{.id = wormedit::object_id_t{900'002},
                     .position = projected_note->position,
                     .end = projected_note->end,
                     .lane = projected_note->lane,
                     .playable = true},
                    {.id = wormedit::object_id_t{900'003},
                     .position = projected_note->position,
                     .lane = wormedit::lane_id_t{},
                     .playable = false}}});
    const auto written = write_inline(*imported.value);
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(written.value->find("Title:Writer roundtrip") != std::string::npos);
    CHECK(written.value->find("Artist:Wormedit") != std::string::npos);
    CHECK(written.value->find("Creator:Codec tests") != std::string::npos);
    CHECK(written.value->find("Version:Layered fixture") != std::string::npos);
    CHECK(written.value->find("Tags:one two-three") != std::string::npos);
    CHECK(written.value->find("BeatmapID:57") != std::string::npos);
    CHECK(written.value->find("Bookmarks: -1000,2500") != std::string::npos);
    CHECK(written.value->find("PreviewTime:12500") != std::string::npos);
    CHECK(written.value->find(",3,2,1,70,1,1") != std::string::npos);
    CHECK(written.value->find("4500:0:0:0:0:hold.wav") != std::string::npos);
    CHECK(written.value->find("Sample,1000,1,\"hold.wav\",100") != std::string::npos);
    CHECK(written.value->find(",0:0:0:0:tap custom.wav\n") != std::string::npos);
    CHECK(written.value->find("0,2000,\"background one.jpg\",0,0") != std::string::npos);

    const auto reimported = parse_inline(*written.value);
    REQUIRE(reimported.value.has_value());
    CHECK(reimported.ok());
    const auto& song = *reimported.value;
    const auto& chart = song.charts.front();
    CHECK(song.metadata.title == "Writer roundtrip");
    CHECK(song.metadata.artist == "Wormedit");
    CHECK(song.metadata.ordered_search_tags == std::vector<std::string>{"one", "two-three"});
    REQUIRE(chart.bookmarks.size() == 2);
    CHECK(chart.bookmarks[0].audio_milliseconds == -1000);
    CHECK(chart.bookmarks[1].audio_milliseconds == 2500);
    REQUIRE(chart.bpms.size() >= 2);
    REQUIRE(chart.scrolls.size() == 2);
    CHECK((chart.scrolls.front().multiplier == wormedit::signed_rational_t{2, 1}));
    CHECK(std::ranges::any_of(chart.kiai, [](const auto& event) {
        return event.enabled && (event.retained_effect_bits & 1U) != 0;
    }));
    CHECK(std::ranges::any_of(chart.measures, [](const auto& measure) {
        return std::ranges::any_of(measure.notes, [](const auto& note) {
            return note.kind == wormedit::note_kind_t::hold && note.end.has_value();
        });
    }));
    std::size_t bgm_event_count{};
    for (const auto& measure : chart.measures)
        bgm_event_count += measure.bgm_events.size();
    CHECK(bgm_event_count == 2);
    CHECK(std::ranges::any_of(chart.bga_events, [](const auto& event) {
        return event.kind == wormedit::visual_event_kind_t::background;
    }));
    CHECK(std::ranges::any_of(chart.bga_events, [](const auto& event) {
        return event.kind == wormedit::visual_event_kind_t::video;
    }));
    CHECK(std::ranges::any_of(
        song.resources, [](const auto& resource) { return resource.name == "tap custom.wav"; }));
    CHECK(std::ranges::any_of(song.resources,
                              [](const auto& resource) { return resource.name == "hold.wav"; }));
    CHECK(std::ranges::any_of(song.resources,
                              [](const auto& resource) { return resource.name == "clap.wav"; }));

    const auto count_notes = [](const wormedit::chart_document_t& value) {
        std::size_t count{};
        for (const auto& measure : value.measures)
            count += measure.notes.size();
        return count;
    };
    CHECK(count_notes(imported.value->charts.front()) == 3);
    CHECK(count_notes(chart) == 3);
    CHECK(note_source_times(chart) == note_source_times(imported.value->charts.front()));
}

TEST_CASE("osu!mania writer uses nearest integer milliseconds with ties away from zero",
          "[unit][format][osu-mania][writer][timing]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:1
[TimingPoints]
0,500,4,0,0,100,1,0
[HitObjects]
256,192,0,1,0,
)osu";
    auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    auto song = *imported.value;
    auto& chart = song.charts.front();
    chart.source_family = wormedit::format_family_t::native_project;
    chart.metadata.format_groups.clear();
    song.metadata.format_groups.clear();
    chart.divisions_per_standard_measure = 4000;
    auto& note = chart.measures.front().notes.front();
    note.id = wormedit::object_id_t{999};
    note.position.row = 1; // 0.5 ms at 120 BPM and 4000 rows per measure
    chart.bpms.front().beats_per_minute = {120, 1};

    const auto positive_tie = write_inline(song);
    REQUIRE(positive_tie.value.has_value());
    CHECK(positive_tie.value->find(",1,1,0,") != std::string::npos);
    CHECK(std::ranges::any_of(positive_tie.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code ==
               wormedit::osu_mania_write_diagnostic_code_t::timestamp_quantization;
    }));

    chart.beat_zero_audio_offset_seconds = {-1, 1000};
    const auto negative_tie = write_inline(song);
    REQUIRE(negative_tie.value.has_value());
    CHECK(negative_tie.value->find(",-1,1,0,") != std::string::npos);
}

TEST_CASE("osu!mania writer diagnoses layer loss and rejects unsupported chart state",
          "[unit][format][osu-mania][writer][negative]") {
    const auto imported = parse_inline(rewiring_source);
    REQUIRE(imported.value.has_value());
    auto layered = *imported.value;
    auto& chart = layered.charts.front();
    chart.semantic_layers.push_back({.id = wormedit::layer_id_t{1}, .name = "accent"});
    auto& note = chart.measures.front().notes.front();
    note.semantic_layers.push_back(wormedit::layer_id_t{1});
    const auto flattened = write_inline(layered);
    std::string diagnostic_messages;
    for (const auto& diagnostic : flattened.diagnostics)
        diagnostic_messages += diagnostic.message + "\n";
    INFO(diagnostic_messages);
    REQUIRE(flattened.value.has_value());
    CHECK(std::ranges::any_of(flattened.diagnostics, [](const auto& diagnostic) {
        return diagnostic.severity == wormedit::diagnostic_severity_t::warning &&
               diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::lossy_transform;
    }));

    auto unsupported = *imported.value;
    unsupported.charts.front().measures.front().notes.front().kind = wormedit::note_kind_t::mine;
    const auto rejected = write_inline(unsupported);
    CHECK_FALSE(rejected.value.has_value());
    CHECK(!rejected.ok());
    CHECK(std::ranges::any_of(rejected.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::unsupported_feature;
    }));

    auto bounded = write_inline(*imported.value, {.max_output_bytes = 32});
    CHECK_FALSE(bounded.value.has_value());
    CHECK(std::ranges::any_of(bounded.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::output_limit;
    }));
}

TEST_CASE("osu!mania writer validates the full multi-chart song and selected output",
          "[unit][format][osu-mania][writer]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:1
[TimingPoints]
0,500,4,0,0,100,1,0
[HitObjects]
256,192,0,1,0,
)osu";
    auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    auto song = *imported.value;
    const auto selected = song.charts.front().id;
    song.charts.push_back({
        .id = wormedit::chart_id_t{90'000},
        .metadata = {.name = "Second"},
        .measures = {{.id = wormedit::measure_id_t{90'001}}},
        .lane_layouts = {{.id = wormedit::object_id_t{90'002},
                          .position = {wormedit::measure_id_t{90'001}, 0},
                          .layout = {.profile_id = "osu-mania-1k",
                                     .display_name = "1K",
                                     .lanes = {{.id = wormedit::lane_id_t{90'003},
                                                .name = "Key 1"}}}}},
        .bpms = {{.id = wormedit::object_id_t{90'004},
                  .position = {wormedit::measure_id_t{90'001}, 0},
                  .beats_per_minute = {120, 1}}},
    });
    song.output_groups.push_back({.name = "Both",
                                  .family = wormedit::format_family_t::osu_mania,
                                  .charts = {selected, wormedit::chart_id_t{90'000}},
                                  .relative_output_path = "charts"});
    REQUIRE(validate_document(song).empty());
    const auto written = write_inline(song, {.chart = selected});
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
}

TEST_CASE("osu!mania writer retains distinct song and difficulty format fields",
          "[unit][format][osu-mania][writer][metadata]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:1
[TimingPoints]
0,500,4,0,0,100,1,0
[HitObjects]
256,192,0,1,0,
)osu";
    auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    auto& song_group = imported.value->metadata.format_groups.front();
    auto& chart_group = imported.value->charts.front().metadata.format_groups.front();
    song_group.ordered_fields.emplace_back("General.SongOnly", "song-value");
    song_group.ordered_fields.emplace_back("Metadata.TitleUnicode", "曲名");
    chart_group.ordered_fields.emplace_back("Difficulty.ChartOnly", "chart-value");
    chart_group.ordered_fields.emplace_back("Metadata.ArtistUnicode", "作曲者");

    const auto written = write_inline(*imported.value);
    REQUIRE(written.value.has_value());
    CHECK(written.value->find("SongOnly:song-value") != std::string::npos);
    CHECK(written.value->find("ChartOnly:chart-value") != std::string::npos);
    CHECK(written.value->find("TitleUnicode:曲名") != std::string::npos);
    CHECK(written.value->find("ArtistUnicode:作曲者") != std::string::npos);

    auto conflicting = *imported.value;
    conflicting.charts.front().metadata.format_groups.front().ordered_fields.front().second = "4";
    const auto rejected = write_inline(conflicting);
    CHECK_FALSE(rejected.value.has_value());
    CHECK(std::ranges::any_of(rejected.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::invalid_metadata;
    }));
}

TEST_CASE("osu!mania round-trips the standard metadata inventory",
          "[unit][format][osu-mania][writer][metadata]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
AudioFilename:music.ogg
AudioLeadIn:1500
AudioHash:legacy-hash
PreviewTime:12500
Countdown:1
SampleSet:Soft
StackLeniency:0.7
Mode:3
LetterboxInBreaks:1
StoryFireInFront:0
UseSkinSprites:1
AlwaysShowPlayfield:0
OverlayPosition:Below
SkinPreference:metadata-test
EpilepsyWarning:1
CountdownOffset:2
SpecialStyle:1
WidescreenStoryboard:1
SamplesMatchPlaybackRate:1
[Editor]
Bookmarks:-1000,2500
DistanceSpacing:1.25
BeatDivisor:6
GridSize:8
TimelineZoom:2.5
[Metadata]
Title:Roman title
TitleUnicode:Unicode title
Artist:Roman artist
ArtistUnicode:Unicode artist
Creator:Mapper
Version:Challenge
Source:Original work
Tags:alpha beta
BeatmapID:123
BeatmapSetID:456
[Difficulty]
HPDrainRate:5
CircleSize:7
OverallDifficulty:8
ApproachRate:9
SliderMultiplier:1.4
SliderTickRate:1
[Colours]
Combo1:255,0,0
SliderTrackOverride:1,2,3
SliderBorder:4,5,6
[TimingPoints]
0,500,4,1,0,100,1,0
[HitObjects]
36,192,0,1,0,
)osu";
    const auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    CHECK(imported.ok());

    const auto written = write_inline(*imported.value);
    REQUIRE(written.value.has_value());
    CHECK(written.ok());

    constexpr std::array expected_lines{
        "AudioFilename: music.ogg",
        "AudioLeadIn:1500",
        "AudioHash:legacy-hash",
        "PreviewTime:12500",
        "Countdown:1",
        "SampleSet:Soft",
        "StackLeniency:0.7",
        "LetterboxInBreaks:1",
        "StoryFireInFront:0",
        "UseSkinSprites:1",
        "AlwaysShowPlayfield:0",
        "OverlayPosition:Below",
        "SkinPreference:metadata-test",
        "EpilepsyWarning:1",
        "CountdownOffset:2",
        "SpecialStyle:1",
        "WidescreenStoryboard:1",
        "SamplesMatchPlaybackRate:1",
        "Bookmarks: -1000,2500",
        "DistanceSpacing:1.25",
        "BeatDivisor:6",
        "GridSize:8",
        "TimelineZoom:2.5",
        "Title:Roman title",
        "TitleUnicode:Unicode title",
        "Artist:Roman artist",
        "ArtistUnicode:Unicode artist",
        "Creator:Mapper",
        "Version:Challenge",
        "Source:Original work",
        "Tags:alpha beta",
        "BeatmapID:123",
        "BeatmapSetID:456",
        "HPDrainRate:5",
        "CircleSize:7",
        "OverallDifficulty:8",
        "ApproachRate:9",
        "SliderMultiplier:1.4",
        "SliderTickRate:1",
        "Combo1:255,0,0",
        "SliderTrackOverride:1,2,3",
        "SliderBorder:4,5,6",
    };
    for (const auto line : expected_lines) {
        CAPTURE(line);
        CHECK(written.value->find(line) != std::string::npos);
    }

    const auto reimported = parse_inline(*written.value);
    REQUIRE(reimported.value.has_value());
    CHECK(reimported.ok());
    const auto& fields = reimported.value->metadata.format_groups.front().ordered_fields;
    const auto has_field = [&](std::string_view identity, std::string_view value) {
        return std::ranges::any_of(fields, [&](const auto& field) {
            return field.first == identity && field.second == value;
        });
    };
    CHECK(has_field("General.AudioLeadIn", "1500"));
    CHECK(has_field("Editor.TimelineZoom", "2.5"));
    CHECK(has_field("Metadata.TitleUnicode", "Unicode title"));
    CHECK(has_field("Metadata.ArtistUnicode", "Unicode artist"));
    CHECK(has_field("Metadata.Source", "Original work"));
    CHECK(has_field("Metadata.BeatmapID", "123"));
    CHECK(has_field("Metadata.BeatmapSetID", "456"));
    CHECK(has_field("Difficulty.SliderTickRate", "1"));
    CHECK(has_field("Colours.SliderBorder", "4,5,6"));
}

TEST_CASE("osu!mania enforces metadata-specific read and write bounds",
          "[unit][format][osu-mania][metadata][bounds]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:1
[TimingPoints]
0,500,4,0,0,100,1,0
[HitObjects]
256,192,0,1,0,
)osu";
    const auto source_bytes = bytes(source);

    wormedit::osu_mania_parse_options_t field_options;
    field_options.max_metadata_fields = 1;
    const auto field_limited = wormedit::parse_osu_mania_bytes(source_bytes, field_options);
    CHECK_FALSE(field_limited.value.has_value());
    CHECK(has_code(field_limited, wormedit::osu_mania_parse_diagnostic_code_t::metadata_limit));

    wormedit::osu_mania_parse_options_t byte_options;
    byte_options.max_metadata_bytes = 5;
    const auto byte_limited = wormedit::parse_osu_mania_bytes(source_bytes, byte_options);
    CHECK_FALSE(byte_limited.value.has_value());
    CHECK(has_code(byte_limited, wormedit::osu_mania_parse_diagnostic_code_t::metadata_limit));

    const auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    const auto write_field_limited = write_inline(*imported.value, {.max_metadata_fields = 1});
    CHECK_FALSE(write_field_limited.value.has_value());
    CHECK(std::ranges::any_of(write_field_limited.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::metadata_limit;
    }));

    const auto write_byte_limited = write_inline(*imported.value, {.max_metadata_bytes = 5});
    CHECK_FALSE(write_byte_limited.value.has_value());
    CHECK(std::ranges::any_of(write_byte_limited.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::metadata_limit;
    }));
}

namespace {

auto text_lines(const std::string& text) -> std::vector<std::string> {
    std::vector<std::string> lines;
    std::size_t begin = 0;
    while (begin < text.size()) {
        const auto end = text.find('\n', begin);
        lines.push_back(text.substr(begin, end == std::string::npos ? end : end - begin));
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return lines;
}

auto line_index(const std::vector<std::string>& lines, std::string_view wanted) -> std::ptrdiff_t {
    const auto found = std::ranges::find(lines, wanted);
    return found == lines.end() ? -1 : found - lines.begin();
}

auto has_line(const std::vector<std::string>& lines, std::string_view wanted) -> bool {
    return line_index(lines, wanted) >= 0;
}

} // namespace

TEST_CASE("osu!mania keeps events, samples, colours and unknown keys through an edit",
          "[unit][format][osu-mania][writer][round-trip][non-gameplay]") {
    auto parsed = fixture("non-gameplay-roundtrip.osu");
    REQUIRE(parsed.value.has_value());
    REQUIRE_FALSE(!parsed.ok());

    // Edit: move the first tap to the last lane. Nothing else changes.
    auto& measures = parsed.value->charts.front().measures;
    const auto with_notes = std::ranges::find_if(
        measures, [](const auto& measure) { return !measure.notes.empty(); });
    REQUIRE(with_notes != measures.end());
    auto& first_note = with_notes->notes.front();
    REQUIRE(first_note.kind == wormedit::note_kind_t::tap);
    first_note.lane = wormedit::lane_id_t{4};

    const auto written = write_inline(*parsed.value);
    REQUIRE(written.value.has_value());
    const auto lines = text_lines(*written.value);

    SECTION("general, colours and unknown keys") {
        for (const auto wanted :
             {"AudioLeadIn:1200", "PreviewTime:15000", "Countdown:2", "SampleSet:Drum",
              "SpecialStyle:1", "WidescreenStoryboard:1", "FutureGeneralKey:kept-verbatim",
              "Combo1:255,128,0", "Combo2:0,255,128", "SliderBorder:10,20,30"})
            CHECK(has_line(lines, wanted));
    }

    SECTION("events keep offsets, breaks, sample layer and volume, and storyboard order") {
        CHECK(has_line(lines, "0,0,\"first-background.jpg\",10,20"));
        CHECK(has_line(lines, "Video,500,\"intro-video.mp4\",5,6"));
        CHECK(has_line(lines, "2,3000,4000"));
        CHECK(has_line(lines, "2,8000,9000"));
        CHECK(has_line(lines, "Sample,5000,0,\"storyboard-hit.wav\",80"));
        const auto background = line_index(lines, "Sprite,Background,Centre,\"layer0.png\",320,240");
        const auto foreground = line_index(lines, "Sprite,Foreground,TopLeft,\"layer3.png\",0,0");
        REQUIRE(background >= 0);
        REQUIRE(foreground >= 0);
        CHECK(background < foreground);
        CHECK(lines[static_cast<std::size_t>(background) + 1] == " F,0,0,1000,0,1");
    }

    SECTION("timing points keep sample sets, volumes and effects, and synthesized lines inherit") {
        for (const auto wanted :
             {"0,500,4,1,0,60,1,0", "1000,-50,4,3,4,80,0,9", "2500,-100,4,2,3,70,0,1",
              "4000,500,4,2,3,65,1,0", "5000,-80,4,1,0,50,0,8", "8000,400,3,2,1,90,1,0"})
            CHECK(has_line(lines, wanted));
        // Measure starts without a BPM or meter change get no redundant red line.
        CHECK_FALSE(has_line(lines, "2000,500,4,3,4,80,1,1"));
        CHECK_FALSE(has_line(lines, "6000,500,4,1,0,50,1,0"));
    }

    SECTION("hit samples and the edited note") {
        CHECK(has_line(lines, "448,192,2000,1,0,"));
        CHECK(has_line(lines, "192,192,2500,1,2,1:2:3:40:chime.wav"));
        CHECK(has_line(lines, "320,192,3000,128,4,5000:2:0:0:55:slider.wav"));
        CHECK(has_line(lines, "448,192,5500,1,8,3:3:2:100:"));
    }

    SECTION("the exported file re-imports and re-exports byte for byte") {
        const auto reparsed = wormedit::parse_osu_mania_bytes(bytes(*written.value));
        REQUIRE(reparsed.value.has_value());
        REQUIRE_FALSE(!reparsed.ok());
        const auto again = write_inline(*reparsed.value);
        REQUIRE(again.value.has_value());
        CHECK(*again.value == *written.value);
    }
}

TEST_CASE("osu shared write warnings retain text", "[unit][osu-mania][results]") {
    using namespace wormedit;
    osu_mania_write_outcome_t written{.value = std::string{"text"},
        .diagnostics = {{.severity = diagnostic_severity_t::warning, .message = "warning"}}};
    CHECK(written.ok());
    const auto legacy = std::move(written);
    CHECK(legacy.ok());
    CHECK(legacy.value == "text");
    CHECK(legacy.diagnostics.front().message == "warning");
}
