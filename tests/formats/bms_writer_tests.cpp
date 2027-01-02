#include "bms_writer_test_fixture.h"
#include "formats/bms_writer_internal.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::bms_writer_test;

namespace {

auto has_distinct_layer_kinds(const wormedit::chart_document_t& chart) -> bool {
    return std::ranges::count_if(chart.bga_events, [](const auto& event) {
               return event.kind == wormedit::visual_event_kind_t::layer;
           }) == 1 &&
           std::ranges::count_if(chart.bga_events, [](const auto& event) {
               return event.kind == wormedit::visual_event_kind_t::layer2;
           }) == 1;
}

} // namespace

TEST_CASE("BMS writer preserves unchanged source bytes exactly", "[unit][format][bms][writer]") {
    constexpr std::string_view source = "#TITLE Keep bytes\r\n#BPM 120\r\n";
    const auto imported = parse(source);
    REQUIRE(imported.value.song.has_value());
    const auto written = wormedit::write_bms_legacy_witness(*imported.value.song);
    REQUIRE(written.value.has_value());
    CHECK(*written.value == source);
    CHECK(written.ok());

    wormedit::bms_write_options_t normalized_options;
    normalized_options.lane_profile_id = "bme-7k-outside-scratch";
    normalized_options.output_encoding = wormedit::text_encoding_t::ascii;
    const auto normalized = wormedit::write_bms_legacy_witness(*imported.value.song, normalized_options);
    REQUIRE(normalized.value.has_value());
    CHECK(normalized.ok());
    CHECK(*normalized.value != source);
    CHECK(normalized.value->find('\r') == std::string::npos);
}

TEST_CASE("BMS writer selects normalized UTF-8 or ASCII output explicitly",
          "[unit][format][bms][writer][encoding]") {
    auto imported = simple_chart();
    REQUIRE(imported.value.song.has_value());

    wormedit::bms_write_options_t options;
    options.lane_profile_id = "bme-7k-outside-scratch";
    options.output_encoding = wormedit::text_encoding_t::ascii;
    const auto ascii = wormedit::write_bms_legacy_witness(*imported.value.song, options);
    REQUIRE(ascii.value.has_value());
    CHECK(ascii.ok());
    CHECK_FALSE(ascii.value->starts_with("\xef\xbb\xbf"));
    const auto reparsed_ascii = parse(*ascii.value, {.lane_profile_id = options.lane_profile_id});
    REQUIRE(reparsed_ascii.value.song.has_value());
    CHECK(reparsed_ascii.value.encoding.detected == wormedit::text_encoding_t::ascii);
    CHECK(reparsed_ascii.value.song->metadata.title == "Original title");

    auto unicode_song = *imported.value.song;
    unicode_song.metadata.title = "Snow / 雪";
    options.output_encoding = wormedit::text_encoding_t::utf8;
    const auto utf8 = wormedit::write_bms_legacy_witness(unicode_song, options);
    REQUIRE(utf8.value.has_value());
    CHECK(utf8.ok());
    CHECK(utf8.value->starts_with("\xef\xbb\xbf"));
    const auto reparsed_utf8 = parse(*utf8.value, {.lane_profile_id = options.lane_profile_id});
    REQUIRE(reparsed_utf8.value.song.has_value());
    CHECK(reparsed_utf8.value.encoding.detected == wormedit::text_encoding_t::utf8);
    CHECK(reparsed_utf8.value.song->metadata.title == "Snow / 雪");

    options.output_encoding = wormedit::text_encoding_t::ascii;
    const auto unrepresentable = wormedit::write_bms_legacy_witness(unicode_song, options);
    CHECK_FALSE(unrepresentable.value.has_value());
    CHECK(has_error(unrepresentable, wormedit::bms_write_diagnostic_code_t::unrepresentable_text));

    options.output_encoding = wormedit::text_encoding_t::unknown;
    const auto unknown = wormedit::write_bms_legacy_witness(*imported.value.song, options);
    CHECK_FALSE(unknown.value.has_value());
    CHECK(has_error(unknown, wormedit::bms_write_diagnostic_code_t::unsupported_encoding));
}

TEST_CASE("BMS writer round-trips each available selected legacy output encoding",
          "[unit][format][bms][writer][encoding]") {
    auto imported = simple_chart();
    REQUIRE(imported.value.song.has_value());
    struct legacy_case_t {
        wormedit::text_encoding_t encoding;
        std::string_view title;
    };
    constexpr std::array cases{
        legacy_case_t{wormedit::text_encoding_t::cp932, "日本語譜面"},
        legacy_case_t{wormedit::text_encoding_t::euc_kr, "한국어"},
        legacy_case_t{wormedit::text_encoding_t::cp949, "뷁"},
        legacy_case_t{wormedit::text_encoding_t::windows_1252, "Café – résumé"},
    };
    for (const auto& test : cases) {
        CAPTURE(static_cast<int>(test.encoding));
        auto song = *imported.value.song;
        song.metadata.title = test.title;
        wormedit::bms_write_options_t options;
        options.lane_profile_id = "bme-7k-outside-scratch";
        options.output_encoding = test.encoding;
        const auto written = wormedit::write_bms_legacy_witness(song, options);
        if (!wormedit::is_bms_text_encoding_supported(test.encoding)) {
            CHECK_FALSE(written.value.has_value());
            CHECK(has_error(written, wormedit::bms_write_diagnostic_code_t::unsupported_encoding));
            continue;
        }
        REQUIRE(written.value.has_value());
        CHECK(written.ok());
        CHECK_FALSE(written.value->starts_with("\xef\xbb\xbf"));

        wormedit::bms_parse_options_t parse_options;
        parse_options.encoding_override = test.encoding;
        parse_options.lane_profile_id = options.lane_profile_id;
        const auto reparsed = parse(*written.value, std::move(parse_options));
        REQUIRE(reparsed.value.song.has_value());
        CHECK(reparsed.ok());
        CHECK(reparsed.value.song->metadata.title == test.title);
    }
}

TEST_CASE("BMS writer emits ordered metadata, exact measures, resources, and taps",
          "[unit][format][bms][writer]") {
    auto imported = simple_chart();
    REQUIRE(imported.value.song.has_value());
    auto song = *imported.value.song;
    song.metadata.title = "Edited title";
    song.metadata.artist = "Edited artist";

    wormedit::bms_write_options_t options;
    options.preserve_unchanged_source = false;
    options.lane_profile_id = "bme-7k-outside-scratch";
    const auto first = wormedit::write_bms_legacy_witness(song, options);
    REQUIRE(first.value.has_value());
    CHECK(first.ok());
    CHECK(*first.value == *wormedit::write_bms_legacy_witness(song, options).value);

    const auto player = first.value->find("#PLAYER 1");
    const auto title = first.value->find("#TITLE Edited title");
    const auto subtitle = first.value->find("#SUBTITLE Side title");
    const auto artist = first.value->find("#ARTIST Edited artist");
    const auto subartist = first.value->find("#SUBARTIST Guest artist");
    const auto stagefile = first.value->find("#STAGEFILE stage.png");
    REQUIRE(player != std::string::npos);
    REQUIRE(title != std::string::npos);
    REQUIRE(subtitle != std::string::npos);
    REQUIRE(artist != std::string::npos);
    REQUIRE(subartist != std::string::npos);
    REQUIRE(stagefile != std::string::npos);
    CHECK(first.value->find("#PLAYER 1", player + 1) == std::string::npos);
    CHECK(player < title);
    CHECK(title < subtitle);
    CHECK(subtitle < artist);
    CHECK(artist < subartist);
    CHECK(subartist < stagefile);
    CHECK(first.value->find("#WAV01 click.wav") != std::string::npos);
    CHECK(first.value->find("#00002:0.75") != std::string::npos);
    CHECK(first.value->find("#00102:1.25") != std::string::npos);
    CHECK(first.value->find("#BPM 120\n") != std::string::npos);
    CHECK(first.value->find("#GENRE Example") != std::string::npos);
    CHECK(first.value->find("#PLAYLEVEL 12") != std::string::npos);
    CHECK(first.value->find("#RANK 2") != std::string::npos);
    CHECK(first.value->find("#BANNER banner.png") != std::string::npos);
    CHECK(first.value->find("#PREVIEW preview.ogg") != std::string::npos);
    CHECK(first.value->find("#CUSTOM_EXTENSION retained value") != std::string::npos);
    CHECK(std::ranges::count(*first.value, '#') >= 10);

    wormedit::bms_parse_options_t parse_options;
    parse_options.lane_profile_id = "bme-7k-outside-scratch";
    const auto reparsed = parse(*first.value, std::move(parse_options));
    REQUIRE(reparsed.value.song.has_value());
    CHECK(reparsed.ok());
    CHECK(reparsed.value.song->metadata.title == "Edited title");
    CHECK(reparsed.value.song->metadata.artist == "Edited artist");
    REQUIRE(reparsed.value.song->resources.size() == 1);
    CHECK(reparsed.value.song->resources.front().name == "click.wav");
    REQUIRE(reparsed.value.song->charts.front().measures.size() == 2);
    CHECK((reparsed.value.song->charts.front().measures[0].definition.length ==
           wormedit::rational_t{3, 4}));
    CHECK((reparsed.value.song->charts.front().measures[1].definition.length ==
           wormedit::rational_t{5, 4}));
    REQUIRE(reparsed.value.song->charts.front().measures.front().notes.size() == 2);
    CHECK(reparsed.value.song->charts.front().measures.front().notes[0].position.row == 0);
    CHECK(reparsed.value.song->charts.front().measures.front().notes[1].position.row ==
          imported.value.song->charts.front().measures.front().notes[1].position.row);
    const auto& fields = reparsed.value.song->metadata.format_groups.front().ordered_fields;
    const auto& original_fields = imported.value.song->metadata.format_groups.front().ordered_fields;
    REQUIRE(fields.size() == original_fields.size());
    for (std::size_t index = 0; index < fields.size(); ++index) {
        CHECK(fields[index].first == original_fields[index].first);
        const auto expected = fields[index].first == "TITLE"    ? std::string("Edited title")
                              : fields[index].first == "ARTIST" ? std::string("Edited artist")
                                                                : original_fields[index].second;
        CHECK(fields[index].second == expected);
    }
    CHECK(std::ranges::any_of(fields, [](const auto& field) {
        return field.first == "SUBTITLE" && field.second.find("Side title") != std::string::npos;
    }));
    CHECK(std::ranges::any_of(fields, [](const auto& field) {
        return field.first == "SUBARTIST" && field.second.find("Guest artist") != std::string::npos;
    }));
    CHECK(std::ranges::any_of(fields, [](const auto& field) {
        return field.first == "STAGEFILE" && field.second.find("stage.png") != std::string::npos;
    }));
}

TEST_CASE("BMS writer maps integral chart ratings without replacing retained PLAYLEVEL",
          "[unit][format][bms][writer]") {
    const auto has_rating_warning = [](const wormedit::bms_write_outcome_t& result) {
        return std::ranges::any_of(result.diagnostics, [](const auto& diagnostic) {
            return diagnostic.severity == wormedit::diagnostic_severity_t::warning &&
                   diagnostic.location == "$.charts[].metadata.rating";
        });
    };
    wormedit::bms_write_options_t options;
    options.preserve_unchanged_source = false;
    options.lane_profile_id = "bme-7k-outside-scratch";

    const auto without_playlevel = parse("#PLAYER 1\n#TITLE Rating\n#BPM 120\n"
                                         "#WAV01 click.wav\n#00011:01\n",
                                         {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(without_playlevel.value.song.has_value());
    REQUIRE(without_playlevel.ok());
    auto authored = *without_playlevel.value.song;
    authored.charts.front().metadata.rating = wormedit::signed_rational_t{24, 2};
    const auto generated = wormedit::write_bms_legacy_witness(authored, options);
    REQUIRE(generated.value.has_value());
    CHECK(generated.ok());
    CHECK(generated.value->find("#PLAYLEVEL 12\n") != std::string::npos);
    CHECK_FALSE(has_rating_warning(generated));

    auto retained = *simple_chart().value.song;
    retained.charts.front().metadata.rating = wormedit::signed_rational_t{12, 1};
    const auto matching = wormedit::write_bms_legacy_witness(retained, options);
    REQUIRE(matching.value.has_value());
    CHECK(matching.value->find("#PLAYLEVEL 12\n") != std::string::npos);
    CHECK(matching.value->find("#PLAYLEVEL 12", matching.value->find("#PLAYLEVEL 12") + 1) ==
          std::string::npos);
    CHECK_FALSE(has_rating_warning(matching));

    retained.charts.front().metadata.rating = wormedit::signed_rational_t{13, 1};
    const auto conflicting = wormedit::write_bms_legacy_witness(retained, options);
    REQUIRE(conflicting.value.has_value());
    CHECK(conflicting.value->find("#PLAYLEVEL 12\n") != std::string::npos);
    CHECK(conflicting.value->find("#PLAYLEVEL 13\n") == std::string::npos);
    CHECK(has_rating_warning(conflicting));

    authored.charts.front().metadata.rating = wormedit::signed_rational_t{25, 2};
    const auto fractional = wormedit::write_bms_legacy_witness(authored, options);
    REQUIRE(fractional.value.has_value());
    CHECK(fractional.value->find("#PLAYLEVEL ") == std::string::npos);
    CHECK(has_rating_warning(fractional));
}

TEST_CASE("BMS writer round trips its signed OFFSET extension",
          "[unit][format][bms][writer]") {
    auto song = *simple_chart().value.song;
    song.charts.front().beat_zero_audio_offset_seconds = wormedit::signed_rational_t{-1, 10};
    const auto written = wormedit::write_bms_legacy_witness(song);
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(written.value->find("#OFFSET -0.1\n") != std::string::npos);
    CHECK(has_warning(written, wormedit::bms_write_diagnostic_code_t::lossy_transform));
    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song.has_value());
    CHECK((reparsed.value.song->charts.front().beat_zero_audio_offset_seconds ==
           wormedit::signed_rational_t{-1, 10}));

    auto retained = *reparsed.value.song;
    retained.charts.front().beat_zero_audio_offset_seconds = wormedit::signed_rational_t{3, 20};
    const auto edited = wormedit::write_bms_legacy_witness(retained);
    REQUIRE(edited.value.has_value());
    CHECK(edited.value->find("#OFFSET 0.15\n") != std::string::npos);
    CHECK(edited.value->find("#OFFSET -0.1\n") == std::string::npos);
}

TEST_CASE("BMS writer flattens note layers and omits bookmarks with warnings",
          "[unit][format][bms][writer]") {
    auto imported = simple_chart();
    REQUIRE(imported.value.song.has_value());
    auto song = *imported.value.song;
    auto& chart = song.charts.front();
    chart.semantic_layers.push_back({.id = wormedit::layer_id_t{77}, .name = "Vocal"});
    chart.measures.front().notes.front().semantic_layers = {wormedit::layer_id_t{77}};
    chart.bookmarks.push_back({
        .id = wormedit::object_id_t{78},
        .label = "Section marker",
        .anchor = wormedit::marker_anchor_t::beat,
        .position = chart.measures.front().notes.front().position,
    });
    wormedit::bms_write_options_t options;
    options.preserve_unchanged_source = false;
    options.lane_profile_id = "bme-7k-outside-scratch";
    const auto written = wormedit::write_bms_legacy_witness(song, options);
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(has_warning(written, wormedit::bms_write_diagnostic_code_t::lossy_transform));
    const auto reparsed = parse(*written.value, {
                                                    .lane_profile_id = "bme-7k-outside-scratch",
                                                });
    REQUIRE(reparsed.value.song.has_value());
    CHECK(reparsed.value.song->charts.front().semantic_layers.empty());
    CHECK(reparsed.value.song->charts.front().measures.front().notes.size() == 2);
}

TEST_CASE("BMS writer round trips holds, repeated BGM lanes, structural zeros, and BGA",
          "[unit][format][bms][writer]") {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Event round trip\n#BPM 120\n"
        "#WAV01 click.wav\n#WAV02 music.wav\n"
        "#BMP01 bg.png\n#BMP02 poor.png\n#BMP03 layer-a.png\n#BMP04 layer-b.png\n"
        "#00056:010001\n"
        "#00001:0100\n#00001:0002\n"
        "#00004:0100\n#00006:0200\n#00007:0300\n#0000A:0400\n";
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song.has_value());
    REQUIRE(imported.ok());
    const auto& original_chart = imported.value.song->charts.front();
    REQUIRE(original_chart.bgm_source_lanes.size() == 2);
    REQUIRE(original_chart.bga_events.size() == 4);
    REQUIRE(original_chart.measures.front().notes.size() == 1);
    CHECK(original_chart.measures.front().notes.front().kind == wormedit::note_kind_t::hold);

    const auto written =
        wormedit::write_bms_legacy_witness(*imported.value.song, {.lane_profile_id = "bme-7k-outside-scratch",
                                             .preserve_unchanged_source = false});
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(written.value->find("#00056:010001") != std::string::npos);
    CHECK(written.value->find("#00004:01") != std::string::npos);
    CHECK(written.value->find("#00006:02") != std::string::npos);
    CHECK(written.value->find("#00007:03") != std::string::npos);
    CHECK(written.value->find("#0000A:04") != std::string::npos);
    CHECK(written.value->find("#00001:0100") != std::string::npos);
    CHECK(written.value->find("#00001:0002") != std::string::npos);

    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song.has_value());
    CHECK(reparsed.ok());
    const auto& chart = reparsed.value.song->charts.front();
    REQUIRE(chart.measures.front().notes.size() == 1);
    CHECK(chart.measures.front().notes.front().kind == wormedit::note_kind_t::hold);
    REQUIRE(chart.measures.front().notes.front().end.has_value());
    CHECK(chart.measures.front().notes.front().end->row ==
          original_chart.measures.front().notes.front().end->row);
    REQUIRE(chart.bgm_source_lanes.size() == 2);
    // `00` padding is not an event, but the written lines keep their `00` slots.
    REQUIRE(chart.measures.front().bgm_events.size() == 2);
    CHECK(chart.measures.front().bgm_events[0].structural_slot == 0);
    CHECK(chart.measures.front().bgm_events[1].structural_slot == 1);
    CHECK(chart.measures.front().bgm_events[0].source_lane !=
          chart.measures.front().bgm_events[1].source_lane);
    CHECK(chart.measures.front().bgm_events[1].sound.has_value());
    REQUIRE(chart.bga_events.size() == 4);
    CHECK(std::ranges::count_if(chart.bga_events, [](const auto& event) {
              return event.kind == wormedit::visual_event_kind_t::background;
          }) == 1);
    CHECK(std::ranges::count_if(chart.bga_events, [](const auto& event) {
              return event.kind == wormedit::visual_event_kind_t::poor;
          }) == 1);
    CHECK(has_distinct_layer_kinds(chart));
}

TEST_CASE("BMS writer reports unrepresentable hold and visual-event semantics",
          "[unit][format][bms][writer]") {
    constexpr std::string_view source = "#PLAYER 1\n#TITLE Events\n#BPM 120\n#WAV01 click.wav\n"
                                        "#BMP01 layer.png\n#00056:010001\n#00007:01\n#0000A:01\n";
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song.has_value());
    wormedit::bms_write_options_t options{.lane_profile_id = "bme-7k-outside-scratch",
                                          .preserve_unchanged_source = false};

    auto roll = *imported.value.song;
    roll.charts.front().measures.front().notes.front().kind = wormedit::note_kind_t::roll;
    const auto roll_result = wormedit::write_bms_legacy_witness(roll, options);
    CHECK_FALSE(roll_result.value.has_value());
    CHECK(has_error(roll_result, wormedit::bms_write_diagnostic_code_t::unsupported_feature));

    auto video = *imported.value.song;
    video.charts.front().bga_events.front().kind = wormedit::visual_event_kind_t::video;
    const auto video_result = wormedit::write_bms_legacy_witness(video, options);
    CHECK_FALSE(video_result.value.has_value());
    CHECK(has_error(video_result, wormedit::bms_write_diagnostic_code_t::unsupported_feature));

    auto crowded_layers = *imported.value.song;
    auto third_layer = crowded_layers.charts.front().bga_events.front();
    third_layer.id = wormedit::object_id_t{9001};
    third_layer.kind = wormedit::visual_event_kind_t::layer;
    crowded_layers.charts.front().bga_events.push_back(third_layer);
    const auto layer_result = wormedit::write_bms_legacy_witness(crowded_layers, options);
    CHECK_FALSE(layer_result.value.has_value());
    CHECK(has_error(layer_result, wormedit::bms_write_diagnostic_code_t::duplicate_event));
}

TEST_CASE("BMS writer diagnoses unsafe retained metadata tokens", "[unit][format][bms][writer]") {
    wormedit::bms_write_options_t options;
    options.preserve_unchanged_source = false;
    options.lane_profile_id = "bme-7k-outside-scratch";

    auto unsafe = *simple_chart().value.song;
    unsafe.metadata.format_groups.front().ordered_fields.front().first = "TITLE\n#WAV01";
    const auto unsafe_result = wormedit::write_bms_legacy_witness(unsafe, options);
    CHECK_FALSE(unsafe_result.value.has_value());
    CHECK(has_error(unsafe_result, wormedit::bms_write_diagnostic_code_t::invalid_document));

    auto extension = *simple_chart().value.song;
    extension.metadata.format_groups.front().ordered_fields.emplace_back("CUSTOM_EXTENSION",
                                                                         "value");
    const auto extension_result = wormedit::write_bms_legacy_witness(extension, options);
    REQUIRE(extension_result.value.has_value());
    CHECK(extension_result.value->find("#CUSTOM_EXTENSION value") != std::string::npos);

    auto nonterminating = *simple_chart().value.song;
    nonterminating.charts.front().measures.front().definition.length = {1, 3};
    nonterminating.charts.front().measures.front().definition.meter.reset();
    nonterminating.charts.front().measures.front().notes.clear();
    const auto nonterminating_result = wormedit::write_bms_legacy_witness(nonterminating, options);
    CHECK_FALSE(nonterminating_result.value.has_value());
    CHECK(has_error(nonterminating_result,
                    wormedit::bms_write_diagnostic_code_t::unrepresentable_number));
}

TEST_CASE("BMS normalized output keeps raw comment lines instead of omitting them",
          "[unit][format][bms][writer]") {
    constexpr std::string_view source =
        "; retained source comment\n#PLAYER 1\n#TITLE Commented\n#BPM 120\n";
    const auto imported = parse(source);
    REQUIRE(imported.value.song.has_value());
    const auto written =
        wormedit::write_bms_legacy_witness(*imported.value.song, {.lane_profile_id = "bme-7k-outside-scratch",
                                             .preserve_unchanged_source = false});
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(written.value->find("; retained source comment\n") != std::string::npos);
}

TEST_CASE("BMS writer emits every retained song and chart metadata group",
          "[unit][format][bms][writer]") {
    auto song = *simple_chart().value.song;
    song.metadata.format_groups.push_back({
        .family = wormedit::format_family_t::bms,
        .ordered_fields = {{"SECOND_GROUP", "song value"}},
    });
    song.charts.front().metadata.format_groups.push_back({
        .family = wormedit::format_family_t::bms,
        .ordered_fields = {{"CHART_GROUP", "chart value"}},
    });

    const auto written = wormedit::write_bms_legacy_witness(
        song, {.lane_profile_id = "bme-7k-outside-scratch", .preserve_unchanged_source = false});
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(written.value->find("#SECOND_GROUP song value") != std::string::npos);
    CHECK(written.value->find("#CHART_GROUP chart value") != std::string::npos);
}

TEST_CASE("BMS writer validates only the selected chart", "[unit][format][bms][writer]") {
    auto song = *simple_chart().value.song;
    const auto selected_chart = song.charts.front().id;
    auto unrelated = song.charts.front();
    unrelated.id = wormedit::chart_id_t{999};
    unrelated.divisions_per_standard_measure = 0;
    song.charts.push_back(std::move(unrelated));

    const auto written = wormedit::write_bms_legacy_witness(song, {.chart = selected_chart,
                                                    .lane_profile_id = "bme-7k-outside-scratch",
                                                    .preserve_unchanged_source = false});
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
}

namespace {

// Imports the non-gameplay fixture, deletes the one note in measure 040, and exports.
auto export_after_far_edit(const std::string& source) -> wormedit::bms_write_outcome_t {
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    REQUIRE(imported.ok());
    auto history = wormedit::document_history_t::from(*imported.value.song);
    const auto& chart = history.document.charts.front();
    const auto& far_measure = chart.measures.at(40);
    REQUIRE(far_measure.notes.size() == 3);
    const auto lane = chart.lane_layouts.front().layout.lanes.front().id;
    const std::array snaps{std::uint64_t{1}};
    const auto setup = wormedit::editor_interaction_state_t::from(
        history, chart.id, lane, {far_measure.id, 0}, snaps, 1);
    REQUIRE(setup);
    auto state = *setup.state;
    REQUIRE(wormedit::dispatch_editor_action(
        history, state,
        wormedit::select_editor_objects_action_t{
            {{wormedit::editor_selection_object_kind_t::note, far_measure.notes.front().id}}}));
    REQUIRE(wormedit::dispatch_editor_action(
        history, state, wormedit::delete_editor_selection_action_t{}));
    return wormedit::write_bms_legacy_witness(history.document, {.lane_profile_id = "bme-7k-outside-scratch"});
}

auto split_lines(std::string_view text) -> std::vector<std::string> {
    std::vector<std::string> lines;
    std::size_t begin{};
    while (begin < text.size()) {
        auto end = text.find('\n', begin);
        if (end == std::string_view::npos) end = text.size();
        lines.emplace_back(text.substr(begin, end - begin));
        begin = end + 1;
    }
    return lines;
}

auto is_channel_line(std::string_view line) -> bool {
    return line.size() > 6 && line[0] == '#' && line[6] == ':' &&
           std::ranges::all_of(line.substr(1, 3), [](unsigned char c) { return std::isdigit(c); });
}

} // namespace

TEST_CASE("BMS round trip keeps every non-gameplay construct across a far edit",
          "[unit][format][bms][writer][roundtrip][fixture]") {
    const auto source = read_fixture_text("bms/non-gameplay-roundtrip.bme");
    REQUIRE_FALSE(source.empty());
    const auto written = export_after_far_edit(source);
    REQUIRE(written.value);
    CHECK(written.ok());
    CHECK_FALSE(has_warning(written, wormedit::bms_write_diagnostic_code_t::unsupported_feature));

    // Every header, definition, and comment line is byte-equal in the export.
    const auto output_lines = split_lines(*written.value);
    std::vector<std::size_t> output_positions;
    for (const auto& line : split_lines(source)) {
        if (is_channel_line(line)) continue;
        const auto found = std::ranges::find_if(output_lines, [&](const auto& candidate) {
            return candidate == line || candidate == "\xef\xbb\xbf" + line;
        });
        INFO("missing source line: " << line);
        REQUIRE(found != output_lines.end());
        output_positions.push_back(static_cast<std::size_t>(found - output_lines.begin()));
    }
    // Comments and unknown headers keep their source order relative to each other.
    const auto position_of = [&](std::string_view line) {
        return line_order(*written.value, line);
    };
    CHECK(position_of("; Wormedit fixture: every non-gameplay BMS construct that must survive "
                      "import, edit, and export.") <
          position_of("// A second comment style, kept in source order."));
    CHECK(position_of("// A second comment style, kept in source order.") <
          position_of("#X-WORMEDIT-UNKNOWN keep this unknown header"));

    // Gameplay content is semantically equal apart from the deleted far note.
    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song);
    const auto& original = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(original.value.song);
    const auto& before = original.value.song->charts.front();
    const auto& after = reparsed.value.song->charts.front();
    REQUIRE(before.measures.size() == after.measures.size());
    CHECK(after.measures.at(40).notes.size() == before.measures.at(40).notes.size() - 1);
    CHECK(after.measures.at(0).notes.size() == before.measures.at(0).notes.size());
    CHECK(after.measures.at(1).bgm_events.size() == before.measures.at(1).bgm_events.size());
    CHECK(after.bga_events.size() == before.bga_events.size());
}

TEST_CASE("BMS normalized output transcodes retained comments and unknown headers",
          "[unit][format][bms][writer][roundtrip][encoding]") {
    if (!wormedit::is_bms_text_encoding_supported(wormedit::text_encoding_t::cp932)) {
        SUCCEED("CP932 is unavailable in this build");
        return;
    }
    // Shift-JIS "テスト" in a comment and in an unknown header.
    const std::string source = "#PLAYER 1\n; \x83\x65\x83\x58\x83\x67\n#X-MEMO \x83\x65\x83\x58\x83\x67\n"
                               "#BPM 120\n#WAV01 a.wav\n#00011:01\n";
    const auto imported = parse(source, {.encoding_override = wormedit::text_encoding_t::cp932,
                                         .lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    auto song = *imported.value.song;
    const auto utf8 = wormedit::write_bms_legacy_witness(song, {.lane_profile_id = "bme-7k-outside-scratch",
                                                 .preserve_unchanged_source = false});
    REQUIRE(utf8.value);
    CHECK(utf8.value->find("; テスト\n") != std::string::npos);
    CHECK(utf8.value->find("#X-MEMO テスト\n") != std::string::npos);

    const auto legacy = wormedit::write_bms_legacy_witness(
        song, {.lane_profile_id = "bme-7k-outside-scratch",
               .preserve_unchanged_source = false,
               .output_encoding = wormedit::text_encoding_t::cp932});
    REQUIRE(legacy.value);
    CHECK(legacy.value->find("#X-MEMO \x83\x65\x83\x58\x83\x67\n") != std::string::npos);
}
