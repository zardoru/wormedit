#pragma once

#include <wormedit/audio/source_registry.h>
#include <wormedit/audio/waveform.h>
#include <wormedit/core/async_job.h>

#include <atomic>
#include <memory>
#include <optional>
#include <stop_token>

namespace wormedit::sys {

// One background pass over the whole song audio, run once per binding: `T::from(sources,
// binding, stop, progress)` builds the result. A failed pass keeps its binding, so it is retried
// only once the song changes. The pass runs on the shared async job shell; it owns its inputs
// (the registry outlives the job), so dropping it releases the handle without waiting.
template <class T> class whole_song_task_t {
  public:
    whole_song_task_t(audio::decoded_source_registry_t& sources, task_scheduler_t& scheduler)
        : sources_(sources),
          job_(scheduler, 1, "whole-song analysis request is incomplete",
               "the previous whole-song analysis has not stopped yet",
               "whole-song analysis returned no typed result",
               async_job_destruction_policy_t::release) {}

    [[nodiscard]] auto binding() const noexcept -> const std::optional<audio::decoded_source_binding_t>& {
        return binding_;
    }
    [[nodiscard]] auto result() const noexcept -> const std::shared_ptr<const T>& { return result_; }
    [[nodiscard]] auto is_pending() const noexcept -> bool { return job_.is_busy(); }
    [[nodiscard]] auto percent() const noexcept -> unsigned {
        return progress_ ? progress_->load(std::memory_order_relaxed) : 0;
    }

    void reset() noexcept {
        job_.cancel();
        binding_.reset();
        result_.reset();
        progress_.reset();
    }

    // Drops the result when the song or its decoded source changed, collects a finished pass,
    // and starts one for the song when `requested` and none has run for it yet.
    void service(std::optional<asset_id_t> asset, const audio::waveform_t* waveform, bool requested) {
        if (binding_ && (!waveform || asset != binding_->asset || waveform->key.source != binding_->source))
            reset();
        if (!waveform || !asset) return;
        if (job_.is_busy()) {
            collect();
            return;
        }
        if (requested && !binding_) start(*asset, *waveform);
    }

  private:
    using payload_t = std::shared_ptr<const T>;
    struct request_t {
        audio::decoded_source_registry_t* sources{};
        audio::decoded_source_binding_t binding;
        std::shared_ptr<std::atomic<unsigned>> progress;
    };
    using job_t = async_job_t<request_t, payload_t, asset_id_t>;

    [[nodiscard]] static auto analyze(const request_t& request, std::stop_token stop)
        -> typename job_t::work_outcome_t {
        return T::from(*request.sources, request.binding, stop, request.progress.get());
    }

    void collect() {
        const auto completed = job_.poll();
        if (completed && *completed && completed->value().payload)
            result_ = *completed->value().payload;
    }

    void start(asset_id_t asset, const audio::waveform_t& waveform) {
        const auto found = sources_.binding(asset);
        if (!found || found->source != waveform.key.source) return;
        auto counter = std::make_shared<std::atomic<unsigned>>(0);
        const auto started = job_.request(
            [&] { return request_t{.sources = &sources_, .binding = *found, .progress = counter}; },
            asset, analyze);
        if (!started) return;
        binding_ = *found;
        progress_ = std::move(counter);
    }

    audio::decoded_source_registry_t& sources_;
    job_t job_;
    std::optional<audio::decoded_source_binding_t> binding_;
    std::shared_ptr<const T> result_;
    std::shared_ptr<std::atomic<unsigned>> progress_;
};

} // namespace wormedit::sys
