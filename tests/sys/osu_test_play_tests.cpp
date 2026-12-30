#include "../support/temporary_directory.h"
#include "sys/project/osu_test_archive.h"
#include "sys/project/osu_test_play.h"

#include <wormedit/audio/slice_render.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/osu_mania.h>
#include <wormedit/formats/stepmania.h>

#include <catch2/catch_test_macros.hpp>
#include <miniz.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using namespace wormedit;
namespace {
namespace fs = std::filesystem;

auto text_of(const fs::path& path) -> std::string {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

auto bytes_of(const std::string& text) -> std::span<const std::byte> { return std::as_bytes(std::span{text}); }

using archive_files_t = std::map<std::string, std::string>;

auto unpack(const fs::path& path) -> archive_files_t {
    const auto bytes = text_of(path);
    mz_zip_archive zip{};
    REQUIRE(mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0));
    archive_files_t files;
    for (mz_uint index = 0; index < mz_zip_reader_get_num_files(&zip); ++index) {
        mz_zip_archive_file_stat entry{};
        REQUIRE(mz_zip_reader_file_stat(&zip, index, &entry));
        std::string content(static_cast<std::size_t>(entry.m_uncomp_size), '\0');
        REQUIRE(mz_zip_reader_extract_to_mem(&zip, index, content.data(), content.size(), 0));
        files.emplace(entry.m_filename, std::move(content));
    }
    mz_zip_reader_end(&zip);
    return files;
}

// A folder with a song's files, which opening in osu! must leave alone.
struct song_folder_t {
    test::temporary_directory_t folder = std::move(*test::temporary_directory_t::from());
    fs::path root = folder.path();

    song_folder_t() {
        write("song.ogg", "song bytes");
        write("kick.wav", "kick bytes");
        write("snare.wav", "snare bytes");
    }
    void write(const char* name, std::string_view bytes) const {
        std::ofstream(root / name, std::ios::binary) << bytes;
    }
    [[nodiscard]] auto files() const -> std::vector<std::string> {
        std::vector<std::string> names;
        for (const auto& entry : fs::recursive_directory_iterator(root))
            names.push_back(entry.path().lexically_relative(root).generic_string());
        std::ranges::sort(names);
        return names;
    }
    [[nodiscard]] auto osu() const -> song_document_t {
        const std::string text = "osu file format v14\n[General]\nMode:3\nAudioFilename:song.ogg\n"
            "[Metadata]\nTitle:Song\nTitleUnicode:曲\nArtist:Test\nVersion:Easy\nBeatmapID:42\nBeatmapSetID:7\n"
            "[Difficulty]\nCircleSize:4\n[TimingPoints]\n0,500,4,1,0,100,1,0\n"
            "[HitObjects]\n64,192,500,1,0,0:0:0:0:kick.wav\n";
        auto parsed = parse_osu_mania_bytes(bytes_of(text), {.asset_base_directory = root});
        REQUIRE(parsed.value);
        return std::move(*parsed.value);
    }
    [[nodiscard]] auto open(const song_document_t& song) const -> result_t<sys::osu_test_archive_t, std::string> {
        return sys::osu_test_archive_t::from(
            {.document = song, .chart = song.read_charts().front()->id, .asset_base = root});
    }
};

// The files of the archive. It is alone in its folder, which goes away with this value.
struct opened_archive_t {
    sys::osu_test_archive_t archive;
    archive_files_t files;

    explicit opened_archive_t(result_t<sys::osu_test_archive_t, std::string> result) {
        INFO((result ? std::string{} : result.error()));
        REQUIRE(result);
        archive = std::move(*result);
        CHECK(archive.path.extension() == ".osz");
        CHECK(std::distance(fs::directory_iterator{archive.path.parent_path()}, fs::directory_iterator{}) == 1);
        files = unpack(archive.path);
    }
    opened_archive_t(const opened_archive_t&) = delete;
    auto operator=(const opened_archive_t&) -> opened_archive_t& = delete;
    ~opened_archive_t() {
        std::error_code ignored;
        fs::remove_all(archive.path.parent_path(), ignored);
    }
    // The only chart, which osu! can read.
    [[nodiscard]] auto chart() const -> std::string {
        const auto is_chart = [](const auto& file) { return file.first.ends_with(".osu"); };
        REQUIRE(std::ranges::count_if(files, is_chart) == 1);
        const auto& text = std::ranges::find_if(files, is_chart)->second;
        CHECK(parse_osu_mania_bytes(bytes_of(text)).value);
        CHECK(text.contains(" [wormedit test]\n"));
        return text;
    }
    [[nodiscard]] auto has_bytes(std::string_view bytes) const -> bool {
        return std::ranges::any_of(files, [&](const auto& file) { return file.second == bytes; });
    }
};
} // namespace

TEST_CASE("A test copy of an osu! chart loses its online IDs and says what it is", "[unit][osu-test-play]") {
    CHECK(sys::mark_osu_test_chart("osu file format v14\n\n[General]\nTitle:not metadata\n[Metadata]\nTitle:Song\n"
                                   "TitleUnicode:曲\nTitles:x\nBeatmapID:42\nBeatmapSetID: 7\n\n[Events]\nBeatmapID:3") ==
          "osu file format v14\n\n[General]\nTitle:not metadata\n[Metadata]\nTitle:Song [wormedit test]\n"
          "TitleUnicode:曲 [wormedit test]\nTitles:x\n\n[Events]\nBeatmapID:3\n");
    CHECK(sys::mark_osu_test_chart("[Metadata]\r\nTitle:Song\r\nBeatmapID:42\r\n") ==
          "[Metadata]\r\nTitle:Song [wormedit test]\r\n");
}

TEST_CASE("An osu! chart opens in osu! with its sounds and without its online IDs", "[integration][osu-test-play]") {
    const song_folder_t folder;
    const auto before = folder.files();
    const opened_archive_t opened{folder.open(folder.osu())};
    const auto chart = opened.chart();
    INFO(chart);
    CHECK_FALSE(chart.contains("BeatmapID"));
    CHECK_FALSE(chart.contains("BeatmapSetID"));
    CHECK(opened.files.at("song.ogg") == "song bytes");
    CHECK(opened.has_bytes("kick bytes"));
    CHECK(std::ranges::none_of(opened.files, [](const auto& file) { return file.first.starts_with("."); }));
    CHECK(folder.files() == before);
}

TEST_CASE("Only the chosen difficulty opens in osu!", "[integration][osu-test-play]") {
    const song_folder_t folder;
    auto song = folder.osu();
    auto hard = song.charts.front();
    hard.id = chart_id_t{hard.id.value + 1000};
    hard.metadata.name = "Hard";
    song.charts.push_back(std::move(hard));
    const opened_archive_t opened{sys::osu_test_archive_t::from(
        {.document = song, .chart = song.charts.back().id, .asset_base = folder.root})};
    CHECK(opened.chart().contains("Version:Hard\n"));
}

TEST_CASE("A BMS chart with branches opens in osu!", "[integration][osu-test-play]") {
    const song_folder_t folder;
    const auto before = folder.files();
    const std::string text = "#TITLE Song\n#BPM 120\n#WAV01 kick.wav\n#WAV02 snare.wav\n#00116:01\n#00111:01\n"
                             "#RANDOM 2\n#IF 1\n#00112:02\n#ENDIF\n#ENDRANDOM\n";
    const auto parsed = parse_bms_bytes(bytes_of(text), {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    const opened_archive_t opened{folder.open(*parsed.value.song)};
    CHECK(opened.chart().contains("CircleSize:8\n"));
    CHECK(opened.has_bytes("kick bytes"));
    CHECK(opened.has_bytes("snare bytes"));
    CHECK(folder.files() == before);
}

TEST_CASE("A StepMania chart opens in osu!", "[integration][osu-test-play]") {
    const song_folder_t folder;
    const std::string text = "#TITLE:Song;\n#ARTIST:Test;\n#MUSIC:song.ogg;\n#OFFSET:0;\n#BPMS:0=120;\n#STOPS:;\n"
                             "#NOTES:\n dance-single:\n :\n Hard:\n 5:\n 0,0,0,0,0:\n1000\n0100\n0010\n0001\n;\n";
    const auto parsed = parse_stepmania_bytes(bytes_of(text), {.asset_base_directory = folder.root});
    REQUIRE(parsed.value);
    const opened_archive_t opened{folder.open(*parsed.value)};
    CHECK(opened.chart().contains("AudioFilename: song.ogg\n"));
    CHECK(opened.files.at("song.ogg") == "song bytes");
}

TEST_CASE("A BMSON chart opens in osu! with its cut sounds", "[integration][osu-test-play]") {
    const song_folder_t folder;
    const std::vector<float> second(2 * 48'000, 0.25f);
    folder.write("stem.wav", audio::encode_wav_pcm16(second, 48'000));
    const std::string text = R"({"version":"1.0.0","info":{"title":"Song","subtitle":"","artist":"Test","subartists":[],
        "genre":"","mode_hint":"beat-7k","chart_name":"Hard","level":5,"init_bpm":120,"judge_rank":100,"total":100,
        "resolution":240},"lines":[{"y":0},{"y":960}],"bpm_events":[],"stop_events":[],
        "sound_channels":[{"name":"stem.wav","notes":[{"x":1,"y":0,"l":0,"c":false},{"x":2,"y":240,"l":0,"c":true}]}],
        "bga":{"bga_header":[],"bga_events":[],"layer_events":[],"poor_events":[]}})";
    const auto parsed = parse_bmson_bytes(bytes_of(text), {.asset_base_directory = folder.root});
    REQUIRE(parsed.value);
    const opened_archive_t opened{folder.open(*parsed.value)};
    static_cast<void>(opened.chart());
    CHECK(std::ranges::count_if(opened.files, [](const auto& file) { return file.first.ends_with(".wav"); }) >= 2);
}

TEST_CASE("A chart whose sounds are missing does not open in osu!", "[integration][osu-test-play]") {
    const song_folder_t folder;
    const auto song = folder.osu();
    fs::remove(folder.root / "kick.wav");
    const auto archive = folder.open(song);
    REQUIRE_FALSE(archive);
    CHECK(archive.error().starts_with("Open in osu!: "));
}

TEST_CASE("Archives of earlier days are removed", "[integration][osu-test-play]") {
    const song_folder_t folder;
    const auto old = fs::temp_directory_path() / ("wormedit-osu-old-" + folder.root.filename().string());
    const auto recent = fs::temp_directory_path() / ("wormedit-osu-recent-" + folder.root.filename().string());
    fs::create_directory(old);
    fs::create_directory(recent);
    fs::last_write_time(old, fs::file_time_type::clock::now() - std::chrono::hours{48});
    const opened_archive_t opened{folder.open(folder.osu())};
    CHECK_FALSE(fs::exists(old));
    CHECK(fs::remove(recent));
}

namespace {
struct test_play_t {
    song_folder_t folder;
    song_document_t song = folder.osu();
    notification_center_t center;
    task_scheduler_t scheduler{1, 1};
    std::vector<std::pair<fs::path, std::string>> opened;
    result_t<void, std::string> open_result;
    bool is_opened{true};
    sys::runtime::osu_test_play_t play{scheduler, notification_sink_t{center},
        [this](const fs::path& archive, const std::string& program) {
            CHECK(fs::is_regular_file(archive));
            opened.emplace_back(archive, program);
            return open_result;
        }};

    ~test_play_t() {
        std::error_code ignored;
        for (const auto& [archive, program] : opened) fs::remove_all(archive.parent_path(), ignored);
    }
    auto start() -> bool {
        return play.start(song, song.charts.front().id, folder.root, "/games/osu!");
    }
    void finish() {
        for (int attempt = 0; attempt < 1000 && play.is_busy(); ++attempt) {
            is_opened = play.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
        REQUIRE_FALSE(play.is_busy());
    }
    [[nodiscard]] auto last_post() -> notification_entry_t {
        center.drain_inbox(notification_time_t{0});
        const auto entries = center.snapshot(1);
        REQUIRE(entries.size() == 1);
        return entries.front();
    }
};
} // namespace

TEST_CASE("Open in osu! says what it needs first", "[integration][osu-test-play]") {
    test_play_t test;
    CHECK_FALSE(test.play.start(test.song, std::nullopt, test.folder.root, {}));
    CHECK(test.last_post().message == "Select a chart to open in osu!.");
    CHECK_FALSE(test.play.start(test.song, test.song.charts.front().id, {}, {}));
    CHECK(test.last_post().message == "Save the project before opening it in osu! (Ctrl+S).");
    CHECK_FALSE(test.play.is_busy());
}

TEST_CASE("Open in osu! hands one archive to the chosen program", "[integration][osu-test-play]") {
    test_play_t test;
    REQUIRE(test.start());
    CHECK(test.play.view().active);
    CHECK_FALSE(test.start());
    test.finish();
    REQUIRE(test.opened.size() == 1);
    CHECK(test.opened.front().second == "/games/osu!");
    CHECK(test.is_opened);
    CHECK(test.last_post().message.starts_with("Beatmap sent to osu!."));
    CHECK_FALSE(test.play.view().active);
}

TEST_CASE("A program that does not start points to its setting", "[integration][osu-test-play]") {
    test_play_t test;
    test.open_result = std::unexpected("No such file");
    REQUIRE(test.start());
    test.finish();
    CHECK_FALSE(test.is_opened);
    const auto post = test.last_post();
    CHECK(post.severity == notification_severity_t::error);
    CHECK(post.message == "Could not open osu!. Set its path in Options → External players.");
    CHECK(post.detail == "No such file");
}

TEST_CASE("A path to osu! that does not exist is reported", "[integration][osu-test-play]") {
    const song_folder_t folder;
    const auto opened = sys::open_in_osu(folder.root / "kick.wav", "/nonexistent/osu!");
    REQUIRE_FALSE(opened);
    CHECK_FALSE(opened.error().empty());
}

#ifndef _WIN32
namespace {
struct programs_t {
    song_folder_t folder;
    fs::path bin = folder.root / "bin";
    sys::osu_search_places_t places{.program_folders = {folder.root / "missing", bin},
                                    .flatpak_folders = {folder.root / "user", folder.root / "system"}};
    // Logs its arguments and library path when it runs.
    void add(const std::string& name, fs::perms permissions = fs::perms::owner_all) const {
        fs::create_directories(bin);
        std::ofstream(bin / name) << "#!/bin/sh\ncd \"$(dirname \"$0\")\"\n"
                                     "printf '%s|' \"$@\" \"$LD_LIBRARY_PATH\" > partial\nmv partial log\n";
        fs::permissions(bin / name, permissions);
    }
    void add_flatpak(const char* installation) const {
        fs::create_directories(folder.root / installation / "exports/bin/sh.ppy.osu");
    }
    [[nodiscard]] auto log() const -> std::string {
        for (int attempt = 0; attempt < 500 && !fs::exists(bin / "log"); ++attempt)
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        return text_of(bin / "log");
    }
    [[nodiscard]] auto found() const -> std::vector<std::string> {
        const auto program = sys::osu_program_t::find_installed(places);
        return program ? program->arguments_before : std::vector<std::string>{};
    }
};
} // namespace

TEST_CASE("The entered program gets the archive as its only argument", "[integration][osu-test-play]") {
    const programs_t programs;
    programs.add("osu! stub.AppImage");
    REQUIRE(sys::open_in_osu("/tmp/a chart.osz", (programs.bin / "osu! stub.AppImage").string()));
    CHECK(programs.log().starts_with("/tmp/a chart.osz|"));
}

TEST_CASE("An installed osu! is found by the names of its packages", "[integration][osu-test-play]") {
    const programs_t programs;
    CHECK(programs.found().empty());
    programs.add("osu.AppImage");
    programs.add("osu-lazer", fs::perms::owner_read);
    CHECK(programs.found().empty());
    programs.add("osu!");
    CHECK(programs.found() == std::vector{(programs.bin / "osu!").string()});
    fs::permissions(programs.bin / "osu-lazer", fs::perms::owner_all);
    CHECK(programs.found() == std::vector{(programs.bin / "osu-lazer").string()});
}

TEST_CASE("The Flatpak of osu! gets the archive through Flatpak", "[integration][osu-test-play]") {
    const programs_t programs;
    programs.add("flatpak");
    CHECK(programs.found().empty());
    programs.add_flatpak("system");
    const auto program = sys::osu_program_t::find_installed(programs.places);
    REQUIRE(program);
    REQUIRE(program->open("/tmp/a chart.osz"));
    CHECK(programs.log().starts_with("run|--file-forwarding|sh.ppy.osu|@@|/tmp/a chart.osz|@@|"));
}

TEST_CASE("osu! does not get the libraries of Wormedit's AppImage", "[integration][osu-test-play]") {
    const programs_t programs;
    programs.add("osu!");
    REQUIRE(SDL_setenv_unsafe("APPDIR", "/mnt/wormedit", 1) == 0);
    REQUIRE(SDL_setenv_unsafe("LD_LIBRARY_PATH", "/mnt/wormedit/usr/lib:/opt/lib", 1) == 0);
    const auto opened = sys::open_in_osu("/tmp/chart.osz", (programs.bin / "osu!").string());
    SDL_unsetenv_unsafe("APPDIR");
    SDL_unsetenv_unsafe("LD_LIBRARY_PATH");
    REQUIRE(opened);
    CHECK(programs.log() == "/tmp/chart.osz|/opt/lib|");
}
#endif
