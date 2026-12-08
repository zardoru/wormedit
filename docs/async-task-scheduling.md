# Bounded asynchronous task scheduling

The core task graph is a C++20 standard-library foundation for work such as RMS
waveform generation, storyboard evaluation, rendering, and heavy exports. It uses a
fixed `std::jthread` worker pool and does not expose `std::async`. A graph is built
before submission; dependencies may only name earlier tasks, so the graph is acyclic
and its fan-in order is explicit. Outstanding capacity is clamped to at least one
when zero is supplied. The requested worker count is also at least one. When
`std::thread::hardware_concurrency()` reports `H > 0`, each pool is capped at
`max(1, H - 2)` workers; an unknown count (`H == 0`) does not cap the request.
This is a per-pool limit, not a shared process-wide budget: several pools and any
auxiliary threads can together exceed it. It does not reserve two physical cores.

The scheduler has a fixed ring queue and a maximum outstanding-node count. That count
includes tasks that are waiting on dependencies, queued, or running across all graphs.
Submission beyond the bound returns a capacity error. The bound covers scheduler
bookkeeping and queue entries, not memory that a callback allocates or keeps in its
result. Results use immutable, runtime-type-checked shared payloads so fan-in can pass
large buffers without copying them; a mismatched payload cast returns empty.

Callbacks return a success value or a typed error. The worker boundary catches thrown
exceptions and converts them to `task_threw`; exceptions do not escape into worker
threads. A failed dependency prevents its descendants from running and reports
`dependency_failed`. Graph cancellation stops queued and dependency-blocked work and
requests a stop token from active callbacks. Shutdown does the same for every graph
and joins all workers.

Cancellation is cooperative: callbacks must check their `std::stop_token` and return
promptly. A callback blocked in non-interruptible I/O can delay shutdown. The
generation guard serializes a short publication action against generation changes;
use it for actions such as swapping a completed frame or export result into the active
document. It does not cancel obsolete work by itself, and its publication callback
must not call `begin_generation()` recursively.

Callbacks must not synchronously wait on a graph handle or destroy the scheduler
that is executing them. Dependencies express continuation order; scheduler lifetime
belongs to the owning application or service thread.

An optional `task_scheduler_options_t::on_worker_start` hook runs once on each
actual worker before it takes tasks. A throwing hook is ignored and the worker
continues; the core scheduler does not depend on SDL or impose an OS policy.
Production application pools pass `background_scheduler_options()`, which requests
SDL low priority. The separate chart-preview refill worker requests high priority,
and the frame thread retains its default priority. OS rejection is nonfatal and
logs at most one warning per process and requested priority. These are best-effort
requests: neither OS acceptance nor absence of frame/audio starvation is guaranteed.

This is a bounded scheduling primitive, not a complete async runtime. It does not
provide per-task priorities, work stealing, deadlines, automatic memory accounting,
or callback preemption. Callers choose worker count and task capacity for the
platform, keep UI thread work synchronous and small, and measure whether parallel
RMS/render workloads help within their interaction and memory budgets. Deterministic
clamp/start-hook tests cover wiring and exception tolerance; actual OS priority
effectiveness and concurrent preload/playback without dropouts still need manual
validation on the target platform.


`async_job_t<Request, Payload, Identity>` owns bounded, latest-only requests on
this scheduler. Its request capture runs synchronously once, after admission, and
returns the worker-owned inputs. A named work function returns a typed payload or
task error; the shell publishes one identity-bearing completion through `poll()`.
It reaps every terminal handle, discards superseded generations, and cancels old
work only after a replacement has submitted successfully. `wait()` is for tests
and shutdown, not the frame loop. Owners retain validation and UI publication.

The default cancellation policy discards the current completion immediately;
advisory owners can explicitly retain it to collect cancellation feedback.
While the retained request is busy, `is_cancel_requested()` reports cancellation for
progress displays. Both terminal alternatives carry `cancel_requested` for the
collected generation, including when Cancel arrives after the scheduler has stored
the outcome. Owners use that flag to decide how to handle the completion.
Default teardown cancels and waits, protecting workers that borrow owner state. Owners
whose requests own all their inputs can explicitly release handles on destruction
without cancelling or waiting, preserving nonblocking session reset. Their existing
scheduler shutdown remains
responsible for joining workers. These policies do not change scheduler capacity,
priorities, cooperative stop points, or domain cleanup/publication rules.


Single-flight handle records live inline; larger bounds reserve vector storage at
construction. Lazy single-flight owners construct the shell in place without a
heap allocation for the shell or its handle list. Moves transfer outstanding
handles and generations. Referenced resources must still outlive the receiving
job.

Waveform analysis runs on this shell. `waveform_job_t` serves the transport, selected-channel,
stem, minimap and detail analyses. The detail pass beside playback is a single-flight
`waveform_job_t` that first copies the live preview's decoded blocks into its cache. It
cancels with the retained-completion policy: a cancelled pass keeps the job busy until it
stops, and its result is dropped. The Compose filter-bank passes (`whole_song_task_t` for
the whole-song analysis and onsets, `compose_audio_detail_job_t` for the viewport detail)
are single-flight jobs whose requests own their inputs, so they release handles without
waiting. A failed pass keeps its binding or range and is retried only after the song or
view changes.

These existing services retain explicit scheduler orchestration and domain policy:

- Metadata import-copy (`metadata_asset_t`) retains receipts for orphan cleanup
  after the shared copy scheduler joins.
- Autosave (`native_project_autosave_loop_t`) serializes coordinator progress,
  deferred explicit saves, retry and session changes.
- Audition source probes drain a registry queue with fan-out and synchronized
  failure exchange.
- Resident loading (`resident_sample_loader_t`) owns progress, priorities and
  budget retries; it cancels old work before attempting replacement submission.

The device refill workers service live playback clocks. Chart preview and
one-shot audition share bounded block planning and stop at the first failed block
in a plan. Preview orders each source's blocks by frame, admits plans against
cache capacity, and retries transient decode failures on later refills. Audition
preserves clip order for failure reporting, checks resident PCM first, and
ends refill on failure or completion. A generation replaced during decode
reports stale in both sessions and is filtered at the device boundary. Scrub
plans for needle direction and speed, decodes one missing block at a time, and
skips failed keys until the next scrub.

Selected project/chart opening uses `project_open_runtime_t` over `async_job_t`.
The request owns its path, encoding choice and advisory atomic byte counters.
Cancellation retains busy state until terminal collection; the runtime also rejects
successful results collected after Cancel. The application checks the captured
document stamp and project-session generation before encoding retry or session
publication. Native/imported identity and recent paths change only after success.
Parser calls are not preemptible; cancellation during parsing discards the result.

The application projects project file-job progress and routes Cancel from one active
record. Project save, resource copy, metadata import-copy, rendered audio, slicing
and output publication use that record for admission. Project replacement may
supersede an open; an explicit save waits for it. The Setup conversion preview
keeps its separate cancellation control.

Rendered-audio ranges and whole charts share one single-flight runtime. Their
workers keep their own rendering and encoder choices. Terminal collection checks
for cancellation before publishing the verified temporary file against the
captured project revision and chart selection. The update checker also uses
single-flight scheduling on the application's resource worker pool. It reads and
writes the daily automatic-attempt file in its worker, counts failed fetches
toward that limit, and leaves it untouched on manual checks. The application
collects the status and posts notifications, and cancels and joins the check before
shutting down that pool.

Export and conversion preview share cooperative conversion execution controls.
Their progress counts serialized/reimported artifacts; publication switches to its
staging artifact counters. Cancellation stays busy until terminal collection, and
preview discards a successful result collected after Cancel. Export retains its
publication receipt and reports completed output even after a late stop. The scheduler can replace a successful result on cancellation,
so output export keeps a domain receipt beside the async result and reads it only
after terminal collection. Shutdown joins the scheduler before dropping the
receipt. Automatic
music mappings are planned before conversion but copied only inside the publisher's
private staging directory. Individual writers and filesystem calls are not preempted.
