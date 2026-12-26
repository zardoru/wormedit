#include "../support/temporary_directory.h"
#include "sys/project/output_group_export.h"
#include "sys/project/project_open.h"
#include "sys/project/project_save_paths.h"

#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/sound_import.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_all.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit;
namespace {

constexpr auto title_in_cp932 = "\x8B\xC8"; // 曲
constexpr auto title_in_utf8 = "\xE6\x9B\xB2";

auto sound_file() -> std::filesystem::path {
    return std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio" / "keysound-c4.ogg";
}

auto text_of(const std::filesystem::path& path) -> std::string {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// A song of somebody else, and a project made from its chart: in a folder of its own, or in the song's.
struct sabun_t {
    test::temporary_directory_t folder = std::move(*test::temporary_directory_t::from());
    std::filesystem::path project;
    document_history_t history;

    explicit sabun_t(std::string_view project_folder = "project")
        : project(folder.path() / project_folder), history(document_history_t::from(open_song())) {
        history = document_history_t::from(saved(folder.path() / "song"));
    }

    // The chart says .wav for files that are .ogg, as many songs do.
    [[nodiscard]] auto open_song() const -> song_document_t {
        const auto song = folder.path() / "song";
        std::filesystem::create_directories(song / "snd");
        std::filesystem::create_directories(project);
        std::filesystem::copy_file(sound_file(), song / "kick.ogg");
        std::filesystem::copy_file(sound_file(), song / "snd" / "kick.ogg");
        std::ofstream(song / "normal.bms", std::ios::binary)
            << "#PLAYER 1\n#TITLE " << title_in_cp932 << "\n#BPM 120\n#WAV01 kick.wav\n#WAV02 snd\\kick.wav\n"
            << "#WAV03 gone.wav\n#00111:01020300\n";
        auto opened = sys::open_project_file(song / "normal.bms", text_encoding_t::cp932, {}, nullptr, "bme-7k-outside-scratch");
        INFO(opened.error);
        REQUIRE(opened.document);
        return std::move(*opened.document);
    }

    // The project as it is after saving, which copies the sounds, and opening it again.
    [[nodiscard]] auto saved(const std::filesystem::path& base) const -> song_document_t {
        const auto report = sys::create_project_save({.document = history.document, .source_base = base,
            .destination = project / "sabun.wormedit"});
        REQUIRE(report.storage.value);
        auto opened = parse_native_project(text_of(project / "sabun.wormedit"));
        REQUIRE(opened.value);
        return std::move(*opened.value);
    }

    // Adds a file named `name` and plays it.
    void add_sound(const std::string& name) {
        std::filesystem::create_directories(folder.path() / "new");
        std::filesystem::copy_file(sound_file(), folder.path() / "new" / name);
        const auto& owner = *history.document.prepared_bms_programs.front();
        history.bms_edit_target = {.difficulty = owner.difficulty(),
                                   .chart = *owner.prepared().program.target_chart(owner.prepared().program.root())};
        const auto imported = apply_bulk_sound_import(history, {.chart = owner.difficulty(),
            .entries = {{.asset = {.source_path = folder.path() / "new" / name, .name = name,
                .allocate_bms_identifier = true, .audio_stream = audio_stream_info_t{44'100, 2, 2'000, true}}}},
            .bgm_events = {{.row = 0, .entry = 0}}});
        INFO((imported.diagnostics.empty() ? "applied" : imported.diagnostics.front().message));
        REQUIRE(imported.applied);
    }

    [[nodiscard]] auto export_with(const bms_export_settings_t& settings) const -> sys::output_group_export_task_result_t {
        const output_group_t group{.name = "Sabun", .family = format_family_t::bms,
            .charts = {history.document.read_charts().front()->id}, .relative_output_path = "exports",
            .existing_files = existing_files_policy_t::replace, .bms = settings};
        return sys::run_output_group_export({.document = history.document,
            .plan = sys::output_group_export_plan_t::from(history.document, group), .asset_base = project}, {});
    }

    // Names of the exported files that are no chart and no hidden bookkeeping.
    [[nodiscard]] auto exported_sounds() const -> std::vector<std::string> {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(project / "exports")) {
            const auto name = entry.path().filename().string();
            if (entry.is_regular_file() && !name.starts_with(".") && entry.path().extension() != ".bms" &&
                entry.path().extension() != ".bme") names.push_back(name);
        }
        std::ranges::sort(names);
        return names;
    }
    [[nodiscard]] auto exported_chart() const -> std::string {
        for (const auto& entry : std::filesystem::directory_iterator(project / "exports"))
            if (entry.path().extension() == ".bms" || entry.path().extension() == ".bme") return text_of(entry.path());
        return {};
    }
};

using names_t = std::vector<std::string>;

} // namespace

TEST_CASE("A chart exported alone names the song's files as the song does", "[integration][export][chart-only]") {
    const sabun_t sabun{GENERATE("project", "song")};
    const auto exported = sabun.export_with({.is_chart_only = true});
    INFO(exported.message);
    REQUIRE(exported.published);
    CHECK(sabun.exported_sounds().empty());
    const auto chart = sabun.exported_chart();
    INFO(chart);
    CHECK(chart.contains("#WAV01 kick.wav"));
    CHECK(chart.contains("#WAV02 snd\\kick.wav"));
    CHECK(chart.contains("#WAV03 gone.wav"));
    // In the encoding of the song.
    CHECK(chart.contains(title_in_cp932));
}

TEST_CASE("A chart exported alone brings the sounds that the song lacks", "[integration][export][chart-only]") {
    sabun_t sabun;
    sabun.add_sound("vocal.ogg");
    // The song has another kick.
    sabun.add_sound("Kick.ogg");
    const auto exported = sabun.export_with({.is_chart_only = true, .encoding = text_encoding_t::utf8});
    INFO(exported.message);
    REQUIRE(exported.published);
    const auto kick = std::to_string(sabun.history.document.audio_assets.back().id.value) + "-Kick.ogg";
    CHECK(sabun.exported_sounds() == names_t{kick, "vocal.ogg"});
    const auto chart = sabun.exported_chart();
    INFO(chart);
    CHECK(chart.contains("#WAV01 kick.wav"));
    CHECK(chart.contains(" vocal.ogg"));
    CHECK(chart.contains(" " + kick));
    CHECK(chart.contains(title_in_utf8));
}

TEST_CASE("Sounds with Japanese names are exported on every system", "[integration][export][chart-only]") {
    const auto name = std::string{title_in_utf8} + ".ogg";
    sabun_t sabun;
    sabun.add_sound(name);
    const auto exported = sabun.export_with({.is_chart_only = true, .encoding = text_encoding_t::utf8});
    INFO(exported.message);
    REQUIRE(exported.published);
    CHECK(sabun.exported_sounds() == names_t{name});
    CHECK(sabun.exported_chart().contains(" " + name));
}

TEST_CASE("An export of everything can choose its text encoding", "[integration][export][chart-only]") {
    sabun_t sabun;
    // Saving again copies the sound that was missing.
    std::ofstream(sabun.folder.path() / "song" / "gone.wav") << "found";
    sabun.history = document_history_t::from(sabun.saved(sabun.project));
    const auto exported = sabun.export_with({.encoding = text_encoding_t::cp932});
    INFO(exported.message);
    REQUIRE(exported.published);
    CHECK(sabun.exported_sounds().size() == 3);
    CHECK(sabun.exported_chart().contains(title_in_cp932));
    CHECK(sabun.exported_chart().contains("#WAV01 assets/kick.ogg"));
}

TEST_CASE("Only a chart of an opened BMS song can be exported alone", "[integration][export][chart-only]") {
    sabun_t sabun;
    song_document_t other{.id = song_id_t{1}};
    other.charts.push_back({.id = chart_id_t{2}, .source_family = format_family_t::bms});
    sabun.history = document_history_t::from(std::move(other));
    const auto exported = sabun.export_with({.is_chart_only = true});
    CHECK_FALSE(exported.published);
    CHECK(exported.message.contains("opened from its BMS folder"));
}

TEST_CASE("A project keeps the BMS settings of an export target", "[unit][export][chart-only]") {
    sabun_t sabun;
    sabun.history.document.output_groups = {{.name = "Sabun", .family = format_family_t::bms,
        .relative_output_path = "exports", .bms = {.is_chart_only = true, .encoding = text_encoding_t::cp949}}};
    const auto written = write_native_project(sabun.history.document);
    REQUIRE(written.value);
    const auto read = parse_native_project(*written.value);
    REQUIRE(read.value);
    CHECK(read.value->output_groups.front().bms == sabun.history.document.output_groups.front().bms);
}
