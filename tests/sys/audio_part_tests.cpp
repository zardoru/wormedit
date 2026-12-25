#include "../support/temporary_directory.h"
#include "sys/audio/audio_source_registration.h"
#include "sys/audio/project_audio_sources.h"
#include "sys/project/output_group_export.h"

#include <wormedit/audio/decoder.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/sound_import.h>
#include <wormedit/formats/audio_part_files.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <source_location>
#include <vector>

using namespace wormedit;
namespace {

constexpr auto stem_name = "keysound-c4.ogg";

void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}

auto stem_file() -> std::filesystem::path {
    return std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio" / stem_name;
}

auto read_all(audio::decoder_t& decoder, std::uint64_t begin, std::size_t frames) -> std::vector<float> {
    std::vector<float> samples(frames * audio::output_channel_count);
    const auto read = decoder.read_at(begin, samples, frames);
    samples.resize(read.frames_read * audio::output_channel_count);
    return samples;
}

// A BMS chart that plays two slices of one recording.
struct sliced_project_t {
    test::temporary_directory_t folder = std::move(*test::temporary_directory_t::from());
    document_history_t history = document_history_t::from(chart());

    sliced_project_t() {
        std::filesystem::copy_file(stem_file(), folder.path() / stem_name);
        const auto& owner = *history.document.prepared_bms_programs.front();
        history.bms_edit_target = {.difficulty = owner.difficulty(),
                                   .chart = *owner.prepared().program.target_chart(owner.prepared().program.root())};
        const auto imported = apply_bulk_sound_import(history, slices());
        INFO((imported.diagnostics.empty() ? "applied" : imported.diagnostics.front().message));
        REQUIRE(imported.applied);
    }

    [[nodiscard]] static auto chart() -> song_document_t {
        const std::string source = "#PLAYER 1\n#TITLE t\n#BPM 120\n#WAV01 keysound-c4.ogg\n#00111:01\n";
        auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
                                      {.lane_profile_id = "bme-7k-outside-scratch"});
        REQUIRE(parsed.value.song);
        return std::move(*parsed.value.song);
    }

    [[nodiscard]] auto slices() const -> bulk_sound_import_action_t {
        const auto slice = [](std::string name, std::uint64_t begin, std::uint64_t end) {
            return bulk_sound_import_entry_t{.asset = {.source_path = "audio/lead-slices/" + name + ".wav",
                .part = audio_part_t{.file = stem_name, .begin_frame = begin, .end_frame = end},
                .name = name, .allocate_bms_identifier = true,
                .audio_stream = audio_stream_info_t{44'100, 2, end - begin, true}}};
        };
        return {.chart = history.document.read_charts().front()->id,
                .entries = {slice("lead_001", 0, 2'000), slice("lead_002", 2'000, 5'000)},
                .bgm_events = {{.row = 0, .entry = 0}, {.row = 240, .entry = 1}}};
    }

    [[nodiscard]] auto document() const -> const song_document_t& { return history.document; }
    [[nodiscard]] auto last() const -> const audio_asset_t& { return history.document.audio_assets.back(); }
};

} // namespace

TEST_CASE("A decoder opened on a range is that stretch and nothing else", "[unit][audio][audio-part]") {
    audio::decoder_t whole;
    REQUIRE(whole.open(stem_file()));
    audio::decoder_t part;
    REQUIRE(part.open_range(stem_file(), audio::decoder_range_t{2'000, 5'000}));

    check(part.info()->output_frame_count == 3'000 && part.info()->source_sample_rate == 44'100);
    check(read_all(part, 0, 3'000) == read_all(whole, 2'000, 3'000));
    check(read_all(part, 1'000, 500) == read_all(whole, 3'000, 500));

    // A read across the end stops there, although the file goes on.
    std::vector<float> samples(200);
    const auto tail = part.read_at(2'950, samples, 100);
    check(tail.frames_read == 50 && tail.status == audio::read_phase_t::end_of_stream);
    check(part.seek(3'000) && part.read_frames(samples, 100).frames_read == 0);
    check(!part.seek(3'001));

    std::string message;
    check(!part.open_range(stem_file(), audio::decoder_range_t{100'000'000, 100'000'010}, &message));
    check(!message.empty() && !part.is_open());
}

TEST_CASE("A slice survives saving and is refused without a file or a length", "[unit][audio][audio-part]") {
    const sliced_project_t project;
    const auto written = write_native_project(project.document());
    REQUIRE(written.value);
    const auto read = parse_native_project(*written.value);
    REQUIRE(read.value);
    check(read.value->audio_assets == project.document().audio_assets);

    auto broken = project.document();
    broken.audio_assets.back().part->end_frame = broken.audio_assets.back().part->begin_frame;
    check(!validate_document(broken).empty());
    broken.audio_assets.back().part = audio_part_t{.end_frame = 10};
    check(!validate_document(broken).empty());
}

TEST_CASE("Relinking one slice moves every slice of that file", "[unit][audio][audio-part]") {
    sliced_project_t project;
    const auto stem = project.document().audio_assets.front().source_path;
    REQUIRE(apply_resource_asset_relink(project.history, {.asset = project.last().id, .source_path = "moved/c4.ogg"}).applied);
    const auto& assets = project.document().audio_assets;
    check(assets.size() == 3);
    check(assets[1].part->file == "moved/c4.ogg" && assets[2].part->file == "moved/c4.ogg");
    check(assets[2].source_path == "audio/lead-slices/lead_002.wav");
    check(assets[0].source_path == stem);
}

TEST_CASE("Changing a slice's stretch registers it again", "[unit][audio][audio-part]") {
    sliced_project_t project;
    sys::project_audio_sources_t sources;
    REQUIRE(sources.reconcile(project.document(), project.folder.path()) == std::optional<std::size_t>{0});
    const auto slice = project.last().id;
    REQUIRE(sources.registry().binding(slice));
    check(sources.registry().binding(slice)->output_frame_count == 3'000);

    project.history.document.audio_assets.back().part->end_frame = 4'000;
    REQUIRE(sources.reconcile(project.document(), project.folder.path()) == std::optional<std::size_t>{0});
    check(sources.registry().binding(slice)->output_frame_count == 2'000);
    check(!sources.reconcile(project.document(), project.folder.path()));
}

TEST_CASE("Exporting a chart writes its slices and leaves the project folder alone", "[integration][audio][audio-part]") {
    sliced_project_t project;
    std::vector<std::uint64_t> exported_slices{2'000, 3'000};
    SECTION("all slices") {}
    SECTION("without a local one") {
        project.history.document.resources.back().is_exported = false;
        exported_slices.pop_back();
    }
    const output_group_t group{.name = "BMS", .family = format_family_t::bms,
        .charts = {project.document().read_charts().front()->id}, .relative_output_path = "exports"};
    const sys::output_group_export_request_t request{.document = project.document(),
        .plan = sys::output_group_export_plan_t::from(project.document(), group), .asset_base = project.folder.path()};
    const auto published = sys::run_output_group_export(request, {});
    INFO(published.message);
    REQUIRE(published.published);

    std::vector<std::uint64_t> lengths;
    for (const auto& entry : std::filesystem::directory_iterator(project.folder.path() / "exports" / "assets")) {
        audio::decoder_t decoder;
        REQUIRE(decoder.open(entry.path()));
        if (entry.path().extension() == ".wav") lengths.push_back(decoder.info()->output_frame_count);
    }
    std::ranges::sort(lengths);
    check(lengths == exported_slices);
    // The recording and the export; no folder for slices.
    check(std::ranges::distance(std::filesystem::directory_iterator(project.folder.path())) == 2);
}

TEST_CASE("Slice files go away with the song that names them", "[unit][audio][audio-part]") {
    const sliced_project_t project;
    const audio_part_file_options_t options{.source_directory = project.folder.path(), .parent = project.folder.path()};
    std::filesystem::path folder;
    {
        const auto files = song_with_part_files_t::from(project.document(), options);
        REQUIRE(files);
        folder = files->folder();
        const auto& slice = files->document().audio_assets.back();
        check(!slice.part && slice.source_path.is_relative());
        audio::decoder_t written;
        REQUIRE(written.open(project.folder.path() / slice.source_path));
        check(written.info()->output_frame_count == 3'000);
        check(project.last().part.has_value());
    }
    check(!std::filesystem::exists(folder));

    auto stop = std::stop_source{};
    stop.request_stop();
    check(!song_with_part_files_t::from(project.document(), {options.source_directory, options.parent, stop.get_token()}));
    // Only the recording is left.
    check(std::ranges::distance(std::filesystem::directory_iterator(project.folder.path())) == 1);
}
