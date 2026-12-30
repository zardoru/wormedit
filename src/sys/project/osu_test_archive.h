#pragma once

#include <wormedit/core/document.h>
#include <wormedit/core/job_progress.h>
#include <wormedit/core/result.h>

#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>

namespace wormedit::sys {

struct osu_test_archive_request_t {
    song_document_t document;
    chart_id_t chart;
    // Where the document's relative paths start.
    std::filesystem::path asset_base;
    std::shared_ptr<job_progress_t> progress;
};

// One chart as an .osz that osu! imports, from any format that exports to osu!mania. It lies alone in a
// temporary folder, because osu! deletes the archives it imports.
struct osu_test_archive_t {
    [[nodiscard]] static auto from(const osu_test_archive_request_t& request, std::stop_token stop = {})
        -> result_t<osu_test_archive_t, std::string>;

    std::filesystem::path path;
    // What the chart lost in the conversion, one line each.
    std::string losses;
};

// The .osu text as a beatmap of its own. With the online IDs of the original, osu! would replace the beatmap
// the chart came from, so they are left out; the title tells the test copies apart.
[[nodiscard]] auto mark_osu_test_chart(std::string_view chart) -> std::string;

} // namespace wormedit::sys
