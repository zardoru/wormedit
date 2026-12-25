#include "sys/audio/chart_audio_export.h"
#include "sys/audio/preview_audio_export.h"

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "sys/audio/chart_audio_mix.h"
#include <wormedit/audio/decoder.h>
#include <wormedit/audio/offline_mix.h>
#include <wormedit/audio/stream_encoder.h>
#include <wormedit/core/export_cut_frames.h>
#endif
#include <wormedit/core/sound_export.h>
#include <algorithm>
#include <utility>

namespace wormedit::sys {
namespace {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
// The latest frame any scheduled sound starts or the music ends; tails run past it.
auto last_scheduled_frame(const preview_schedule_t& schedule) -> std::uint64_t {
    std::uint64_t last{};
    for (const auto& event : schedule.playable) last = std::max(last, event.sample_frame);
    for (const auto& event : schedule.bgm) last = std::max(last, event.sample_frame);
    for (const auto& music : schedule.music_events()) last = std::max(last, music.sample_frame + music.frame_count);
    return last;
}

// Streams one chart's mix through the encoder, dropping frames removed by export cuts.
class chart_audio_render_t {
  public:
    chart_audio_render_t(chart_audio_mix_t& mix, std::optional<export_cut_frame_timeline_t> cuts,
                         export_audio_settings_t encoding, job_progress_t* progress)
        : mix_(mix), cuts_(std::move(cuts)), encoding_(encoding), progress_(progress) {}

    [[nodiscard]] auto written_frames() const -> std::uint64_t { return written_; }

    auto write(const std::filesystem::path& temporary, std::stop_token stop) -> atomic_file_save_outcome_t {
        audio::stream_encoder_t encoder;
        if (!encoder.open(temporary, encoding_, audio::output_sample_rate))
            return std::unexpected("Could not start the audio encoder.");
        if (progress_) {
            progress_->phase.store(job_phase_t::reading);
            progress_->total.store(std::max<std::uint64_t>(1, last_scheduled_frame(mix_.schedule)));
        }
        const audio::offline_mix_sink_t sink = [&](std::uint64_t first, std::span<const float> samples) {
            return deliver(encoder, first, samples, stop);
        };
        auto rendered = audio::stream_offline_mix(mix_.sources, mix_.schedule, mix_.bindings.bindings, sink, {}, stop);
        if (!rendered) return std::unexpected(std::move(rendered.error().message));
        if (written_ == 0) return std::unexpected("Export cuts remove all of the chart's audio.");
        if (!encoder.finish()) return std::unexpected("Could not finish the encoded audio file.");
        return {};
    }

  private:
    chart_audio_mix_t& mix_;
    std::optional<export_cut_frame_timeline_t> cuts_;
    export_audio_settings_t encoding_;
    job_progress_t* progress_{};
    std::uint64_t written_{};

    auto encode(audio::stream_encoder_t& encoder, std::span<const float> samples, std::stop_token stop) -> bool {
        written_ += samples.size() / audio::output_channel_count;
        return encoder.write(samples, stop);
    }

    auto deliver(audio::stream_encoder_t& encoder, std::uint64_t first, std::span<const float> samples,
                 std::stop_token stop) -> bool {
        const auto frames = samples.size() / audio::output_channel_count;
        report_progress(first + frames);
        if (!cuts_) return encode(encoder, samples, stop);
        for (const auto& kept : cuts_->kept_intervals(first, first + frames)) {
            const auto offset = static_cast<std::size_t>(kept.begin_frame - first) * audio::output_channel_count;
            const auto count = static_cast<std::size_t>(kept.end_frame - kept.begin_frame) * audio::output_channel_count;
            if (!encode(encoder, samples.subspan(offset, count), stop)) return false;
        }
        return true;
    }

    void report_progress(std::uint64_t rendered) {
        if (!progress_) return;
        progress_->completed.store(rendered);
        if (rendered > progress_->total.load()) progress_->total.store(rendered);
    }
};

// Every codec keeps the exact frame count (MP3 through its gapless header).
auto verify_chart_audio(const std::filesystem::path& path, std::uint64_t frames)
    -> atomic_file_save_outcome_t {
    audio::decoder_t decoder;
    std::string message;
    if (!decoder.open(path, &message)) return std::unexpected("The encoded audio could not be decoded: " + message);
    const auto info = decoder.info();
    if (!info || info->output_frame_count == 0) return std::unexpected("The encoded audio is empty.");
    if (info->output_frame_count != frames)
        return std::unexpected("The encoded audio has the wrong length.");
    return {};
}

auto make_export_cut_frames(const song_document_t& document)
    -> result_t<std::optional<export_cut_frame_timeline_t>, error_t<failure_code_t>> {
    if (document.export_cuts.empty()) return std::nullopt;
    const auto timeline = export_cut_timeline_t::from(document.export_cuts);
    if (!timeline.ok())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, timeline.diagnostics.front().message});
    auto frames = export_cut_frame_timeline_t::from(timeline.value, audio::output_sample_rate);
    if (!frames.ok())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, frames.diagnostics.front().message});
    return std::optional{std::move(frames.value)};
}

auto prepare_chart_audio_mix(const chart_audio_export_request_t& request, chart_audio_mix_t& mix)
    -> result_t<void, error_t<failure_code_t>> {
    const auto* chart = request.document.read_chart(chart_id_t{request.settings.chart});
    if (!chart) return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, "The chart is unavailable."});
    const auto timing = timing_index_t::from(*chart, {.allow_bounded_clock = true});
    if (!timing.value) return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, "The chart's timing is invalid."});
    if (auto prepared = mix.prepare(request.document, *chart, *timing.value, request.sources); !prepared) return prepared;
    if (mix.is_silent())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, "The chart has no sounds to render."});
    return {};
}

auto validate_chart_audio_request(const chart_audio_export_request_t& request)
    -> result_t<std::filesystem::path, error_t<failure_code_t>> {
    const auto& encoding = request.settings.encoding;
    if (!encoding.is_valid())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, "Invalid audio encoding settings."});
    if (!audio::stream_encoder_t::can_encode(encoding.codec))
        return std::unexpected(error_t<failure_code_t>{failure_code_t::unsupported,
            std::string{export_audio_codecs[static_cast<std::size_t>(encoding.codec)].label} + " encoding is not available in this build."});
    return prepare_audio_export_destination({.document = request.document, .asset_base = request.sources.asset_base,
        .filename = request.settings.filename, .extension = encoding.extension(),
        .replace_existing = request.settings.replace_existing});
}
#endif
} // namespace

static auto make_chart_audio_codecs_view() -> ui::chart_audio_codecs_view_t {
    ui::chart_audio_codecs_view_t view;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    for (const auto& entry : export_audio_codecs)
        view.available[static_cast<std::size_t>(entry.codec)] = audio::stream_encoder_t::can_encode(entry.codec);
#endif
    return view;
}

auto prepare_chart_audio_export(const chart_audio_export_request_t& request, std::stop_token stop)
    -> rendered_audio_export_outcome_t {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    const auto destination = validate_chart_audio_request(request);
    if (!destination) return std::unexpected(destination.error());
    if (auto valid = validate_export_cut_audio(request.document, chart_id_t{request.settings.chart},
            request.sources.asset_base, stop); !valid)
        return std::unexpected(std::move(valid.error()));
    auto cuts = make_export_cut_frames(request.document);
    if (!cuts) return std::unexpected(std::move(cuts.error()));
    chart_audio_mix_t mix;
    if (auto prepared = prepare_chart_audio_mix(request, mix); !prepared) return std::unexpected(std::move(prepared.error()));
    chart_audio_render_t render{mix, std::move(*cuts), request.settings.encoding, request.progress.get()};
    auto file = prepared_atomic_file_t::from_writer(*destination,
        [&](const std::filesystem::path& temporary) { return render.write(temporary, stop); },
        [&](const std::filesystem::path& temporary) {
            if (request.progress) request.progress->phase.store(job_phase_t::publishing);
            return verify_chart_audio(temporary, render.written_frames());
        }, stop);
    if (!file) return std::unexpected(error_t<failure_code_t>{
        stop.stop_requested() ? failure_code_t::cancelled : failure_code_t::io_failed, file.error()});
    return prepared_audio_export_t{.file = std::make_shared<prepared_atomic_file_t>(std::move(*file)),
        .destination = *destination, .replace_existing = request.settings.replace_existing};
#else
    static_cast<void>(request); static_cast<void>(stop);
    return std::unexpected(error_t<failure_code_t>{failure_code_t::unsupported, "This build has no audio encoder."});
#endif
}


auto runtime::rendered_audio_export_t::presentation_t::from(const action_t& action)
    -> const presentation_t& {
    static constexpr presentation_t range{
        .noun = "Preview audio",
        .blocked = "Preview export is busy or its selection is stale.",
        .started = "Preview audio export started.",
        .preparing = "Mixing preview audio",
        .processing = "Encoding preview audio",
        .verifying = "Verifying preview audio"};
    static constexpr presentation_t whole_chart{
        .noun = "Chart audio",
        .blocked = "Chart audio export is busy or its chart is stale.",
        .started = "Chart audio export started.",
        .preparing = "Preparing chart audio",
        .processing = "Rendering chart audio",
        .verifying = "Verifying chart audio"};
    return std::holds_alternative<ui::preview_audio_export_action_t>(action) ? range : whole_chart;
}

auto runtime::rendered_audio_export_t::presentation_t::label(job_phase_t phase) const -> std::string_view {
    if (phase == job_phase_t::preparing) return preparing;
    if (phase == job_phase_t::reading) return processing;
    return verifying;
}

runtime::rendered_audio_export_t::rendered_audio_export_t(
    task_scheduler_t& scheduler, notification_sink_t notifications)
    : notifications_(std::move(notifications)), job_(scheduler, 1,
        "Audio export could not start.", "Audio export capacity exceeded.",
        "Audio export returned no result.", async_job_destruction_policy_t::release),
      codecs_(make_chart_audio_codecs_view()) {}

auto runtime::rendered_audio_export_t::prepare(const request_t& request, std::stop_token stop)
    -> rendered_audio_export_outcome_t {
    auto exported = request;
    auto& document = std::visit([](auto& settings) -> song_document_t& { return settings.document; }, exported);
    auto song = song_for_export(std::move(document));
    if (!song) return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, std::move(song.error())});
    document = std::move(*song);
    if (const auto* range = std::get_if<preview_audio_export_request_t>(&exported))
        return prepare_preview_audio_export(*range, stop);
    return prepare_chart_audio_export(std::get<chart_audio_export_request_t>(exported), stop);
}

auto runtime::rendered_audio_export_t::start(const song_document_t& document,
    const action_t& action, const chart_audio_sources_t& sources) -> async_job_start_outcome_t {
    const auto& presentation = presentation_t::from(action);
    const auto identity = std::visit([](const auto& settings) {
        return audio_export_identity_t{.document = {.project = song_id_t{settings.project},
                                                     .revision = settings.revision},
                                       .chart = chart_id_t{settings.chart}};
    }, action);
    if (is_busy() || !identity.document.is_current(document) || !document.read_chart(identity.chart))
        return std::unexpected(error_t<failure_code_t>{failure_code_t::conflict, std::string{presentation.blocked}});

    auto progress = std::make_shared<job_progress_t>();
    auto started = job_.request([&] {
        return std::visit([&]<class Settings>(const Settings& settings) -> request_t {
            return rendered_audio_request_t<Settings>{.document = document, .settings = settings,
                .sources = sources, .progress = progress};
        }, action);
    }, identity, prepare);
    if (started) {
        presentation_ = &presentation;
        progress_ = std::move(progress);
        notifications_.post(notification_severity_t::info, notification_source_t::export_, presentation.started);
    }
    return started;
}

auto runtime::rendered_audio_export_t::poll(const document_history_t& history,
    const workspace_controller_t& workspace) -> std::optional<std::string> {
    auto completed = job_.poll();
    if (!completed) return {};
    progress_.reset();
    return publish_audio_export(*completed, history, workspace, notifications_, presentation_->noun);
}

auto runtime::rendered_audio_export_t::view() const -> ui::file_job_view_t {
    if (!progress_) return {};
    return {.active = job_.is_busy(), .cancelling = job_.is_cancel_requested(),
        .completed = progress_->completed.load(), .total = progress_->total.load(),
        .label = presentation_->label(progress_->phase.load())};
}

void runtime::rendered_audio_export_t::cancel() {
    job_.cancel(async_job_cancel_policy_t::retain_completion);
}
} // namespace wormedit::sys
