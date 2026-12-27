#include "../support/temporary_directory.h"
#include "sys/project/output_group_export.h"

#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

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
    [[nodiscard]] auto ssc(const char* path) const -> output_group_t {
        return {.name = path, .family = format_family_t::stepmania, .charts = {song.charts.front().id},
                .destination_kind = output_destination_kind_t::file, .relative_output_path = path,
                .stepmania = stepmania_export_policy_t{}};
    }
    [[nodiscard]] auto easy() const -> output_group_t { return group({song.charts.front().id}); }
    [[nodiscard]] auto hard() const -> output_group_t { return group({song.charts.back().id}); }
    [[nodiscard]] auto export_with(const output_group_t& group) const -> sys::output_group_export_task_result_t {
        return run(sys::output_group_export_plan_t::from(song, group));
    }
    [[nodiscard]] auto run(sys::output_group_export_plan_t plan) const -> sys::output_group_export_task_result_t {
        return sys::run_output_group_export({.document = song, .plan = std::move(plan), .asset_base = root}, {});
    }
    // Answers the question of an export of `group`.
    [[nodiscard]] auto run_answered(const output_group_t& group, std::vector<std::filesystem::path> deleted) const
        -> sys::output_group_export_task_result_t {
        auto plan = sys::output_group_export_plan_t::from(song, group);
        plan.answer(std::move(deleted));
        return run(std::move(plan));
    }
    // As osu!'s editor does it.
    void save_in_osu(const std::string& chart) const {
        std::ofstream(root / "osu" / chart, std::ios::app) << "\n";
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
using paths_t = std::vector<std::filesystem::path>;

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

TEST_CASE("A renamed difficulty replaces its untouched chart without a question", "[integration][export][leftovers]") {
    osu_project_t project;
    project.publish(project.easy());
    project.song.charts.front().metadata.name = "Beginner";
    project.publish(project.easy());
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "beginner-1.osu", "song.mp3"});
}

namespace {
// A difficulty that was exported, saved in osu! and then renamed.
struct renamed_in_wormedit_t : osu_project_t {
    renamed_in_wormedit_t() {
        publish(easy());
        save_in_osu("easy-1.osu");
        song.charts.front().metadata.name = "Beginner";
    }
};
}

TEST_CASE("A renamed difficulty asks about the chart that osu! saved", "[integration][export][leftovers]") {
    const renamed_in_wormedit_t project;
    const auto asked = project.export_with(project.easy());
    CHECK(asked.confirmation_required);
    CHECK_FALSE(asked.published);
    CHECK(asked.detail.empty());
    CHECK(asked.leftover_charts == paths_t{"osu/easy-1.osu"});
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "easy-1.osu", "song.mp3"});
}

TEST_CASE("A chart that osu! saved can stay beside the renamed one", "[integration][export][leftovers]") {
    const renamed_in_wormedit_t project;
    CHECK(project.run_answered(project.easy(), {}).published);
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "beginner-1.osu", "easy-1.osu", "song.mp3"});
    // The question comes back, even though the export no longer knows that it once wrote the chart.
    CHECK(project.export_with(project.easy()).leftover_charts == paths_t{"osu/easy-1.osu"});
}

TEST_CASE("A chart that osu! saved can be deleted for the renamed one", "[integration][export][leftovers]") {
    const renamed_in_wormedit_t project;
    CHECK(project.run_answered(project.easy(), {"osu/easy-1.osu"}).published);
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "beginner-1.osu", "song.mp3"});
    CHECK(project.export_with(project.easy()).leftover_charts.empty());
}

TEST_CASE("An export deletes only leftover charts that it asked about", "[integration][export][leftovers]") {
    const osu_project_t project;
    project.publish(project.easy());
    std::ofstream(project.root / "osu/guest.osu") << "guest";
    std::ofstream(project.root / "osu/late.osu") << "late";
    std::ofstream(project.root / "osu/notes.txt") << "notes";
    std::ofstream(project.root / "osu/.hidden.osu") << "hidden";
    CHECK(project.export_with(project.easy()).leftover_charts == paths_t{"osu/guest.osu", "osu/late.osu"});
    // Neither the chart being written nor a file outside the question is deleted.
    CHECK(project.run_answered(project.easy(), {"osu/guest.osu", "osu/easy-1.osu", "osu/notes.txt"}).published);
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "easy-1.osu", "late.osu", "notes.txt", "song.mp3"});
}

TEST_CASE("A policy that does not ask keeps leftover charts and names them", "[integration][export][leftovers]") {
    const osu_project_t project;
    project.publish(project.easy());
    std::ofstream(project.root / "osu/guest.osu") << "guest";
    auto group = project.easy();
    group.existing_files = existing_files_policy_t::replace;
    const auto exported = project.export_with(group);
    CHECK(exported.published);
    CHECK(exported.message.contains("Another chart is still in the export folder: osu/guest.osu"));
    CHECK(text_of(project.root / "osu/guest.osu") == "guest");
}

TEST_CASE("Charts of the project's other targets are not leftovers", "[integration][export][leftovers]") {
    osu_project_t project;
    project.song.output_groups = {project.ssc("ssc/first.ssc"), project.ssc("ssc/second.ssc")};
    project.publish(project.song.output_groups[0]);
    project.publish(project.song.output_groups[1]);
    // A target that got another file name leaves its old chart behind.
    project.song.output_groups[0].relative_output_path = "ssc/renamed.ssc";
    const auto asked = project.export_with(project.song.output_groups[1]);
    CHECK(asked.detail == "ssc/second.ssc: ssc/second.ssc\n");
    CHECK(asked.leftover_charts == paths_t{"ssc/first.ssc"});
}

TEST_CASE("Exporting all targets does not ask about charts that the same run writes", "[integration][export][leftovers]") {
    osu_project_t project;
    std::filesystem::create_directories(project.root / "ssc");
    std::ofstream(project.root / "ssc/second.ssc") << "old";
    std::ofstream(project.root / "ssc/other.ssc") << "other";
    project.song.output_groups = {project.ssc("ssc/first.ssc"), project.ssc("ssc/second.ssc")};
    auto plan = sys::output_group_export_plan_t::from_all(project.song, project.song.output_groups);
    REQUIRE(plan);
    const auto asked = project.run(*plan);
    CHECK(asked.leftover_charts == paths_t{"ssc/other.ssc"});
    plan->answer(asked.leftover_charts);
    CHECK(project.run(*plan).published);
    CHECK(project.exported_files("ssc") == names_t{"assets/kick.wav", "assets/song.mp3", "first.ssc", "second.ssc"});
    CHECK(text_of(project.root / "ssc/second.ssc") != "old");
}

namespace {
// Two targets that write into the same folder, one for each difficulty.
struct shared_folder_t : osu_project_t {
    shared_folder_t() {
        song.output_groups = {easy(), hard()};
        song.output_groups.back().name = "osu! hard";
        publish(song.output_groups.front());
        publish(song.output_groups.back());
    }
};
const names_t both_charts{"assets/kick.wav", "easy-1.osu", "hard-1001.osu", "song.mp3"};
}

TEST_CASE("Targets with the same folder keep each other's charts", "[integration][export][shared-folder]") {
    const shared_folder_t project;
    CHECK(project.exported_files() == both_charts);
    for (const auto& group : project.song.output_groups) {
        CHECK(project.export_with(group).leftover_charts.empty());
        CHECK(project.run_answered(group, {}).published);
        CHECK(project.exported_files() == both_charts);
    }
}

TEST_CASE("A target does not ask about a chart of its folder that osu! saved for another target",
          "[integration][export][shared-folder]") {
    const shared_folder_t project;
    project.save_in_osu("hard-1001.osu");
    const auto saved = text_of(project.root / "osu/hard-1001.osu");
    CHECK(project.export_with(project.song.output_groups.front()).leftover_charts.empty());
    CHECK(project.run_answered(project.song.output_groups.front(), {}).published);
    CHECK(text_of(project.root / "osu/hard-1001.osu") == saved);
    // The other target still knows that the chart is not the one that it wrote.
    CHECK(project.export_with(project.song.output_groups.back()).detail.contains("changed since the last export"));
}

TEST_CASE("Targets with the same folder still replace their own renamed charts", "[integration][export][shared-folder]") {
    shared_folder_t project;
    project.song.charts.back().metadata.name = "Expert";
    // The new chart does not exist until its own target is exported.
    CHECK(project.run_answered(project.song.output_groups.front(), {}).published);
    CHECK(project.exported_files() == both_charts);
    project.publish(project.song.output_groups.back());
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "easy-1.osu", "expert-1001.osu", "song.mp3"});
}

TEST_CASE("A chart that no target of a shared folder has any more is removed", "[integration][export][shared-folder]") {
    shared_folder_t project;
    project.song.output_groups.back().charts = project.song.output_groups.front().charts;
    CHECK(project.run_answered(project.song.output_groups.front(), {}).published);
    CHECK(project.exported_files() == names_t{"assets/kick.wav", "easy-1.osu", "song.mp3"});
}

TEST_CASE("Replacing a chart that osu! saved needs a yes", "[integration][export][changed-charts]") {
    const osu_project_t project;
    auto group = project.easy();
    project.publish(group);
    const auto exported = text_of(project.root / "osu/easy-1.osu");
    project.save_in_osu("easy-1.osu");
    group.existing_files = GENERATE(existing_files_policy_t::ask, existing_files_policy_t::replace);
    const auto asked = project.export_with(group);
    CHECK(asked.confirmation_required);
    CHECK(asked.detail == "osu!: osu/easy-1.osu (changed since the last export)\n");
    CHECK(text_of(project.root / "osu/easy-1.osu") != exported);
    const auto answered = project.run_answered(group, {});
    INFO(answered.message);
    CHECK(answered.published);
    CHECK(text_of(project.root / "osu/easy-1.osu") == exported);
}

TEST_CASE("A target that always replaces does not ask about its unchanged charts", "[integration][export][changed-charts]") {
    const osu_project_t project;
    auto group = project.easy();
    group.existing_files = existing_files_policy_t::replace;
    project.publish(group);
    project.publish(group);
}
