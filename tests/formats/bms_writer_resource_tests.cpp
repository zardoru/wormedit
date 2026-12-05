#include "formats/bms_program_import_internal.h"
#include "formats/bms_writer_internal.h"
#include <wormedit/core/bms_source_slot.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace {

auto parse(std::string_view source) -> wormedit::bms_parse_outcome_t {
    return wormedit::parse_bms_legacy_witness(std::as_bytes(std::span{source.data(), source.size()}),
                                              {.lane_profile_id = "bme-7k-outside-scratch"});
}

auto count_lines(std::string_view text, std::string_view prefix) -> std::size_t {
    std::size_t count{};
    for (std::size_t at = text.find(prefix); at != std::string_view::npos; at = text.find(prefix, at + 1))
        if (at == 0 || text[at - 1] == '\n') ++count;
    return count;
}

// One imported chart plus a copy that drops the note playing the second sound.
auto shared_song() -> std::optional<wormedit::song_document_t> {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Shared sounds\n#WAV01 kick.wav\n#WAV02 snare.wav\n#00111:0102\n";
    auto imported = parse(source);
    if (!imported.value.song || imported.value.song->charts.size() != 1) return std::nullopt;
    auto song = std::move(*imported.value.song);
    auto second = song.charts.front();
    second.id = wormedit::chart_id_t{second.id.value + 1000};
    auto& notes = second.measures.at(1).notes;
    if (notes.size() != 2 || !notes.back().sound) return std::nullopt;
    const auto snare = notes.back().sound;
    std::erase_if(notes, [&](const auto& note) { return note.sound == snare; });
    song.charts.push_back(std::move(second));
    return song;
}

// The shared song with the snare made unnumbered and moved ahead of the imported kick, plus a
// renumbered copy of the first chart, which is written fresh instead of from its source.
auto unnumbered_snare_first() -> std::optional<wormedit::song_document_t> {
    auto song = shared_song();
    if (!song) return std::nullopt;
    auto& resources = song->resources;
    const auto snare = std::ranges::find(resources, std::string{"snare.wav"},
                                         &wormedit::resource_entry_t::name);
    if (snare == resources.end()) return std::nullopt;
    snare->target_identities.clear();
    std::rotate(resources.begin(), snare, std::next(snare));
    auto copy = song->charts.front();
    copy.id = wormedit::chart_id_t{copy.id.value + 2000};
    song->charts.push_back(std::move(copy));
    return song;
}

auto written(const wormedit::song_document_t& song, wormedit::chart_id_t chart) -> std::string {
    auto result = wormedit::write_bms(song, {.chart = chart});
    return result.value ? std::move(*result.value) : std::string{};
}

} // namespace

TEST_CASE("each chart of a shared song declares only the sounds it plays",
          "[unit][format][bms][writer]") {
    const auto song = shared_song();
    REQUIRE(song);
    const auto first_file = written(*song, song->charts.front().id);
    const auto second_file = written(*song, song->charts.back().id);
    CHECK(count_lines(first_file, "#WAV") == 2);
    CHECK(count_lines(second_file, "#WAV") == 1);
    CHECK(second_file.find("snare.wav") == std::string::npos);
    // Imported slot numbers stay stable across the charts that keep them.
    CHECK(second_file.find("#WAV01 kick.wav") != std::string::npos);
}

TEST_CASE("an unnumbered sound never takes the slot an imported sound keeps",
          "[unit][format][bms][writer]") {
    const auto song = unnumbered_snare_first();
    REQUIRE(song);
    const auto both = written(*song, song->charts.back().id);
    const auto kick_only = written(*song, song->charts.at(1).id);
    CHECK(both.find("#WAV01 kick.wav") != std::string::npos);
    CHECK(both.find("#WAV02 snare.wav") != std::string::npos);
    CHECK(kick_only.find("#WAV01 kick.wav") != std::string::npos);
    CHECK(count_lines(kick_only, "#WAV") == 1);
}

TEST_CASE("legacy BMS source slots retain their native provenance spelling",
          "[unit][format][bms][writer]") {
    const auto spelling = GENERATE("11 slot 1 object 0Z", "03 slot 1 value A0",
                                   "08 slot 1 BPM0Z", "09 slot 1 STOPZZ");
    const auto slot = wormedit::bms_source_slot_t::from(
        spelling, wormedit::bms_source_slot_syntax_t::include_timing);
    REQUIRE(slot);
    CHECK(slot->slot == 1);
    CHECK(slot->to_text() == spelling);
}

TEST_CASE("legacy BMS branch slot edit preserves lowercase WAV and BMP source bytes",
          "[unit][format][bms][writer]") {
    constexpr std::string_view source = "#PLAYER 1\n#BPM 120\n#RANDOM 2\n#IF 1\n"
                                        "#wav0z click.wav\n#bmpzz frame.png\n"
                                        "#00011:0z\n#00004:zz\n#00003:6400\n#ENDIF\n#ENDRANDOM\n";
    auto imported = wormedit::parse_bms_legacy_witness(
        std::as_bytes(std::span{source.data(), source.size()}),
        {.lane_profile_id = "bme-7k-outside-scratch",
         .branch_choices = {{.control_source_order = 2, .selected_value = 1}}});
    REQUIRE(imported.value.song);
    auto& bpm = imported.value.song->charts.front().bpms.back();
    CHECK(bpm.provenance.source_field == "03 slot 0 value 64");
    bpm.beats_per_minute = {111, 1};
    const auto output = wormedit::write_bms_legacy_witness(*imported.value.song,
        {.preserve_unchanged_source = false, .output_encoding = wormedit::text_encoding_t::ascii});
    REQUIRE(output.value);
    auto expected = std::string(source);
    expected.replace(expected.find("6400"), 4, "6F00");
    CHECK(*output.value == expected);
}

TEST_CASE("BMS slot identity bounds both numeric and textual construction",
          "[unit][format][bms]") {
    using wormedit::bms_slot_t;
    using wormedit::bms36_case_policy_t;
    STATIC_CHECK(bms_slot_t::from("00")->is_zero());
    STATIC_CHECK(bms_slot_t::from("zz") == bms_slot_t::from(wormedit::bms_max_slot));
    STATIC_CHECK_FALSE(bms_slot_t::from(wormedit::bms_slot_count));
    STATIC_CHECK_FALSE(bms_slot_t::from("zZ", bms36_case_policy_t::uppercase_only));
    STATIC_CHECK_FALSE(bms_slot_t::from("0!"));
    STATIC_CHECK_FALSE(bms_slot_t::from("001"));
}
