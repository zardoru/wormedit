#include "../support/temporary_directory.h"
#include "sys/project/output_group_export.h"

#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What happens to an exported osu! folder when osu!'s editor, or anything else, writes into it.
using namespace wormedit;
namespace {

auto text_of(const std::filesystem::path& path) -> std::string {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// A project with two difficulties, a song and a hitsound, saved with its files in assets/.
struct osu_project_t {
    test::temporary_directory_t folder = std::move(*test::temporary_directory_t::from());
    std::filesystem::path root = folder.path();
    song_document_t song = open_song();

    [[nodiscard]] auto open_song() const -> song_document_t {
        std::filesystem::create_directories(root / "assets");
        std::ofstream(root / "assets/song.mp3") << "song bytes";
        std::ofstream(root / "assets/kick.wav") << "kick bytes";
        const std::string text = "osu file format v14\n[General]\nMode:3\nAudioFilename:assets/song.mp3\n"
            "[Metadata]\nTitle:Song\nArtist:Test\nVersion:Easy\n[Difficulty]\nCircleSize:4\n"
            "[TimingPoints]\n0,500,4,1,0,100,1,0\n[HitObjects]\n64,192,500,1,0,0:0:0:0:assets/kick.wav\n";
        auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span{text}), {.asset_base_directory = root});
        REQUIRE(parsed.value);
        auto result = std::move(*parsed.value);
        auto hard = result.charts.front();
        hard.id = chart_id_t{hard.id.value + 1000};
        hard.metadata.name = "Hard";
        result.charts.push_back(std::move(hard));
        return result;
    }

    [[nodiscard]] auto group(std::vector<chart_id_t> charts) const -> output_group_t {
        return {.name = "osu!", .family = format_family_t::osu_mania, .charts = std::move(charts),
                .relative_output_path = "osu"};
    }
    [[nodiscard]] auto easy() const -> output_group_t { return group({song.charts.front().id}); }
    [[nodiscard]] auto hard() const -> output_group_t { return group({song.charts.back().id}); }
    [[nodiscard]] auto export_with(const output_group_t& group) const -> sys::output_group_export_task_result_t {
        return run(sys::output_group_export_plan_t::from(song, group));
    }
    [[nodiscard]] auto run(sys::output_group_export_plan_t plan) const -> sys::output_group_export_task_result_t {
        return sys::run_output_group_export({.document = song, .plan = std::move(plan), .asset_base = root}, {});
    }
    void publish(const output_group_t& group) const {
        const auto exported = export_with(group);
        INFO(exported.message);
        REQUIRE(exported.published);
    }
    // Everything in the export folder except hidden bookkeeping.
    [[nodiscard]] auto exported_files(const char* folder = "osu") const -> std::vector<std::string> {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root / folder))
            if (entry.is_regular_file() && !entry.path().filename().string().starts_with("."))
                names.push_back(entry.path().lexically_relative(root / folder).generic_string());
        std::ranges::sort(names);
        return names;
    }
};

using names_t = std::vector<std::string>;

} // namespace

// osu!'s editor drops the folder from AudioFilename when it saves a chart.
TEST_CASE("An osu! export puts the song beside the chart and other sounds in assets", "[integration][export][osu]") {
    const osu_project_t project;
    project.publish(project.easy());
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "easy-1.osu", "song.mp3"});
    CHECK(text_of(project.root / "osu/song.mp3") == "song bytes");
    const auto chart = text_of(project.root / "osu/easy-1.osu");
    INFO(chart);
    CHECK(chart.contains("AudioFilename: song.mp3\n"));
    CHECK(chart.contains("assets/kick.wav"));
}

TEST_CASE("Exporting an osu! chart again does not ask to replace the song", "[integration][export][osu]") {
    const osu_project_t project;
    project.publish(project.easy());
    const auto asked = project.export_with(project.easy());
    CHECK(asked.confirmation_required);
    CHECK(asked.detail == "osu!: osu/easy-1.osu\n");
}

TEST_CASE("An osu! export keeps another file that has the song's name", "[integration][export][osu]") {
    const osu_project_t project;
    std::filesystem::create_directories(project.root / "osu");
    std::ofstream(project.root / "osu/song.mp3") << "other bytes";
    project.publish(project.easy());
    CHECK(text_of(project.root / "osu/song.mp3") == "other bytes");
    const auto music = std::ranges::find_if(project.song.resources, [](const auto& resource) {
        return resource.has_role(resource_role_t::music);
    });
    REQUIRE(music != project.song.resources.end());
    const auto name = std::to_string(music->asset.value) + "-song.mp3";
    CHECK(text_of(project.root / "osu" / name) == "song bytes");
    CHECK(text_of(project.root / "osu/easy-1.osu").contains("AudioFilename: " + name + "\n"));
}

TEST_CASE("The song that one osu! difficulty names goes beside its chart", "[integration][export][osu]") {
    osu_project_t project;
    std::ofstream(project.root / "assets/remix.mp3") << "remix bytes";
    project.song.audio_assets.push_back({.id = asset_id_t{900}, .source_path = "assets/remix.mp3"});
    project.song.charts.back().metadata.overrides.value(inherited_metadata_field_t::music) = "assets/remix.mp3";
    project.publish(project.hard());
    CHECK(text_of(project.root / "osu/remix.mp3") == "remix bytes");
    CHECK(text_of(project.root / "osu/hard-1001.osu").contains("AudioFilename: remix.mp3\n"));
}

TEST_CASE("Copying the song into an osu! export folder by hand is what the export uses", "[integration][export][osu]") {
    const osu_project_t project;
    const auto group = project.easy();
    const auto music = std::ranges::find_if(project.song.resources, [](const auto& resource) {
        return resource.has_role(resource_role_t::music);
    });
    REQUIRE(music != project.song.resources.end());
    const auto copied = create_export_asset_copy({.project_directory = project.root,
        .source_path = "assets/song.mp3", .relative_output_path = group.relative_output_path,
        .asset = music->asset, .folder = export_asset_folder(project.song, group, music->asset)});
    REQUIRE(copied);
    CHECK(copied->relative_path == "osu/song.mp3");
    const auto staged = discover_staged_export_assets(project.song, group, project.root);
    REQUIRE(staged);
    REQUIRE(staged->size() == 1);
    CHECK(staged->front().relative_path == "song.mp3");
}

TEST_CASE("Only osu! wants the song beside the chart", "[unit][export][osu]") {
    const osu_project_t project;
    const auto music = project.song.resources.front().asset;
    auto group = project.easy();
    group.family = format_family_t::stepmania;
    CHECK(export_asset_folder(project.song, group, music) == "assets");
    CHECK(export_song_folder(format_family_t::bms) == "assets");
    CHECK(export_song_folder(format_family_t::osu_mania).empty());
}
