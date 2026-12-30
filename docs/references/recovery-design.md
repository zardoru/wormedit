# Autosave and crash-recovery design

Status: reviewed planning contract; atomic primary/recovery publication, the
headless five-minute autosave coordinator, bounded startup scanning,
recovery-action/quarantine execution, the generation-checked recovery banner,
SDL-based per-user recovery-directory discovery, and the periodic application
autosave loop are implemented. The loop checks dirty revisions against the
monotonic five-minute coordinator, captures one immutable document snapshot,
and submits bounded serialization/publication to a one-worker, one-task
scheduler. Checksummed command journaling, valid-prefix replay and startup recovery
are implemented. Crash-marker backends remain planned.

## Recovery artifacts

Recovery always serializes the versioned native project document, even when the session began from a standalone BMS, SM/SSC, osu!mania, BMSON, or later Quaver file. This retains multiple difficulties, editor metadata, semantic layers, selections needed for recovery, format provenance, and generator recipes that an interchange file cannot carry. Timing links retain their designated source identities, local overrides, identity mappings and resolved data in this same native payload.

For a saved native project, the primary autosave is adjacent to it and named `<project-filename>.bak`. An untitled or import-only session uses `<stable-project-id>.bak` in the platform application-recovery directory and records the original source path. External audio/image/video assets are referenced with identity hashes rather than copied every five minutes.

Each backup envelope contains:

- recovery format and native project schema versions;
- stable project/session IDs;
- source and intended project paths;
- monotonically increasing document revision and last explicit-save revision;
- UTC write time and monotonic session sequence;
- payload length and a strong payload checksum;
- a complete native project payload;
- optional validated command-journal position.

## Five-minute autosave contract

The application loop checks the coordinator using a monotonic clock and
document dirty state. Saved native projects use an adjacent
`<project-filename>.bak`; untitled and import-only sessions use
`project-<stable-project-id>.wormedit.bak` in SDL's per-user recovery directory.
At most one immutable snapshot is queued at a time. The document copy happens
on the caller thread; bounded serialization, validation, and publication run on
the scheduler worker. A failed publication leaves the previous backup intact,
reports its diagnostic in the application status, and retries after 30 seconds.
A long-running export or waveform job does not reset the cadence. Recovery into
the live session is held until an autosave worker finishes, then starts a new
autosave cadence using the recovered artifact's session sequence and explicit
save baseline.

Write `<name>.bak.tmp` in the same directory, serialize completely, flush it, read/validate its envelope and payload, flush the containing directory where supported, and atomically replace `<name>.bak`. If serialization, space, permission, flush, checksum, or validation fails, retain the previous known-good `.bak` and show a non-modal diagnostic. Stale temporary files are recognized and validated separately at startup; they never outrank a valid completed backup merely by timestamp.

An explicit successful project save records its revision and is flushed/validated before any backup cleanup. On a clean close, a backup no newer than that saved revision may be removed or retained according to the user's recovery-retention setting. A newer backup is never silently deleted.

## Reopening and recovery

Opening a project and application startup both search for a matching `.bak`, untitled recovery entries, a crash marker, and any command journal. Validate each candidate independently before comparing it with the primary file. Use project ID and revision first and timestamps only as supporting evidence, since clocks can move.

The implemented scanner covers the primary, adjacent `.bak`, caller-supplied recovery entries and directories, and interrupted same-directory primary/recovery temporary files. At application startup SDL resolves and creates Wormedit's per-user preference directory, appends its `recovery` subdirectory to the bounded scan, and the headless scanner examines its regular files. The scanner validates raw native projects separately from checksummed recovery envelopes, applies bounded candidate/file/total-byte/diagnostic limits, ranks only within one project identity, and attaches a size plus SHA-256 scan ticket to each fully-read artifact. The headless action executor rereads and validates that exact content before returning a read-only/session document or mutating anything. Recover-into-session requires the caller's expected current ID/revision (or an explicitly empty session) and confirms it still matches the scanned primary. Save-as is create-only and cannot target the primary. Discard and recommended quarantine move only the selected artifact to a unique same-directory quarantine name, verify the moved content, and attempt restoration if verification fails; the scanner itself never mutates files. A bounded backend-neutral controller converts scans into clipped scalar banner rows and typed action tokens. Every token is bound to a scan generation and displayed row/candidate identity; replacing a scan or successfully moving an artifact invalidates prior tokens before another action can reach storage.

If a valid backup is newer than the explicit save, show a recovery banner before editing with actions to inspect it read-only, recover it into the session, save it as a new project, or discard it. Never overwrite the primary project merely because a backup exists. Show the saved and backup revisions/times plus a document-level change summary when both can be decoded. If the primary is missing or corrupt and the backup is valid, recommend recovery while retaining the corrupt original for inspection.

If a crash marker exists but the primary save validates and no newer valid backup exists, atomically create the `.bak` from that known-good primary before continuing, as requested. Do not overwrite a newer valid recovery snapshot. Corrupt backups are only quarantined after an explicit action and never loaded or used to replace a primary file. Choosing discard is explicit and moves only the selected, scan-ticket-matching recovery generation into quarantine after confirming the primary/session baseline; the original remains recoverable under its quarantine name.

## Command journal

The live history publication boundary captures every accepted command and Undo/Redo
as a complete native post-state, prior revision, command label and monotonic journal
sequence. On the worker, journal version 2 stores a compact native `seed`, followed by
id-keyed `delta` records containing accepted values. Version 1 full-state journals remain
readable; extending one requires a checkpoint first. No command intent is replayed.
Each record's SHA-256 covers its payload and metadata; a seed also checksums its native
payload, and each delta names the preceding sequence and record checksum.
Audio and other external assets remain referenced; relative paths are anchored on the
worker using the same recovery target as autosave.

The differ compares typed chart/measure collections before encoding changed values
with the native codec's own serializers. Other stable-ID collections, including scoped
BMS nodes and inactive content items, compare typed values before encoding only
changed values with the same upsert/remove and explicit-order algebra. Unchanged immutable BMS owners skip encoding unless the shared catalog changed.
Fields without stable identities are replaced whole. The codec's scalar-field and
collection definitions are shared with the differ; native schema and explicit-save
formatting are unchanged.

A segment starts with a seed. A failed, skipped or overflowed publication cannot be
bridged by a delta. The writer reseeds after a checkpoint, after 128 deltas, for legacy
BMS/schema comparisons or an unsupported/ambiguous difference, and when a delta record
exceeds half a conservative lower bound on the next seed size. This bound subtracts
removed/replaced bytes and ignores additions; it can request a seed early. Reopening
a writer at a delta tail also reseeds because that lower bound is not persisted.
Reopening a seed that requires native migration reseeds as well: the migrated domain
snapshot cannot stand in for its old encoded delta base.

A timing-source edit and all propagated dependents form one journal record. Local
overrides, remembered sources, relinking and Undo restore complete resolved snapshots;
replay does not rerun propagation. A torn final record leaves the preceding complete
graph available, and autosave cursors cover the whole propagated publication. The
[timing-link verification](../chart-editor-plan/tasks/timing-links.md) checks native
save/reopen, checkpointed replay, truncation and isolated crash/restart recovery.

Serialization and file publication run through `async_job_t` on the autosave scheduler.
Ordinary edits enqueue their immutable snapshots without waiting for recovery I/O.
The writer owns its generation and validated prefix, checks the expected file length
before appending, and avoids parsing its own output. Recovery independently verifies
every record, parses each segment seed into an encoded native tree once, and applies
its deltas transactionally using cached collection positions. It runs the native reader
and full validation once on the final state of each segment before exposing a snapshot.
Structural, checksum and chain failures stop at the preceding record, whose resulting
state must pass that same validation. Compaction and reopened writers use this replay. A native validation failure falls
back to the latest seed with a diagnostic. The scanner and recovery actions consume
one validated snapshot.
The default bounds are four queued snapshots, 3.5 GiB per file, 3 GiB plus 64 KiB per
record, and 1,024 records. Native payloads have a separate 1.5 GiB byte budget and a
110 million JSON-value budget. Recovery scans cap each file and total reads at 3.5 GiB. Reaching a bound or encountering a write failure requests an early full
checkpoint using the existing autosave coordinator and retry policy. Explicit durability
boundaries flush the journal and any required checkpoint before reporting success.
Prior artifacts remain available when storage fails, with a recovery warning.

Saved projects use an adjacent `<project>.bak.journal-<generation>`; untitled/imported
sessions use the corresponding recovery-directory target. New generations preserve
unresolved artifacts. Opening/startup discovers journals under the existing candidate,
directory and byte budgets. JSON parsing uses the dependency with record depth, node,
duplicate-key and payload bounds. A bad checksum, malformed post-state, revision gap,
delta sequence gap, wrong base or torn final record stops replay at the validated prefix.
A new seed may cross a skipped sequence because it is independently complete. Identical
duplicates are idempotent. A corrupt journal never prevents another valid backup from
being offered.

Autosave captures a path/sequence cursor with its immutable document. Recovery
envelope version 2 adds that cursor and its checksum; envelopes without a cursor retain
version 1, and both are readable. Only a successfully flushed backup acknowledges
compaction, and directory-sync warnings retain the journal. Records newer than the
captured cursor survive. Compaction retains the newest seed at or before the first
retained delta, including any covered deltas needed to reach it. A completed checkpoint
can remove earlier independent segments and its covered unusable tail; an unread limit refuses compaction. Recovery sequence floors continue
across generations, and cursor-aware ranking handles Undo's decreasing numeric revision.
Explicit Save records the resulting baseline, including edits made while Save ran.

The scanner's ticket covers the entire journal, including a corrupt tail. Existing
Inspect/Recover/Save-as/Discard actions revalidate that exact artifact before using its
validated post-state; journal replay adds no automatic primary overwrite or new replay UI.

## Crash handling

Use a small `crash_backend_t` platform boundary:

- Windows installs an unhandled-exception boundary and may write a minidump through a separately tested optional backend.
- Linux and macOS install handlers for the fatal signals that can be handled meaningfully and retain the platform's normal crash reporting/core-dump behavior.
- The application entry point catches otherwise-unhandled C++ exceptions and reports them through the same recovery coordinator.

A fatal signal/exception handler must not traverse the document, allocate memory, take ordinary mutexes, run Lua, call UI/audio code, or invoke the project serializer. Those operations are unsafe when process state may already be corrupt. The lowest-level handler writes only a fixed-size crash marker and minimal preallocated diagnostic data using platform-safe operations, then terminates or chains to the platform handler.

For failures caught at the application boundary while the process remains coherent, request and validate an emergency native-project backup through the normal recovery coordinator before shutdown. For hard faults, recovery comes from the last validated five-minute snapshot plus an optional checksummed append-only command journal maintained during normal operation. A later watchdog/helper process may own the last prevalidated snapshot if testing shows that a tighter hard-crash recovery window is required.

Crash reports contain build ID, platform, exception/signal code, thread identifier, and stack/minidump data where available. Project content and absolute asset paths are not uploaded automatically. On the next start, the UI links the crash marker to the matching recovery candidates and clears it only after the user resolves or dismisses recovery.

## Required tests

- fake-clock tests at just before, exactly at, and just after five minutes, repeated intervals, clean/dirty transitions, long-running jobs, and clock discontinuities;
- atomic-write fault injection for serialization, short write, disk full, permission, flush, rename, checksum, and re-open validation failures;
- proof that every failure retains both the primary project and previous known-good `.bak`;
- startup matrices for missing/valid/corrupt primary, backup, temporary file, journal, and crash marker with older/equal/newer revisions and misleading timestamps;
- recovery of untitled and imported standalone-format sessions into a complete native project;
- command-journal truncation, corrupt record, duplicate record, revision gap, replay failure, and idempotent replay cases;
- clean-close cleanup and newer-backup retention;
- application-boundary exception tests that produce an emergency backup only after validation;
- isolated subprocess crash tests for supported signals/exceptions, including crashes while the document lock, allocator, serializer, audio callback, and autosave worker are active;
- verification that the low-level handler performs only its allowed fixed-size operations, does not deadlock, and leaves the last validated backup readable;
- Windows, macOS, and Linux startup/recovery integration tests, plus optional Windows minidump and POSIX core/crash-report checks where CI permits them.

### Large authored projects

Current-schema native saves emit the existing JSON envelope and field order.
Authored note arrays are written incrementally. The reader checks byte length
before parsing and enforces value-count and nesting limits as it reads JSON.
It normally decodes authored notes while each measure is in memory. Releasing
a measure's note array frees space in the retained JSON budget. All its values
still count toward the input limit. Ordinary loads reuse the canonical shape
of a plain note. Notes with variable containers use their own serialized shape. Journal
replay retains original JSON tokens and expands an array when a delta addresses
its notes. The same native shape, numeric and graph checks apply to the final
snapshot.

For native loads of at least 8 MiB, the desktop reader can index the original
byte ranges of authored note arrays during a SAX pass. It parses the remaining
project with empty arrays, then decodes each range into its original measure
slot. The calling thread participates alongside up to seven workers. The
reader reduces concurrency so the retained tree and one array per worker fit
the materialized value budget, even if every worker gets an array as large as
the largest one. Workers finish before the source buffer is released. Whole
project validation still runs before a recovery candidate is offered.

The sequential reader handles older schemas, ambiguous array mappings, browser
builds, inputs with more than 64 MiB outside the note arrays, and loads without
room for two workers. These thresholds select an implementation and do not
change the file format or acceptance limits.

The retained JSON tree and a materialized note array share a two-million-value
budget. Older schema migrations, generated content, scoped BMS programs and
non-note collections still use the materialized JSON tree. The APIs and recovery
wrappers still retain complete byte buffers, so large saves and recovery consume
several GiB of memory even without a project-sized note DOM. Journal appends and
recovery scans continue to enforce their own byte and record budgets.

The opt-in Release cases in `wormedit_performance_tests` exercise 32 difficulties
with 168,000 keysounded taps each. Run `[.large-project]` for history priming,
full validation and single-note transaction timings. Run `[.large-roundtrip]`
for native publication and reopen, recovery scan and action, and journal seed and
delta replay. Use `[.large-recovery]` or `[.large-journal]` to measure either
case in a fresh process. These cases are outside CTest discovery.

Recovery publication moves the native bytes into the envelope writer, then
validates the embedded project after the writer releases its buffers. The reader
checks the flat envelope and collects its fields in one JSON pass. The payload
still needs a separate native decode. The scanner keeps one immutable snapshot
for the preferred candidate. Its notes share storage with the scan result until
edited. The controller drops the public documents before presenting choices.
Actions still reread the file and verify its size and digest. Only a matching
digest, candidate kind and codec limits allow snapshot reuse. Other candidates
and changed limits require a fresh decode. The storage benchmark keeps the
source song alive throughout the action and does not include a separate primary
file. A session with a primary must also recheck that primary.

In a local Release run, full document validation took 323 ms and priming history
took 341 ms. The first note edit took 6 ms to create and mutate its transaction
snapshot and 17 ms to commit. The last-note label command took 25 ms end to end.
The cache still validates every changed chart in full, so edit cost depends on
the size and number of changed charts and on any changes to the catalog.

The same fixture produced a 1,267,733,597-byte native file and a
1,484,130,021-byte recovery envelope. In the original Release round trip, native
publication and standalone reopen took 126 s and 97 s. Recovery publication
took 164 s, and recovery scan plus action took 241 s. Peak process RSS across
those checks was about 9.2 GiB. Publication includes semantic preflight and
reopening the durable temporary file.

With single-pass envelope reading, the isolated recovery case took 139 s to
publish, 110 s to scan and 108 s to restore. Process RSS peaked at 8.6 GiB
during restore. The original 9.2 GiB measurement also included the native
round trip, so the two peaks are not directly comparable. In matched runs
of recovery alone with two full-length difficulties, peak RSS fell from
705 MiB to 634 MiB. These are single local runs, not timing thresholds.

After direct measure decoding and preferred snapshot reuse, the isolated
recovery case took 100.5 s to publish, 67.1 s to scan and 6.35 s to recover
into the session. Peak process RSS was 8.2 GiB. Reusing a snapshot trades
memory while the prompt is open for a faster action. The scan still has to
decode the entire project before it can recommend a candidate.

With limits checked during JSON decoding and OpenSSL 3 available on Linux,
the same isolated case took 77.5 s to publish, 45.9 s to scan and 1.59 s to
recover. Peak process RSS was 8.2 GiB. A separate two-difficulty profile
before this change attributed 2.81 s of a 3.90 s scan to native parsing,
0.65 s to both checksums, 0.39 s to envelope parsing and 0.045 s to reading
the file. Disk latency will vary with filesystem caching.

With the indexed reader and eight decoding threads available on the same
Linux machine, isolated recovery took 48.7 s to publish, 21.1 s to scan and
1.55 s to restore. Peak process RSS was 6.6 GiB. A separate full-size native
round trip took 36.8 s to publish and 13.4 s to reopen, peaking at 5.0 GiB.
These are elapsed times. The reader uses more CPU cores during decoding and
the startup scan still waits for all candidates to be validated.

The journal run wrote a 1,484,130,751-byte seed-and-delta file. The seed
append took 43 s and the note delta took 31 ms. Replay checked the updated
note and all authored measure data against the expected project.
