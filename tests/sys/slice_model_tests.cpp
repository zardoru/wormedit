#include "../support/temporary_directory.h"

#include "sys/audio/audio_slicer_runtime.h"
#include "sys/audio/sound_cut_actions.h"
#include "ui/frontend/audio_slices_view.h"

#include <wormedit/audio/decoder.h>
#include <wormedit/audio/slice_render.h>
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/formats/bms.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <numbers>
#include <source_location>
#include <thread>

using namespace wormedit;

namespace {

constexpr std::uint32_t rate = audio::output_sample_rate;
constexpr std::uint64_t beat = rate / 2; // at 120 BPM
constexpr std::uint64_t gap = 1'323;     // 30 ms

void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}

constexpr std::uint64_t swell = rate / 5; // of a reverse reverb in front of the first note

void add_swell(std::vector<float>& samples, std::uint64_t end) {
    for (std::uint64_t frame = 0; frame < swell; ++frame) {
        const auto at = (end - swell + frame) * 2;
        const auto level = 0.1 * static_cast<double>(frame) / swell;
        samples[at] = samples[at + 1] = static_cast<float>(level * std::sin(0.31 * static_cast<double>(frame)));
    }
}

// Four different notes, a beat apart, after a gap as an export may add in front.
auto late_recording(std::uint64_t gap) -> std::vector<float> {
    std::vector<float> samples((gap + 4 * beat) * 2);
    for (std::uint64_t note = 0; note < 4; ++note)
        for (std::uint64_t frame = 0; frame < beat / 2; ++frame) {
            const auto phase = 2.0 * std::numbers::pi * 220.0 * static_cast<double>((note + 1) * (frame + 1)) / rate;
            const auto at = (gap + note * beat + frame) * 2;
            samples[at] = samples[at + 1] = static_cast<float>(0.4 * std::sin(phase));
        }
    return samples;
}

// The chart plays the recording from the start of its second measure.
auto song() -> song_document_t {
    const std::string source = "#PLAYER 1\n#BPM 120\n#WAV01 lead.wav\n#00101:01\n";
    auto parsed = parse_bms_bytes(std::as_bytes(std::span{source}), {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    return std::move(*parsed.value.song);
}

struct session_t {
    explicit session_t(bool has_swell = false) : lead{has_swell ? gap + swell : gap} {
        REQUIRE(directory);
        const auto& owner = *history.document.prepared_bms_programs.front();
        history.bms_edit_target = {.difficulty = owner.difficulty(),
            .chart = *owner.prepared().program.target_chart(owner.prepared().program.root())};
        auto samples = late_recording(lead);
        if (has_swell) add_swell(samples, lead);
        std::ofstream{base() / "lead.wav", std::ios::binary} << audio::encode_wav_pcm16(samples, rate);
        runtime.revise_draft({.division = 4});
    }

    [[nodiscard]] auto base() const -> const std::filesystem::path& { return directory->path(); }
    [[nodiscard]] auto document() const -> const song_document_t& { return history.document; }
    [[nodiscard]] auto chart() const -> const chart_document_t& { return *document().read_charts().front(); }
    [[nodiscard]] auto recording() const -> const resource_entry_t& { return document().resources.front(); }

    [[nodiscard]] auto review() -> ui::audio_slicer_view_t {
        ui::audio_slices_view_t view{.selected_resource_id = recording().id, .usage_song_id = document().id,
            .selected_asset_id = recording().asset, .total_frames = lead + 4 * beat, .sample_rate = rate,
            .chart_id = chart().id, .document_revision = document().revision};
        view.visible = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        do {
            runtime.populate(view, {.document = document(), .asset_base = base()});
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        } while (view.slicer.pieces.empty() && std::chrono::steady_clock::now() < deadline);
        REQUIRE_FALSE(view.slicer.pieces.empty());
        return std::move(view.slicer);
    }
    void start_at(std::uint64_t frame) {
        sys::apply_sound_cut_edit(history, workspace, {.resource = recording().id, .document_revision = document().revision,
            .cut_frames = recording().cut_frames, .start_frame = frame}, notification_sink_t::muted());
    }
    void slice() { runtime.slice(history, workspace, *review().plan_key); }
    [[nodiscard]] auto rows() const -> std::vector<std::uint64_t> {
        const auto measures = measure_index_t::from(chart());
        std::vector<std::uint64_t> rows;
        for (const auto& measure : chart().measures)
            for (const auto& event : measure.bgm_events) rows.push_back(*measures->row_of(event.position));
        std::ranges::sort(rows);
        return rows;
    }

    std::uint64_t lead; // the frame of the first note
    result_t<test::temporary_directory_t, std::string> directory = test::temporary_directory_t::from();
    document_history_t history = document_history_t::from(song());
    workspace_controller_t workspace = std::move(*workspace_controller_t::from(history).value);
    task_scheduler_t scheduler{1, 1};
    sys::runtime::audio_slicer_t runtime{scheduler};
};

} // namespace

TEST_CASE("A gap in front of a recording is skipped and its slices land on the beat", "[unit][audio][slicer-ui][slice-model]") {
    session_t session;
    const auto before = session.review();
    check(before.start_frame == 0 && before.cut_frames.front() == beat);
    REQUIRE(before.aligned_start_frame);
    check(*before.aligned_start_frame >= gap && *before.aligned_start_frame <= gap + 2);

    session.start_at(gap);
    const auto after = session.review();
    check(after.start_frame == gap);
    check(after.cut_frames == std::vector{gap + beat, gap + 2 * beat, gap + 3 * beat});
    check(after.grid.lines.front().frame == gap);

    session.slice();
    const auto measure = session.chart().divisions_per_standard_measure;
    check(session.rows() == std::vector{measure, measure + measure / 4, measure + measure / 2, measure + 3 * measure / 4});
    const auto& first = session.document().audio_assets[1];
    REQUIRE(first.part);
    check(first.part->begin_frame == gap && first.part->end_frame == gap + beat);
}

TEST_CASE("A reverse reverb in front of the first note leads into the beat", "[unit][audio][slicer-ui][slice-model]") {
    session_t session{true};
    const auto before = session.review();
    REQUIRE(before.aligned_start_frame);
    const auto note = session.lead;
    check(*before.aligned_start_frame + 44 >= note && *before.aligned_start_frame <= note + 44);

    session.start_at(note);
    const auto after = session.review();
    check(after.pieces.front().kind == ui::audio_slicer_piece_kind_t::lead_in);
    check(after.pieces.front().begin_frame >= gap && after.pieces.front().end_frame == note);
    check(after.message.contains("with its lead-in"));

    session.slice();
    const auto& chart = session.chart();
    const auto measure = chart.divisions_per_standard_measure;
    const auto rows = session.rows();
    REQUIRE(rows.size() == 5);
    check(rows[0] < measure && rows[1] == measure && rows[2] == measure + measure / 4);
    // The lead-in lasts exactly as long as the rows it plays over: a measure is two seconds.
    const auto& lead_in = session.document().audio_assets[1];
    REQUIRE(lead_in.part);
    check(lead_in.part->end_frame == note);
    const auto rows_long = static_cast<double>(measure - rows[0]) * 2.0 * rate / static_cast<double>(measure);
    check(std::abs(rows_long - static_cast<double>(note - lead_in.part->begin_frame)) <= 1.0);
}

TEST_CASE("The lead-in can be left out", "[unit][audio][slicer-ui][slice-model]") {
    session_t session{true};
    session.start_at(session.lead);
    session.runtime.revise_draft({.division = 4, .keep_lead_in = false});
    session.slice();
    const auto measure = session.chart().divisions_per_standard_measure;
    check(session.rows().size() == 4 && session.rows().front() == measure);
}
