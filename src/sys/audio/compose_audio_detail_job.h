#pragma once

#include "sys/audio/compose_audio_analysis.h"

#include <wormedit/audio/source_registry.h>
#include <wormedit/core/async_job.h>

#include <memory>
#include <optional>
#include <stop_token>

namespace wormedit::sys {

// The detail pass around the viewport, on the shared async job shell: its latest result, the
// range of the latest pass (kept after a failure, so it is retried only once the view moves
// on), and one pass at a time. A pass that falls behind scrolling finishes, then the next one
// starts from where the view is by then. Requests own their inputs (the registry outlives the
// job), so dropping it releases the handle without waiting.
class compose_audio_detail_job_t {
  public:
    compose_audio_detail_job_t(audio::decoded_source_registry_t& sources, task_scheduler_t& scheduler)
        : sources_(sources),
          job_(scheduler, 1, "audio detail analysis request is incomplete",
               "the previous audio detail analysis has not stopped yet",
               "audio detail analysis returned no typed result",
               async_job_destruction_policy_t::release) {}

    [[nodiscard]] auto result() const noexcept -> const compose_audio_analysis_t* { return result_.get(); }
    [[nodiscard]] auto range() const noexcept -> const std::optional<compose_audio_analysis_t::range_t>& {
        return range_;
    }
    [[nodiscard]] auto is_busy() const noexcept -> bool { return job_.is_busy(); }

    void reset() noexcept {
        job_.cancel();
        result_.reset();
        range_.reset();
    }

    // Keeps a finished pass's result; a failed pass leaves the previous one.
    void collect() {
        const auto completed = job_.poll();
        if (completed && *completed && completed->value().payload && *completed->value().payload)
            result_ = *completed->value().payload;
    }

    void request(const audio::decoded_source_binding_t& binding, compose_audio_analysis_t::range_t range) {
        const auto started = job_.request(
            [&] { return request_t{.sources = &sources_, .binding = binding, .range = range}; },
            binding.asset, analyze);
        if (started) range_ = range;
    }

  private:
    using payload_t = std::shared_ptr<const compose_audio_analysis_t>;
    struct request_t {
        audio::decoded_source_registry_t* sources{};
        audio::decoded_source_binding_t binding;
        compose_audio_analysis_t::range_t range;
    };
    using job_t = async_job_t<request_t, payload_t, asset_id_t>;

    [[nodiscard]] static auto analyze(const request_t& request, std::stop_token stop)
        -> job_t::work_outcome_t {
        return compose_audio_analysis_t::from(*request.sources, request.binding, request.range, stop);
    }

    audio::decoded_source_registry_t& sources_;
    job_t job_;
    std::shared_ptr<const compose_audio_analysis_t> result_;
    std::optional<compose_audio_analysis_t::range_t> range_;
};

} // namespace wormedit::sys
