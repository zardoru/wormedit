#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/sound_slice.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

using namespace wormedit;

namespace {

// Two measures of 960 rows at 120 BPM. The stem plays from the second beat, which is row 240.
auto stem_history() -> document_history_t {
    const std::string source = R"({"version":"1.0.0","info":{"title":"t","artist":"a","genre":"g","level":1,
        "init_bpm":120,"resolution":240,"mode_hint":"beat-7k"},"lines":[{"y":960},{"y":1920}],
        "sound_channels":[{"name":"lead.wav","notes":[{"x":0,"y":240,"l":0,"c":false}]}]})";
    auto parsed = parse_bmson_bytes(std::as_bytes(std::span{source.data(), source.size()}));
    REQUIRE(parsed.value);
    parsed.value->audio_assets.front().stream = {48'000, 2, 480'000, true};
    return document_history_t::from(std::move(*parsed.value));
}

auto stem_marker(const chart_document_t& chart) -> object_id_t {
    for (const auto& measure : chart.measures)
        if (!measure.bgm_events.empty()) return measure.bgm_events.front().id;
    return {};
}

auto slice_starts(const chart_document_t& chart) -> std::vector<std::uint64_t> {
    const auto derived = derive_sound_channel_slices(chart, chart.sound_channels.front(), 48'000, 480'000);
    REQUIRE(derived);
    std::vector<std::uint64_t> starts;
    for (const auto& slice : derived.slices) starts.push_back(slice.source_begin_frame);
    return starts;
}

void check_undone(document_history_t& history, const std::optional<std::string>& before) {
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(write_native_project(history.document).value == before);
}

} // namespace

TEST_CASE("cutting a stem continues it at each row in one step", "[unit][core][bmson][slicer]") {
    auto history = stem_history();
    const auto before = write_native_project(history.document).value;
    const auto& chart = history.document.charts.front();
    const auto id = chart.id;
    const auto measures = chart.measures.size();

    // The stem already starts at 240, and 4800 lies past the chart's end.
    REQUIRE(cut_bmson_stem(history, id, stem_marker(chart), std::array<std::uint64_t, 4>{240, 480, 480, 4'800}));
    const auto& cut = history.document.charts.front();
    CHECK(cut.measures.size() > measures);
    CHECK(slice_starts(cut) == std::vector<std::uint64_t>{0, 24'000, 456'000});
    CHECK(validate_document(history.document).empty());

    check_undone(history, before);
}

TEST_CASE("cutting a stem where it is already cut changes nothing", "[unit][core][bmson][slicer]") {
    auto history = stem_history();
    const auto& chart = history.document.charts.front();
    const auto result = cut_bmson_stem(history, chart.id, stem_marker(chart), std::array<std::uint64_t, 1>{240});
    CHECK_FALSE(result.applied);
    CHECK(result.diagnostics.front().code == diagnostic_code_t::collision);
    CHECK_FALSE(cut_bmson_stem(history, chart.id, object_id_t{999'999}, std::array<std::uint64_t, 1>{480}));
    CHECK(history.undo.empty());
}
