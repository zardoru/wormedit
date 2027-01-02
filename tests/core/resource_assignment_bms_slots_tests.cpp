#include "resource_assignment_scenarios.h"
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/bms_slot.h>
#include <wormedit/core/natural_order.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::resource_assignment_fixture;

namespace {

auto wav_slot_song() -> song_document_t {
    auto song = assignment_song();
    song.audio_assets.front().stream = {48'000, 2, 48'000, true};
    song.resources[0].target_identities = {{format_family_t::bms, "01", "WAV"}};
    song.resources[0].sound_kind = sound_kind_t::keysound;
    song.resources[0].tags = {"kick"};
    song.resources[0].sound_group = sound_group_id_t{7};
    song.resources[1].asset = song.resources[0].asset;
    song.resources[1].target_identities = {{format_family_t::bms, "02", "WAV"}};
    song.sound_groups = {{.id = sound_group_id_t{7}, .name = "Drums"}};
    song.charts.front().semantic_layers = {
        {.id = layer_id_t{8}, .name = "Accent", .color = {255, 128, 0, 255}}};
    song.charts.front().sound_layer_defaults = {
        {.resource = resource_id_t{1}, .layers = {layer_id_t{8}}}};
    REQUIRE(validate_document(song).empty());
    return song;
}

auto wav_slot_import(std::string_view path, std::string name)
    -> import_resource_asset_action_t {
    return {.source_path = std::filesystem::path{TEST_ROOT} / std::filesystem::path{path},
            .role = resource_role_t::sample,
            .name = std::move(name),
            .audio_stream = audio_stream_info_t{48'000, 2, 48'000, true}};
}

auto same_target_identities(const std::vector<target_resource_identity_t>& left,
                            const std::vector<target_resource_identity_t>& right) -> bool {
    return left.size() == right.size() && std::ranges::equal(left, right, [](const auto& a,
                                                                               const auto& b) {
        return a.family == b.family && a.identifier == b.identifier &&
               a.namespace_name == b.namespace_name;
    });
}

auto make_subset_renumber_history() -> document_history_t {
    auto song = assignment_song();
    song.resources[0].name = "snd10";
    song.resources[1].name = "snd2";
    song.resources[0].target_identities = {{format_family_t::bms, "01", "WAV"}};
    song.resources[1].target_identities = {{format_family_t::bms, "04", "WAV"}};
    song.resources[4].target_identities = {{format_family_t::bms, "05", "WAV"}};
    auto history = document_history_t::from(std::move(song));
    static_cast<void>(apply_bms_identifier_renumber(history,
        {.name_space = "WAV", .resources = {resource_id_t{1}, resource_id_t{2}}}));
    return history;
}

auto subset_identifiers(const document_history_t& history) -> std::vector<std::string> {
    std::vector<std::string> identifiers;
    for (const auto name : {std::string_view{"snd2"}, std::string_view{"snd10"}}) {
        const auto item = std::ranges::find(history.document.resources, name,
                                            &resource_entry_t::name);
        if (item == history.document.resources.end() || item->target_identities.empty()) return {};
        identifiers.push_back(item->target_identities.front().identifier);
    }
    return identifiers;
}

void check_renumber_rejection(document_history_t& history,
                              std::vector<resource_id_t> ids,
                              const std::vector<std::string>& names_before,
                              std::uint64_t revision) {
    const auto result = apply_bms_identifier_renumber(history,
        {.name_space = "WAV", .resources = std::move(ids)});
    CHECK_FALSE(result);
    CHECK(history.document.resources[0].name == names_before[0]);
    CHECK(history.document.resources[1].name == names_before[1]);
    CHECK(history.document.revision == revision);
    CHECK(history.undo.empty());
}

struct renumbered_bms_fixture_t {
    document_history_t history;
    resource_id_t note_resource;
    object_id_t note_id;
};

auto make_renumbered_bms_fixture() -> std::optional<renumbered_bms_fixture_t> {
    const std::string source =
        "#PLAYER 1\n#TITLE IDs\n#WAV01 snd10.wav\n#WAV02 snd2.wav\n#00011:01\n";
    const auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    if (!parsed.value.song || parsed.value.song->read_charts().empty() || parsed.value.song->read_charts().front()->measures.empty() ||
        parsed.value.song->read_charts().front()->measures.front().notes.empty()) return std::nullopt;
    auto history = document_history_t::from(*parsed.value.song);
    const auto& note = history.document.read_charts().front()->measures.front().notes.front();
    if (!note.sound) return std::nullopt;
    const auto resource = *note.sound;
    const auto object = note.id;
    if (!apply_bms_identifier_renumber(history,
                                       {.name_space = "WAV"})) return std::nullopt;
    return renumbered_bms_fixture_t{std::move(history), resource, object};
}

} // namespace

TEST_CASE("BMS identifier runs skip undersized holes and capacity counts free ranges",
          "[unit][core][resources][bms-identifiers]") {
    auto song = assignment_song();
    song.resources.front().target_identities = {{format_family_t::bms, "01", "WAV"},
                                                {format_family_t::bms, "02", "WAV"},
                                                {format_family_t::bms, "03", "WAV"},
                                                {format_family_t::bms, "04", "WAV"},
                                                {format_family_t::bms, "05", "WAV"},
                                                {format_family_t::bms, "06", "WAV"},
                                                {format_family_t::bms, "07", "WAV"},
                                                {format_family_t::bms, "08", "WAV"}};
    song.resources[1].target_identities = {{format_family_t::bms, "0C", "WAV"}};
    const auto run = find_bms_identifier_run(song, "WAV", 5);
    REQUIRE(run);
    CHECK(*run == std::vector<std::string>{"0D", "0E", "0F", "0G", "0H"});
    const auto capacity = bms_identifier_capacity(song, bms_resource_namespace_t::wav);
    CHECK(capacity.used == 9);
    CHECK(capacity.total == 1'295);
    CHECK(capacity.largest_free_run > 5);
}

TEST_CASE("next free BMS slot searches forward, wraps past ZZ and reports a full namespace",
          "[unit][core][resources][bms-identifiers]") {
    using ns_t = bms_resource_namespace_t;
    const auto name_space = GENERATE(ns_t::wav, ns_t::bmp);
    const auto* label = name_space == ns_t::wav ? "WAV" : "BMP";
    const auto* other = name_space == ns_t::wav ? "BMP" : "WAV";
    CAPTURE(label);
    auto song = assignment_song();
    CHECK(find_next_free_bms_slot(song, nullptr, name_space, std::nullopt) == bms_slot_t::from("01"));
    auto& identities = song.resources.front().target_identities;
    identities = {{format_family_t::bms, "03", other}};
    for (const auto* code : {"01", "02", "04", "ZZ"})
        identities.push_back({format_family_t::bms, code, label});
    constexpr std::pair<std::string_view, std::string_view> cases[]{
        {"00", "03"}, {"01", "03"}, {"03", "05"}, {"ZY", "03"}, {"ZZ", "03"}};
    for (const auto& [start, expected] : cases)
        CHECK(find_next_free_bms_slot(song, nullptr, name_space, bms_slot_t::from(start)) == bms_slot_t::from(expected));
    CHECK(find_next_free_bms_slot(song, nullptr, name_space, bms_slot_t::from(99'999)) == bms_slot_t::from("03"));
    for (std::size_t value = 1; value <= bms_max_slot; ++value)
        identities.push_back({format_family_t::bms, bms_slot_t::from(value)->to_text(), label});
    CHECK_FALSE(find_next_free_bms_slot(song, nullptr, name_space, bms_slot_t::from("07")));
}

TEST_CASE("lowercase BMS base-36 aliases occupy their uppercase namespace ID",
          "[unit][core][resources][bms-identifiers]") {
    auto song = assignment_song();
    for (std::size_t value = 1; value < 10; ++value)
        song.resources.front().target_identities.push_back(
            {format_family_t::bms, std::string{"0"} + "123456789"[value - 1], "WAV"});
    song.resources.front().target_identities.push_back({format_family_t::bms, "0a", "WAV"});
    const auto capacity = bms_identifier_capacity(song, bms_resource_namespace_t::wav);
    CHECK(capacity.used == 10);
    CHECK(capacity.total == 1'295);
    CHECK(find_bms_identifier_run(song, "WAV", 1) ==
          std::optional<std::vector<std::string>>{{"0B"}});
}

TEST_CASE("BMS identifier renumber packs a natural-name subset atomically and undoes",
          "[unit][core][resources][bms-identifiers]") {
    const auto history = make_subset_renumber_history();
    CHECK(subset_identifiers(history) == std::vector<std::string>{"01", "02"});
    CHECK(history.document.resources[4].target_identities.front().identifier == "05");
}

TEST_CASE("BMS subset renumber is one undo step",
          "[unit][core][resources][bms-identifiers]") {
    auto history = make_subset_renumber_history();
    REQUIRE(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    const auto first = std::ranges::find(history.document.resources, resource_id_t{1},
                                         &resource_entry_t::id);
    REQUIRE(first != history.document.resources.end());
    CHECK(first->target_identities.front().identifier == "01");
}

TEST_CASE("BMS all-kind renumber includes BGM-only resources and leaves notes intact",
          "[unit][core][resources][bms-identifiers]") {
    auto song = assignment_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    song.resources[0].name = "snd10";
    song.resources[0].target_identities = {{format_family_t::bms, "07", "WAV"}};
    song.resources[1].name = "snd2";
    song.resources[1].roles = {resource_role_t::bgm};
    song.resources[1].target_identities = {{format_family_t::bms, "09", "WAV"}};
    song.resources[4].roles = {resource_role_t::preview};
    auto history = document_history_t::from(std::move(song));
    const auto result = apply_bms_identifier_renumber(history,
        {.name_space = "WAV"});
    REQUIRE(result);
    const auto snd10 = std::ranges::find(history.document.resources, std::string{"snd10"},
                                         &resource_entry_t::name);
    const auto snd2 = std::ranges::find(history.document.resources, std::string{"snd2"},
                                        &resource_entry_t::name);
    REQUIRE(snd10 != history.document.resources.end());
    REQUIRE(snd2 != history.document.resources.end());
    CHECK(snd2->target_identities.front().identifier == "01");
    CHECK(snd10->target_identities.front().identifier == "02");
    CHECK(history.document.charts.front().measures.front().notes.front().id == object_id_t{10});
}

TEST_CASE("BMS export applies renumbered IDs while preserving note resource links",
          "[unit][core][resources][bms-identifiers]") {
    const auto fixture = make_renumbered_bms_fixture();
    REQUIRE(fixture);
    const auto& history = fixture->history;
    CHECK(history.document.read_charts().front()->measures.front().notes.front().sound ==
          std::optional<resource_id_t>{fixture->note_resource});
    CHECK(history.document.read_charts().front()->measures.front().notes.front().id == fixture->note_id);
}

TEST_CASE("BMS export writes the natural renumbered resource IDs",
          "[unit][core][resources][bms-identifiers]") {
    const auto fixture = make_renumbered_bms_fixture();
    REQUIRE(fixture);
    const auto exported = write_bms(fixture->history.document);
    REQUIRE(exported.value);
    CHECK(exported.value->find("#WAV01 snd2.wav") != std::string::npos);
    CHECK(exported.value->find("#WAV02 snd10.wav") != std::string::npos);
    CHECK(exported.value->find("#00011:02") != std::string::npos);
}

TEST_CASE("BMS renumber rejects unknown and duplicate selections atomically",
          "[unit][core][resources][bms-identifiers]") {
    auto history = document_history_t::from(assignment_song());
    const auto revision = history.document.revision;
    const auto names_before = std::vector<std::string>{history.document.resources[0].name,
                                                       history.document.resources[1].name};
    check_renumber_rejection(history, {resource_id_t{999}}, names_before, revision);
    check_renumber_rejection(history, {resource_id_t{1}, resource_id_t{1}},
                             names_before, revision);
}

TEST_CASE("explicit BMS WAV assignment creates a resource at the chosen empty slot",
          "[unit][core][resources][bms-wav-slots]") {
    auto history = document_history_t::from(assignment_song());
    const auto old_resources = history.document.resources.size();
    const auto old_assets = history.document.audio_assets.size();
    const auto result = apply_bms_wav_slot_assignment(
        history,
        {.identifier = "0a", .imported_file = wav_slot_import("empty-slot.wav", "Empty slot")});
    check_wav_slot(static_cast<bool>(result));
    check_wav_slot(history.document.resources.size() == old_resources + 1);
    check_wav_slot(history.document.audio_assets.size() == old_assets + 1);
    const auto& added = history.document.resources.back();
    check_wav_slot(added.id == resource_id_t{6});
    check_wav_slot(added.asset == history.document.audio_assets.back().id);
    check_wav_slot(added.target_identities.size() == 1);
    check_wav_slot(added.target_identities.front().identifier == "0A");
    check_wav_slot(added.target_identities.front().namespace_name == "WAV");
    check_wav_slot(history.undo.size() == 1);
    check_wav_slot(static_cast<bool>(undo_document_command(history)));
    check_wav_slot(history.document.resources.size() == old_resources);
    check_wav_slot(history.document.audio_assets.size() == old_assets);
    check_wav_slot(static_cast<bool>(redo_document_command(history)));
    check_wav_slot(history.document.resources.back().target_identities.front().identifier == "0A");
}

TEST_CASE("confirmed BMS WAV replacement preserves resource identity and references",
          "[unit][core][resources][bms-wav-slots]") {
    auto history = document_history_t::from(wav_slot_song());
    const auto original = history.document;
    const auto old_asset = history.document.resources.front().asset;
    const auto result = apply_bms_wav_slot_assignment(
        history,
        {.identifier = "01", .imported_file = wav_slot_import("replacement.wav", "Replacement"),
         .confirm_replacement = true});
    check_wav_slot(static_cast<bool>(result));
    const auto& replaced = history.document.resources.front();
    const auto replacement_asset = replaced.asset;
    check_wav_slot(replaced.id == original.resources.front().id);
    check_wav_slot(replaced.asset != old_asset);
    check_wav_slot(replaced.name == "Replacement");
    check_wav_slot(replaced.roles == original.resources.front().roles);
    check_wav_slot(same_target_identities(replaced.target_identities,
                                          original.resources.front().target_identities));
    check_wav_slot(replaced.sound_kind == original.resources.front().sound_kind);
    check_wav_slot(replaced.tags == original.resources.front().tags);
    check_wav_slot(replaced.sound_group == original.resources.front().sound_group);
    check_wav_slot(history.document.resources[1].asset == old_asset);
    check_wav_slot(same_target_identities(history.document.resources[1].target_identities,
                                          original.resources[1].target_identities));
    check_wav_slot(history.document.audio_assets.front().id == original.audio_assets.front().id);
    check_wav_slot(history.document.audio_assets.front().source_path ==
                   original.audio_assets.front().source_path);
    check_wav_slot(history.document.audio_assets.front().stream.sample_rate ==
                   original.audio_assets.front().stream.sample_rate);
    check_wav_slot(history.document.charts.front().sound_layer_defaults ==
                   original.charts.front().sound_layer_defaults);
    check_wav_slot(history.document.charts.front().measures.front().notes.front().sound ==
                   original.charts.front().measures.front().notes.front().sound);
    check_wav_slot(history.document.charts.front().measures.front().bgm_events.front().sound ==
                   original.charts.front().measures.front().bgm_events.front().sound);
    check_wav_slot(history.undo.size() == 1);
    check_wav_slot(static_cast<bool>(undo_document_command(history)));
    check_wav_slot(history.document.resources.front().id == original.resources.front().id);
    check_wav_slot(history.document.resources.front().asset == original.resources.front().asset);
    check_wav_slot(same_target_identities(history.document.resources.front().target_identities,
                                          original.resources.front().target_identities));
    check_wav_slot(static_cast<bool>(redo_document_command(history)));
    check_wav_slot(history.document.resources.front().asset == replacement_asset);
}

TEST_CASE("BMS WAV assignment rejects reserved, invalid and unconfirmed requests atomically",
          "[unit][core][resources][bms-wav-slots]") {
    auto history = document_history_t::from(wav_slot_song());
    const auto original = history.document;
    auto attempt = [&](std::string id, bool confirm = false) {
        return apply_bms_wav_slot_assignment(history,
            {.identifier = std::move(id), .imported_file = wav_slot_import("reject.wav", "Reject"),
             .confirm_replacement = confirm});
    };
    check_wav_slot(!attempt("00", true));
    check_wav_slot(!attempt("0?", true));
    check_wav_slot(!attempt("100", true));
    check_wav_slot(!attempt("01"));
    auto relative_import = wav_slot_import("relative.wav", "Reject");
    relative_import.source_path = "relative.wav";
    check_wav_slot(!apply_bms_wav_slot_assignment(history,
        {.identifier = "03", .imported_file = relative_import}));
    auto invalid_probe = wav_slot_import("invalid-probe.wav", "Reject");
    invalid_probe.audio_stream->sample_rate = 0;
    check_wav_slot(!apply_bms_wav_slot_assignment(history,
        {.identifier = "03", .imported_file = invalid_probe}));
    check_wav_slot(history.document.resources.size() == original.resources.size());
    check_wav_slot(history.document.resources.front().asset == original.resources.front().asset);
    check_wav_slot(same_target_identities(history.document.resources.front().target_identities,
                                          original.resources.front().target_identities));
    check_wav_slot(history.document.audio_assets.size() == original.audio_assets.size());
    check_wav_slot(history.document.audio_assets.front().source_path ==
                   original.audio_assets.front().source_path);
    check_wav_slot(history.document.revision == original.revision);
    check_wav_slot(history.undo.empty());
}

TEST_CASE("explicit WAV slot assignment matches canonical namespace casing",
          "[unit][core][resources][bms-wav-slots]") {
    auto song = wav_slot_song();
    song.resources.front().target_identities.front().namespace_name = "wav";
    auto history = document_history_t::from(std::move(song));
    const auto result = apply_bms_wav_slot_assignment(
        history,
        {.identifier = "01", .imported_file = wav_slot_import("case-fold.wav", "Case fold")});
    check_wav_slot(!result);
    check_wav_slot(history.document.resources.front().asset == asset_id_t{1});
    check_wav_slot(history.undo.empty());
}

TEST_CASE("BMS WAV slot batches use natural filename order and one undo step",
          "[unit][core][resources][bms-wav-slots]") {
    auto history = document_history_t::from(assignment_song());
    const auto revision = history.document.revision;
    const auto result = apply_bms_wav_slot_batch_assignment(history,
        {.first_identifier = "0Z",
         .imported_files = {wav_slot_import("/b/snd10.wav", "ten"),
                            wav_slot_import("/a/snd2.wav", "two"),
                            wav_slot_import("/z/snd1.wav", "one")}});
    REQUIRE(result);
    REQUIRE(history.undo.size() == 1);
    REQUIRE(history.document.resources.size() == 8);
    const auto find_import = [&](std::string_view name) -> const resource_entry_t* {
        const auto item = std::ranges::find(history.document.resources, name,
                                              &resource_entry_t::name);
        return item == history.document.resources.end() ? nullptr : &*item;
    };
    const auto* one = find_import("one");
    const auto* two = find_import("two");
    const auto* ten = find_import("ten");
    REQUIRE(one);
    REQUIRE(two);
    REQUIRE(ten);
    CHECK(one->target_identities.front().identifier == "0Z");
    CHECK(two->target_identities.front().identifier == "10");
    CHECK(ten->target_identities.front().identifier == "11");
    CHECK(history.document.resources[0].id == resource_id_t{1});
    CHECK(history.document.resources[0].asset == asset_id_t{1});
    REQUIRE(undo_document_command(history));
    CHECK(history.document.resources.size() == 5);
    CHECK(history.document.audio_assets.size() == 3);
    REQUIRE(redo_document_command(history));
    CHECK(history.document.resources.size() == 8);
}

TEST_CASE("BMS WAV slot batches replace occupied resources only when confirmed",
          "[unit][core][resources][bms-wav-slots]") {
    auto history = document_history_t::from(wav_slot_song());
    const auto before = history.document;
    const auto unconfirmed = apply_bms_wav_slot_batch_assignment(history,
        {.first_identifier = "01",
         .imported_files = {wav_slot_import("replace.wav", "Replacement")}});
    CHECK_FALSE(unconfirmed);
    CHECK(history.document.revision == before.revision);
    CHECK(history.document.resources.front().asset == before.resources.front().asset);
    const auto applied = apply_bms_wav_slot_batch_assignment(history,
        {.first_identifier = "01",
         .imported_files = {wav_slot_import("replace.wav", "Replacement")},
         .confirm_replacements = true});
    REQUIRE(applied);
    const auto& replaced = history.document.resources.front();
    CHECK(replaced.id == before.resources.front().id);
    CHECK(replaced.asset != before.resources.front().asset);
    CHECK(replaced.name == "Replacement");
    CHECK(replaced.sound_kind == before.resources.front().sound_kind);
    CHECK(replaced.tags == before.resources.front().tags);
    CHECK(replaced.sound_group == before.resources.front().sound_group);
    CHECK(same_target_identities(replaced.target_identities,
                                 before.resources.front().target_identities));
    CHECK(history.document.charts.front().measures.front().notes.front().sound ==
          before.charts.front().measures.front().notes.front().sound);
    CHECK(history.document.charts.front().sound_layer_defaults ==
          before.charts.front().sound_layer_defaults);
    CHECK(history.undo.size() == 1);
}

TEST_CASE("BMS WAV slot batch rejection leaves document and history untouched",
          "[unit][core][resources][bms-wav-slots]") {
    auto history = document_history_t::from(wav_slot_song());
    const auto before = history.document;
    const auto try_batch = [&](std::string first, std::vector<import_resource_asset_action_t> files,
                               bool confirm = true) {
        return apply_bms_wav_slot_batch_assignment(history,
            {.first_identifier = std::move(first), .imported_files = std::move(files),
             .confirm_replacements = confirm});
    };
    CHECK_FALSE(try_batch("00", {wav_slot_import("x.wav", "X")}));
    CHECK_FALSE(try_batch("ZZ", {wav_slot_import("x.wav", "X"),
                                  wav_slot_import("y.wav", "Y")}));
    CHECK_FALSE(try_batch("03", {wav_slot_import("same.wav", "X"),
                                  wav_slot_import("same.wav", "Y")}));
    auto invalid = wav_slot_import("invalid.wav", "Invalid");
    invalid.audio_stream->sample_rate = 0;
    CHECK_FALSE(try_batch("03", {invalid}));
    CHECK(history.document.revision == before.revision);
    CHECK(history.document.resources.size() == before.resources.size());
    CHECK(history.document.audio_assets.size() == before.audio_assets.size());
    CHECK(history.document.resources.front().asset == before.resources.front().asset);
    CHECK(same_target_identities(history.document.resources.front().target_identities,
                                 before.resources.front().target_identities));
    CHECK(history.undo.empty());
}

TEST_CASE("BMS WAV slot batches cross a base-36 digit boundary with one-step undo and redo",
          "[unit][core][resources][bms-wav-slots]") {
    auto history = document_history_t::from(assignment_song());
    const auto original_resources = history.document.resources.size();
    const auto original_assets = history.document.audio_assets.size();
    auto files = std::vector<import_resource_asset_action_t>{};
    // 36 files from 01 is the smallest batch that carries into the next base-36 digit.
    files.reserve(36);
    for (std::size_t index = 0; index < 36; ++index) {
        files.push_back(wav_slot_import("batch" + std::to_string(index) + ".wav",
                                        "Batch " + std::to_string(index)));
    }
    const auto result = apply_bms_wav_slot_batch_assignment(history,
        {.first_identifier = "01", .imported_files = std::move(files)});
    REQUIRE(result);
    CHECK(history.undo.size() == 1);
    CHECK(history.document.resources.size() == original_resources + 36);
    CHECK(history.document.audio_assets.size() == original_assets + 36);
    CHECK(history.document.resources.back().target_identities.front().identifier == "10");
    REQUIRE(undo_document_command(history));
    CHECK(history.document.resources.size() == original_resources);
    CHECK(history.document.audio_assets.size() == original_assets);
    REQUIRE(redo_document_command(history));
    CHECK(history.undo.size() == 1);
    CHECK(history.document.resources.size() == original_resources + 36);
    CHECK(history.document.audio_assets.size() == original_assets + 36);
    CHECK(history.document.resources.back().target_identities.front().identifier == "10");
}

TEST_CASE("Scoped WAV replacement preserves a shared resource in another difficulty",
          "[core][resources][bms-public-cutover]") {
    const std::string source = "#BPM 120\n#WAV0A old.wav\n#00011:0A\n";
    const auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    check_wav_slot(parsed.value.song.has_value());
    auto history = document_history_t::from(*parsed.value.song);
    const auto first = history.document.read_charts().front()->id;
    const auto shared = history.document.resources.front().id;
    const auto old_asset = history.document.resources.front().asset;
    const auto duplicated = apply_duplicate_chart_command(history, first);
    check_wav_slot(duplicated.payload.chart.has_value());
    const auto second = *duplicated.payload.chart;
    const auto* owner = history.document.find_bms_program(first);
    const auto selected = owner->prepared().program.target_chart(owner->prepared().program.root());
    check_wav_slot(selected.has_value());
    history.bms_edit_target = {.difficulty = first, .chart = *selected};
    const auto revision = history.document.revision;
    check_wav_slot(!apply_bms_wav_slot_assignment(history,
        {.identifier = "0a", .imported_file = wav_slot_import("replacement.wav", "New sound")}));
    check_wav_slot(history.document.revision == revision);
    const auto replaced = apply_bms_wav_slot_assignment(history,
        {.identifier = "0a", .imported_file = wav_slot_import("replacement.wav", "New sound"),
         .confirm_replacement = true});
    check_wav_slot(replaced.applied);
    const auto replacement = history.document.read_chart(first)->measures.front().notes.front().sound;
    check_wav_slot(replacement.has_value() && *replacement != shared);
    check_wav_slot(history.document.resources.front().asset == old_asset);
    check_wav_slot(history.document.read_chart(second)->measures.front().notes.front().sound == shared);
    check_wav_slot(undo_document_command(history));
    check_wav_slot(history.document.read_chart(first)->measures.front().notes.front().sound == shared);
    check_wav_slot(redo_document_command(history));
    check_wav_slot(history.document.read_chart(first)->measures.front().notes.front().sound == replacement);
    check_wav_slot(history.document.read_chart(second)->measures.front().notes.front().sound == shared);
}
