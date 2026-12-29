#include "sys/project/osu_test_archive.h"

#include "core/private_folder.h"
#include "core/text_util.h"
#include "sys/project/output_group_export.h"
#include <wormedit/core/atomic_file_storage.h>

#include <miniz.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>

namespace wormedit::sys {
namespace {
namespace fs = std::filesystem;

constexpr std::string_view folder_prefix = "wormedit-osu-";
constexpr std::string_view title_mark = " [wormedit test]";
// Also looked up beside the project, so it must not be a name that a song folder may have.
constexpr std::string_view beatmap_folder = ".wormedit-osu-test";

// osu! may import an archive long after it got it, for example after a play, so archives outlive Wormedit.
void remove_old_archives(const fs::path& temporary) {
    const auto oldest = fs::file_time_type::clock::now() - std::chrono::hours{24};
    std::error_code error;
    std::vector<fs::path> old;
    for (fs::directory_iterator it(temporary, error), end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (!text_util::path_utf8(it->path().filename()).starts_with(folder_prefix) ||
            !fs::is_directory(it->symlink_status(ignored)))
            continue;
        const auto written = it->last_write_time(ignored);
        if (!ignored && written < oldest) old.push_back(it->path());
    }
    for (const auto& folder : old) fs::remove_all(folder, error);
}

// The chart's own osu! target knows how its audio is to be written.
auto audio_settings_for(const song_document_t& song, chart_id_t chart) -> export_audio_settings_t {
    const auto target = std::ranges::find_if(song.output_groups, [&](const output_group_t& group) {
        return group.family == format_family_t::osu_mania && std::ranges::contains(group.charts, chart);
    });
    return target == song.output_groups.end() ? export_audio_settings_t{} : target->audio;
}

auto read_file(const fs::path& path) -> result_t<std::string, std::string> {
    std::ifstream stream(path, std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    if (!stream.is_open() || stream.bad())
        return std::unexpected("Could not read " + text_util::path_utf8(path) + ".");
    return bytes;
}

struct beatmap_file_t {
    std::string name;
    fs::path path;
};

auto is_osu_chart(const beatmap_file_t& file) -> bool {
    return text_util::lowercase_extension(file.path) == ".osu";
}

// The files of the export, without its record of what it wrote.
auto beatmap_files(const fs::path& folder) -> result_t<std::vector<beatmap_file_t>, std::string> {
    std::vector<beatmap_file_t> files;
    std::error_code error;
    for (fs::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        const auto name = text_util::path_utf8(it->path().lexically_relative(folder));
        if (!name.starts_with(".")) files.push_back({name, it->path()});
    }
    if (error) return std::unexpected("Could not list the exported beatmap: " + error.message());
    std::ranges::sort(files, {}, &beatmap_file_t::name);
    return files;
}

class zip_writer_t {
  public:
    explicit zip_writer_t(const fs::path& path) : file_(open_exclusive_file(path)) {
        is_open_ = file_ && mz_zip_writer_init_cfile(&zip_, file_.get(), 0);
    }
    zip_writer_t(const zip_writer_t&) = delete;
    auto operator=(const zip_writer_t&) -> zip_writer_t& = delete;
    ~zip_writer_t() {
        if (is_open_) mz_zip_writer_end(&zip_);
    }

    // Stored as it is: osu! unpacks the archive right away, and sounds hardly get smaller.
    [[nodiscard]] auto add(const std::string& name, std::string_view bytes) -> bool {
        return is_open_ && mz_zip_writer_add_mem(&zip_, name.c_str(), bytes.data(), bytes.size(), MZ_NO_COMPRESSION);
    }
    [[nodiscard]] auto finish() -> bool {
        const bool is_written = is_open_ && mz_zip_writer_finalize_archive(&zip_);
        if (std::exchange(is_open_, false)) mz_zip_writer_end(&zip_);
        return file_ && std::fclose(file_.release()) == 0 && is_written;
    }

  private:
    unique_file_t file_;
    mz_zip_archive zip_{};
    bool is_open_{};
};

auto write_archive(const fs::path& path, const std::vector<beatmap_file_t>& files, std::stop_token stop)
    -> result_t<void, std::string> {
    zip_writer_t archive{path};
    for (const auto& file : files) {
        if (stop.stop_requested()) return std::unexpected("Opening in osu! was cancelled.");
        auto bytes = read_file(file.path);
        if (!bytes) return std::unexpected(std::move(bytes.error()));
        if (is_osu_chart(file)) *bytes = mark_osu_test_chart(*bytes);
        if (!archive.add(file.name, *bytes))
            return std::unexpected("Could not add " + file.name + " to the beatmap archive.");
    }
    if (!archive.finish()) return std::unexpected("Could not write the beatmap archive.");
    return {};
}

auto export_beatmap(const osu_test_archive_request_t& request, const fs::path& folder, std::stop_token stop)
    -> output_group_export_task_result_t {
    output_group_t group{.name = "Open in osu!",
                         .family = format_family_t::osu_mania,
                         .charts = {request.chart},
                         .relative_output_path = beatmap_folder,
                         .existing_files = existing_files_policy_t::replace,
                         .flatten_bms_branches = true,
                         .audio = audio_settings_for(request.document, request.chart)};
    auto plan = output_group_export_plan_t::from(request.document, std::move(group));
    return run_output_group_export({.document = request.document,
                                    .plan = std::move(plan),
                                    .asset_base = request.asset_base,
                                    .progress = request.progress,
                                    .output_base = folder},
                                   stop);
}

// One line of the [Metadata] section without its line break, or nothing when the test copy leaves it out.
auto mark_metadata_line(std::string_view line) -> std::string {
    const auto key = text_util::trim(line.substr(0, line.find(':')), text_util::ascii_whitespace);
    if (key == "BeatmapID" || key == "BeatmapSetID") return {};
    std::string marked{line};
    if (key == "Title" || key == "TitleUnicode") marked += title_mark;
    return marked;
}
} // namespace

auto mark_osu_test_chart(std::string_view chart) -> std::string {
    std::string marked;
    marked.reserve(chart.size() + 2 * title_mark.size());
    bool is_metadata{};
    while (!chart.empty()) {
        const auto end = chart.find('\n');
        auto line = chart.substr(0, end);
        chart.remove_prefix(end == std::string_view::npos ? chart.size() : end + 1);
        const auto line_break = line.ends_with('\r') ? std::string_view{"\r\n"} : std::string_view{"\n"};
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.starts_with('[')) is_metadata = line.starts_with("[Metadata]");
        const auto kept = is_metadata ? mark_metadata_line(line) : std::string{line};
        if (kept.empty() && !line.empty()) continue;
        marked.append(kept).append(line_break);
    }
    return marked;
}

auto osu_test_archive_t::from(const osu_test_archive_request_t& request, std::stop_token stop)
    -> result_t<osu_test_archive_t, std::string> {
    std::error_code error;
    const auto temporary = fs::temp_directory_path(error);
    if (error) return std::unexpected("There is no temporary folder for the beatmap: " + error.message());
    remove_old_archives(temporary);
    auto folder = private_folder_t::from(temporary, folder_prefix);
    if (!folder) return std::unexpected(std::move(folder.error()));
    auto exported = export_beatmap(request, folder->path(), stop);
    if (!exported.published) return std::unexpected(std::move(exported.message));
    const auto beatmap = folder->path() / beatmap_folder;
    const auto files = beatmap_files(beatmap);
    if (!files) return std::unexpected(files.error());
    const auto chart = std::ranges::find_if(*files, is_osu_chart);
    if (chart == files->end()) return std::unexpected("The export wrote no osu! chart.");
    auto name = chart->path.stem();
    name += ".osz";
    if (auto written = write_archive(folder->path() / name, *files, stop); !written)
        return std::unexpected(std::move(written.error()));
    fs::remove_all(beatmap, error);
    return osu_test_archive_t{.path = folder->release() / name, .losses = std::move(exported.detail)};
}

} // namespace wormedit::sys
