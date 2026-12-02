#pragma once

#include <wormedit/audio/source_registry.h>
#include <wormedit/audio/waveform.h>
#include <wormedit/core/task_graph.h>

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>

namespace wormedit::sys {

// One background pass over the whole song audio, run once per binding: `T::from(sources,
// binding, stop, progress)` builds the result. A failed pass keeps its binding, so it is retried
// only once the song changes.
template <class T>
struct whole_song_task_t {
    std::optional<audio::decoded_source_binding_t> binding;
    std::shared_ptr<const T> result;
    std::shared_ptr<std::atomic<unsigned>> progress;
    task_graph_handle_t worker;
    std::optional<task_id_t> task;

    void reset() {
        if (worker) worker.cancel();
        worker = {};
        task.reset();
        binding.reset();
        result.reset();
        progress.reset();
    }

    [[nodiscard]] auto percent() const noexcept -> unsigned {
        return progress ? progress->load(std::memory_order_relaxed) : 0;
    }

    // Drops the result when the song or its decoded source changed, collects a finished pass,
    // and starts one for the song when `requested` and none has run for it yet.
    void service(audio::decoded_source_registry_t& sources, task_scheduler_t& scheduler,
                 std::optional<asset_id_t> asset, const audio::waveform_t* waveform, bool requested) {
        if (binding && (!waveform || asset != binding->asset || waveform->key.source != binding->source))
            reset();
        if (!waveform || !asset) return;
        if (task) {
            collect();
            return;
        }
        if (requested && !binding) start(sources, scheduler, *asset, *waveform);
    }

private:
    void collect() {
        const auto outcome = worker.outcome(*task);
        if (!outcome) return;
        result = task_value_cast<T>(*outcome);
        worker = {};
        task.reset();
    }

    void start(audio::decoded_source_registry_t& sources, task_scheduler_t& scheduler, asset_id_t asset,
               const audio::waveform_t& waveform) {
        const auto found = sources.binding(asset);
        if (!found || found->source != waveform.key.source) return;
        auto counter = std::make_shared<std::atomic<unsigned>>(0);
        task_graph_t graph{1};
        const auto created = graph.create_task({}, [&sources, song = *found, counter](
            std::span<const task_outcome_t>, std::stop_token stop) {
            return task_value_t::from(T::from(sources, song, stop, counter.get()));
        });
        if (!created) return;
        auto submitted = scheduler.begin(std::move(graph));
        if (!submitted) return;
        worker = std::move(submitted.value());
        task = *created;
        binding = *found;
        progress = std::move(counter);
    }
};

} // namespace wormedit::sys
