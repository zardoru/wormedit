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

Both startup and Open search for the adjacent `.bak`, project journals and interrupted temporary files. Startup also checks the crash marker and per-user recovery directory. After the primary, backup and explicit entries, the scanner admits local journals in descending modification-time order before spending the remaining budget on the general directory. Validate each candidate independently before comparing it with the primary file. Use project ID and revision first and timestamps only as supporting evidence, since clocks can move.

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
version 1, and both are readable. A successfully flushed backup or an explicit save covering the live revision
acknowledges compaction. Directory-sync warnings retain the journal. Records newer than the
captured cursor survive. Compaction retains the newest seed at or before the first
retained delta, including any covered deltas needed to reach it. A completed checkpoint
can remove earlier independent segments and its covered unusable tail; an unread limit refuses compaction. Recovery sequence floors continue
across generations, and cursor-aware ranking handles Undo's decreasing numeric revision.
Explicit Save retires the current writer’s generation when the saved revision covers
all edits. Edits made while Save ran remain recoverable against the updated baseline.
An unresolved adjacent backup stays in place. The new session writes its autosaves to
a separate checkpoint under the same journal prefix so the next scan can find both.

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
Three kinds of array make a project large: a measure's notes, its BGM events,
and the content items of a scoped BMS chart. `native_record_text.cpp` writes
each of their records directly as text and reads that exact text back, without a
JSON tree. The field names come from `native_record_fields.h`, which the JSON
conversions also use. The reader accepts only what the writer can produce, so
accepted records already have the saved shape. Whitespace, reordered or missing
fields and other number spellings all go to the JSON library, which decides
whether they are valid.

`native_project_tree.cpp` holds a project as JSON with those arrays taken out.
It looks for them in 1 MiB sections of the file on up to eight threads and
decodes them where they lie. The rest of the project, with empty arrays in their
place, goes through the JSON parser. An array's position in that text says where
its records belong. If one turns up anywhere else, or the project has an older
schema, everything is read as JSON. Byte, value-count and nesting limits count
the original text, including the records that never become JSON. Browser builds
do the same work on one thread. Whole-project validation still runs before a
project is accepted.

Journal replay works on the same tree, and a delta changes the records in place.
The same native shape, numeric and graph checks apply to the final snapshot.

Recovery files and journal records hold the project as one JSON string.
`embedded_payload.cpp` escapes and unescapes that string directly, in parallel.
It writes the JSON library's bytes and reads the escapes that library writes.
Text with other escapes goes through the library's parser. The checksums, the
envelope checks and the native decode of the payload are unchanged.

Everything else shares a budget of 16 million JSON values, about 100 bytes each:
older schemas, generated content, sound channels, timing and SV. The APIs and
recovery wrappers still retain complete byte buffers, so large saves and recovery
consume several GiB of memory. Journal appends and recovery scans continue to
enforce their own byte and record budgets.

Undo history holds whole documents that share what an edit left alone. A
measure's notes, its BGM events and a sound channel's events are each one shared
buffer (`shared_records_t`). A BMS chart's items are shared in blocks of 256
(`shared_blocks_t`), so moving a note copies one block. A scoped BMS difficulty
also caches the chart it projects, which is far larger than its items. Undo and
Redo steps drop theirs, except for the nearest step each way, and build it again
when an undo reaches them.

The opt-in Release cases in `wormedit_performance_tests` exercise 32 difficulties
with 168,000 keysounded taps each. Run `[.large-project]` for history priming,
full validation and single-note transaction timings. Run `[.large-roundtrip]`
for native publication and reopen, recovery scan and action, and journal seed and
delta replay. Use `[.large-recovery]` or `[.large-journal]` to measure either
case in a fresh process. These cases are outside CTest discovery.

Recovery publication releases the native bytes once the envelope holds them,
then validates the embedded project. The scanner keeps one immutable snapshot
for the preferred candidate. Its notes share storage with the scan result until
edited. The controller drops the public documents before presenting choices.
Actions still reread the file and verify its size and digest. Only a matching
digest, candidate kind and codec limits allow snapshot reuse. Other candidates
and changed limits require a fresh decode. The storage benchmark keeps the
source song alive throughout the action and does not include a separate primary
file. A session with a primary must also recheck that primary.

In a local Release run, full document validation took 314 ms and priming history
took 325 ms. The first note edit took 3 ms to create and mutate its transaction
snapshot and 16 ms to commit. The last-note label command took 21 ms end to end.
The cache still validates every changed chart in full, so edit cost depends on
the size and number of changed charts and on any changes to the catalog.

The same fixture produces a 1,267,733,597-byte native file and a
1,484,130,021-byte recovery envelope. These are single local runs on an 8-core
Linux machine with OpenSSL 3 and temporary files in memory, not timing
thresholds. Disk latency comes on top. "DOM" built JSON for every note, "Indexed"
decoded note arrays on eight threads, and "Direct" is the current codec.

| Step | DOM | Indexed | Direct |
|---|---:|---:|---:|
| Publish native file | 126 s | 36.0 s | 3.9 s |
| Read and reopen native file | 97 s | 12.2 s | 1.6 s |
| Publish recovery file | 164 s | 48.3 s | 6.3 s |
| Scan recovery file | | 20.0 s | 3.6 s |
| Restore the scanned snapshot | | 1.5 s | 1.5 s |
| Append journal seed | | 33.2 s | 4.5 s |
| Append one-note journal delta | | 34 ms | 27 ms |
| Replay journal | | 71.0 s | 3.8 s |

The DOM version took 241 s to scan and restore together. Publication includes
semantic preflight and reopening the durable temporary file. A scan still
decodes the entire project before it can recommend a candidate.

Peak process RSS is 3.7 GiB for the native case, 4.8 GiB for recovery and 5.0 GiB
for the journal. Each includes the 1.0 GiB source song. Most of the rest is another
decoded copy of the notes, at 192 bytes each, and whole-file byte buffers. A note
keeps its label, osu! hitsample and source text behind one pointer each
(`shared_optional_t`, `shared_text_t`), so a note without them pays 8 bytes per
field and copies of a note share them.

Scoped BMS difficulties were measured with generated files whose objects all name
a sound, 60% of them background music. "Before" is the commit this work started
from. It could save eight such difficulties and refused twelve.

| Step | 1 × 40,000 objects, before | now | 8 × 8,000 objects, before | now |
|---|---:|---:|---:|---:|
| Save | 440 ms | 70 ms | 1,060 ms | 238 ms |
| Load | 1,251 ms | 115 ms | 2,499 ms | 215 ms |
| Move one note | 287 ms | 3.9 ms | 225 ms | 7.3 ms |
| Delete 1,000 notes | 1,391 ms | 28 ms | | |
| Replay a journal of two edits | 3,107 ms | 339 ms | | |

Four difficulties of 168,000 objects save in 0.5 s and load in 0.6 s. Applying
a one-note drag took 298 ms before projection reuse, 32.6 ms with projection
reuse alone and 10.5 ms with validation reuse. Those fixtures have no holds.
On one difficulty of 168,000 objects with 995 additional holds, validation
reuse reduced the same tap move from 60.8 ms to 10.1 ms.

The one-note timings are medians of nine drags to the next 1/32 step on
different measures, excluding gesture start and preview. The charts have
one unconditional Chart node and an exact grid. Branches, grid changes and
edits to hold endpoints still require a fresh playback projection.
See [Reusing a projection](../architecture.md#reusing-a-projection).

The same four-difficulty project was used to measure larger selections.
Previously, more than 64 updates forced a fresh projection. These are median
apply times over seven drags of consecutive taps by one 1/32 step, with Undo
between drags. Each run checked every moved note's ID and destination.

| Taps moved | Before batching | After batching |
|---:|---:|---:|
| 64 | 13.5 ms | 12.9 ms |
| 65 | 147.9 ms | 12.8 ms |
| 1,000 | 174.4 ms | 15.3 ms |
| 4,096 | 276.7 ms | 22.6 ms |
| 10,000 | 732.8 ms | 32.6 ms |

These runs started near measure 20. Starting near measure 815, moving 10,000
taps took 45.4 ms to apply. Preview took 7.1 ms and 7.2 ms respectively.
These measurements exclude rendering and do not cover mixed selections.

The remaining limits are the totals: 1.5 GiB of text and 110 million JSON values.
The fixture above uses 1.27 GB, and saves as well with BGM events in place of its
notes. A scoped BMS item takes about 330 bytes, so the limits allow for about 4.4
million of them.
