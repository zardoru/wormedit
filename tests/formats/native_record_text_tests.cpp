#include "../../src/formats/embedded_payload.h"
#include "../../src/formats/native_project_tree.h"
#include "../../src/formats/native_record_text.h"
#include "../support/bms_program_fixture.h"

#include <wormedit/core/bms_program_edit.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/native_project_delta.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <string>
#include <string_view>

namespace {
using namespace wormedit;
using namespace wormedit::native_project_internal;
using json = nlohmann::json;

auto plain_note() -> note_t {
    return {.id = object_id_t{11}, .position = {measure_id_t{3}, 12}, .lane = lane_id_t{1}};
}

auto full_note() -> note_t {
    return {.id = object_id_t{UINT64_MAX}, .position = {measure_id_t{3}, 0}, .lane = lane_id_t{8},
            .kind = note_kind_t::hold, .end = local_position_t{measure_id_t{4}, 5}, .sound = resource_id_t{6},
            .sound_channel_event = object_id_t{7}, .semantic_layers = {layer_id_t{1}, layer_id_t{2}},
            .label = "キー \"音\" \\ \n\x01 end", .branch = branch_id_t{9},
            .provenance = {.family = format_family_t::bms, .profile = "beat-7k", .source_field = "11",
                           .source_spelling = "0A", .source_order = 42},
            .osu_hitsample = osu_hitsample_t{.whistle = true, .normal_set = osu_sample_set_t::drum,
                                             .volume = 70, .filename = "soft hit.wav"}};
}

auto full_bgm() -> bgm_event_t {
    return {.id = object_id_t{21}, .position = {measure_id_t{3}, 5}, .source_lane = object_id_t{30}, .sound = resource_id_t{6},
            .sound_channel_event = object_id_t{7}, .structural_slot = 4, .semantic_layers = {layer_id_t{1}},
            .end = local_position_t{measure_id_t{4}, 5}};
}

// Every kind of scoped content that has its own text form, and three that go through the library.
auto bms_items() -> std::vector<bms_content_item_t> {
    const bms_program_position_t position{.measure = measure_id_t{3}, .fraction = {1, 16}};
    const std::vector<bms_content_value_t> values{
        bms_note_content_t{.position = position, .lane = lane_id_t{1}},
        bms_note_content_t{.position = position, .lane = lane_id_t{2}, .kind = note_kind_t::mine, .wav = "0Z", .mine_value = 8,
            .attributes = bms_note_attributes_t::from(full_note())},
        bms_hold_endpoint_t{.position = position, .lane = lane_id_t{1}, .wav = "キー"},
        bms_bgm_content_t{.position = position, .column = object_id_t{30}, .structural_slot = 3},
        bms_direct_bpm_t{.position = position, .value = {-180, 1}},
        bms_text_t{.bytes = "#COMMENT \"} ] items\":["},
        bms_native_content_t::from(bgm_event_t{}, {position}, std::nullopt).value()};
    std::vector<bms_content_item_t> items;
    for (const auto& value : values)
        items.push_back({.id = object_id_t{100 + items.size()}, .value = value, .provenance = full_note().provenance});
    return items;
}

template<class Record> auto array_text(const std::vector<Record>& records) -> std::string {
    std::string text = "[";
    for (const auto& record : records) {
        if (text.size() > 1) text += ',';
        append_native_record(text, record);
    }
    return text + ']';
}

template<class Record> auto read_array(std::string_view text) -> std::optional<native_record_array_t<Record>> {
    native_node_budget_t budget{1'000'000};
    return native_record_array_t<Record>::from(text, budget);
}

template<class Record> void require_library_text(const std::vector<Record>& records) {
    const auto text = array_text(records);
    auto expected = json::array();
    for (const auto& record : records) expected.push_back(encode_native_value(record));
    CHECK(text == expected.dump());
    const auto read = read_array<Record>(text + ",\"after\"");
    REQUIRE(read);
    CHECK(read->records == records);
    CHECK(read->bytes == text.size());
    CHECK(read->extent.json_nodes == native_extent_t::from(expected).json_nodes);
    CHECK(read->extent.levels == native_extent_t::from(expected).levels);
}

auto song_with_notes() -> song_document_t {
    chart_document_t chart{.id = chart_id_t{2}, .measures = {{.id = measure_id_t{3},
        .notes = {{.id = object_id_t{11}, .position = {measure_id_t{3}, 12}, .lane = lane_id_t{1},
                   .label = R"(a ] "notes":[ and \ escape)"},
                  {.id = object_id_t{12}, .position = {measure_id_t{3}, 24}, .lane = lane_id_t{1}}}},
        {.id = measure_id_t{4}},
        {.id = measure_id_t{5}, .notes = {{.id = object_id_t{13}, .position = {measure_id_t{5}, 0},
            .lane = lane_id_t{1}, .kind = note_kind_t::hold, .end = local_position_t{measure_id_t{5}, 5}}}}}};
    chart.lane_layouts.push_back({.id = object_id_t{10}, .position = {measure_id_t{3}, 0},
        .layout = {.lanes = {lane_definition_t::from(1, 0, stage_group_t::none)}}});
    return {.id = song_id_t{1}, .revision = 1, .charts = {std::move(chart)}};
}

// The JSON library reads every note when the arrays contain spaces.
auto spaced(std::string bytes) -> std::string {
    constexpr std::string_view key = R"("notes":[)";
    for (auto found = bytes.find(key); found != std::string::npos; found = bytes.find(key, found + key.size()))
        if (bytes[found - 1] != '\\') bytes.insert(found + key.size(), " ");
    return bytes;
}

void require_same_song(const std::string& bytes, const song_document_t& song) {
    const auto direct = parse_native_project(bytes);
    const auto through_json = parse_native_project(spaced(bytes));
    REQUIRE(direct.value);
    REQUIRE(through_json.value);
    CHECK(direct.value->charts.front().measures == through_json.value->charts.front().measures);
    CHECK(direct.value->generator_recipes == song.generator_recipes);
}

void require_same_rejection(const std::string& bytes) {
    const auto direct = parse_native_project(bytes);
    const auto through_json = parse_native_project(spaced(bytes));
    REQUIRE_FALSE(direct.value);
    REQUIRE_FALSE(through_json.value);
    CHECK(direct.diagnostics.front().code == through_json.diagnostics.front().code);
}

auto song_with_long_measures() -> song_document_t {
    song_document_t song{.id = song_id_t{1}, .audio_assets = {{.id = asset_id_t{1}, .source_path = "a"}},
                         .charts = {{.id = chart_id_t{2}}}};
    auto& chart = song.charts.front();
    for (std::uint64_t measure = 1; measure <= 100; ++measure) {
        measure_chunk_t chunk{.id = measure_id_t{measure}};
        for (std::uint64_t row = 0; row < 100; ++row)
            chunk.notes.push_back({.id = object_id_t{measure * 1000 + row}, .position = {chunk.id, row}, .lane = lane_id_t{1}});
        chart.measures.push_back(std::move(chunk));
    }
    chart.lane_layouts.push_back({.id = object_id_t{1}, .position = {measure_id_t{1}, 0},
        .layout = {.lanes = {lane_definition_t::from(1, 0, stage_group_t::none)}}});
    return song;
}
} // namespace

TEST_CASE("the saved text of a note is pinned", "[format][native-project]") {
    std::string text;
    append_native_record(text, plain_note());
    CHECK(text == R"({"branch":null,"end":null,"id":11,"kind":0,"label":null,"lane":1,)"
                  R"("position":{"measure":3,"row":12},"provenance":{"family":0,"profile":"","source_field":"",)"
                  R"("source_order":0,"source_spelling":""},"semantic_layers":[],"sound":null})");
}

TEST_CASE("direct record text is the JSON library's text and reads back unchanged", "[format][native-project]") {
    require_library_text(std::vector{plain_note(), full_note(), plain_note()});
    require_library_text(std::vector{full_bgm(), bgm_event_t{.id = object_id_t{22}}});
    require_library_text(bms_items());
}

TEST_CASE("direct record reads stop at the shared JSON budget", "[format][native-project]") {
    const auto text = array_text(bms_items());
    const auto nodes = read_array<bms_content_item_t>(text)->extent.json_nodes;
    native_node_budget_t enough{2 * nodes};
    REQUIRE(native_record_array_t<bms_content_item_t>::from(text, enough));
    REQUIRE_FALSE(native_record_array_t<bms_content_item_t>::from(text.substr(0, text.size() - 1), enough));
    REQUIRE(native_record_array_t<bms_content_item_t>::from(text, enough));
    CHECK_FALSE(native_record_array_t<bms_content_item_t>::from(text, enough));
}

TEST_CASE("direct note reads accept no other spelling", "[format][native-project]") {
    const auto text = array_text(std::vector{full_note()});
    for (std::size_t size = 0; size < text.size(); ++size) CHECK_FALSE(read_array<note_t>(text.substr(0, size)));
    const auto rejects = [](std::string changed, std::string_view from, std::string_view to) {
        const auto found = changed.find(from);
        REQUIRE(found != std::string::npos);
        changed.replace(found, from.size(), to);
        INFO(changed);
        CHECK_FALSE(read_array<note_t>(changed));
    };
    rejects(text, R"("lane":8)", R"("lane": 8)");
    rejects(text, R"("lane":8)", R"("lane":08)");
    rejects(text, R"("lane":8)", R"("lane":-0)");
    rejects(text, R"("lane":8)", R"("lane":8.0)");
    rejects(text, R"("lane":8)", R"("lane":18446744073709551616)");
    rejects(text, R"("lane":8)", R"("lane":null)");
    rejects(text, R"("lane":8,)", "");
    rejects(text, R"("lane":8)", R"("lane":8,"lane":8)");
    rejects(text, R"("kind":1)", R"("kind":4294967296)");
    rejects(text, R"("clap":false)", R"("clap":0)");
    rejects(text, R"("sound_channel_event":7)", R"("sound_channel_event":null)");
    rejects(text, R"("sound_channel_event":7)", R"("extra":7)");
    rejects(text, "beat-7k", "beat\n7k");
    rejects(text, "beat-7k", "beat\xff");
}

TEST_CASE("direct and JSON native reads accept the same projects", "[format][native-project]") {
    auto song = song_with_notes();
    SECTION("notes that belong to a generated chart") {
        song.generator_recipes.push_back({.id = recipe_id_t{40}, .api_version = "1",
            .source_hash = std::string(64, 'a'), .source = "return {}", .chart = chart_id_t{2},
            .generated_charts = {{.key = "easy", .chart = chart_id_t{99}, .content = {.measures = song.charts.front().measures}}}});
    }
    const auto written = write_native_project(song);
    REQUIRE(written.value);
    auto bytes = *written.value;
    SECTION("saved text") {}
    SECTION("duplicate notes key") { bytes.insert(bytes.find(R"("notes":[)"), R"("notes":[],)"); }
    SECTION("duplicate notes key with the notes first") {
        const auto end = bytes.find("}]}", bytes.find(R"("notes":[{)"));
        REQUIRE(end != std::string::npos);
        bytes.insert(end + 2, R"(,"notes":[])");
    }
    require_same_song(bytes, song);
}

TEST_CASE("direct and JSON native reads reject the same projects", "[format][native-project]") {
    auto bytes = write_native_project(song_with_notes()).value.value();
    SECTION("invalid lane in the final measure") {
        const auto offset = bytes.rfind(R"("lane":1)");
        bytes.replace(offset, 8, R"("lane":-0)");
    }
    SECTION("notes outside a measure") {
        bytes.insert(bytes.find(R"("format")"), R"("notes":)" + array_text(std::vector{plain_note()}) + ',');
    }
    SECTION("text cut off after the notes") {
        bytes.resize(bytes.rfind("}]") + 2);
    }
    require_same_rejection(bytes);
}

namespace {
auto song_with_every_large_array() -> song_document_t {
    auto song = song_with_notes();
    auto& chart = song.charts.front();
    chart.bgm_source_lanes = {{.id = object_id_t{30}}};
    chart.measures.front().bgm_events = {{.id = object_id_t{21}, .position = {measure_id_t{3}, 5}, .source_lane = object_id_t{30}}};
    const auto owner = bms_program_document_t::from(chart_id_t{9000}, test::bms_program::prepared(test::bms_program::scoped_source));
    REQUIRE(owner.value);
    song.prepared_bms_programs = {*owner.value};
    return song;
}
// How many arrays the tree holds as records: of notes, of BGM events and of BMS content.
auto record_array_counts(const std::string& bytes) -> std::array<std::size_t, 3> {
    const auto tree = native_tree_t::from(bytes, {});
    REQUIRE(tree);
    std::array<std::size_t, 3> counts{};
    for (const auto& array : tree->arrays) ++counts.at(array.records.index());
    const auto size = tree->measure(tree->root);
    CHECK(size.json_nodes == native_extent_t::from(json::parse(bytes)).json_nodes);
    CHECK(size.bytes + 1 == bytes.size()); // The file ends with a newline.
    CHECK(size.retained_nodes < size.json_nodes);
    return counts;
}
}

TEST_CASE("notes, background music and scoped BMS content all stay out of the JSON tree", "[format][native-project]") {
    const auto song = song_with_every_large_array();
    const auto written = write_native_project(song);
    REQUIRE(written.value);
    CHECK(record_array_counts(*written.value) == std::array<std::size_t, 3>{2, 1, 5});

    const auto read = parse_native_project(*written.value);
    REQUIRE(read.value);
    CHECK(read.value->charts.front().measures == song.charts.front().measures);
    CHECK(read.value->prepared_bms_programs.front()->prepared().program == song.prepared_bms_programs.front()->prepared().program);
}

TEST_CASE("note arrays are found wherever a reading section ends", "[format][native-project]") {
    // Sections are 1 MiB. This project spans three.
    auto song = song_with_long_measures();
    constexpr std::size_t section = 1024 * 1024;
    constexpr std::string_view key = R"("notes":[)";
    const auto unpadded = write_native_project(song).value.value();
    REQUIRE(unpadded.size() > 2 * section);
    // From the key ending at the boundary to starting just after it.
    for (const auto step : {0U, 1U, 4U, 8U, 9U, 10U}) {
        const auto target = section - key.size() + step;
        song.audio_assets.front().source_path = std::string(1 + target - unpadded.rfind(key, section - key.size()), 'a');
        const auto bytes = write_native_project(song).value.value();
        REQUIRE(bytes.substr(target, key.size()) == key);
        const auto read = parse_native_project(bytes);
        REQUIRE(read.value);
        CHECK(read.value->charts.front().measures == song.charts.front().measures);
    }
}

TEST_CASE("an embedded payload is spelled as the JSON library spells it", "[format][recovery]") {
    std::string payload = "plain \"quoted\" back\\slash キー音";
    for (char control = 0; control < 0x20; ++control) payload += control;
    json object{{"before", "a \"payload\":\"\" b"}, {"payload", ""}, {"zebra", 3}};
    const auto text = embed_payload(object.dump(2), payload);
    object["payload"] = payload;
    CHECK(text == object.dump(2));
}

TEST_CASE("an embedded payload reads back across section boundaries", "[format][recovery]") {
    // Sections are 4 MiB. Shift the pattern so a boundary falls on each of its bytes.
    auto payload = std::string(GENERATE(0U, 1U, 2U, 3U), 'x');
    while (payload.size() < 5U * 1024 * 1024) payload += "\\\"a\n";
    const auto object = json{{"payload", ""}, {"zebra", 3}}.dump();
    const auto text = embed_payload(object, payload);
    const auto read = embedded_payload_t::from(text, payload.size());
    REQUIRE(read);
    CHECK(read->payload == payload);
    CHECK(read->object == object);
    CHECK_FALSE(embedded_payload_t::from(text, payload.size() - 1));
}

TEST_CASE("a payload the writer would spell differently is left to the JSON library", "[format][recovery]") {
    for (const std::string_view text : {R"({"payload":"a\/b"})", R"({"payload":"\u0041"})", R"({"payload":"open)",
                                        R"({"payload":"open\)", R"({"payload":7})", R"({"other":"\"payload\":\"a\""})",
                                        "{\"payload\":\"a\nb\"}"}) {
        INFO(text);
        CHECK_FALSE(embedded_payload_t::from(text, 100));
    }
}
