# Architecture and structure audit · 2026-12-04

Commit `9560f8ec`. A read-only audit across eight lanes: core edit pipeline, core domain, formats,
sys/app, Compose (sys + frontend contracts), the Nuklear backend, audio, and a cross-layer pass. The
house rules in [code-style.md](../chart-editor-plan/decisions/code-style.md) and
[code-style-frontend.md](../chart-editor-plan/decisions/code-style-frontend.md) were the baseline.
Items that earlier audits already track (the navigation audit's journal and replay items, the
scheduler exceptions in [async task scheduling](../async-task-scheduling.md), and the legacy sites in
[edit execution](edit-execution.md)) are not repeated here.

**Confidence.** Each finding cites source the auditing agent read. The coordinator re-read the
claims marked ✔ below. Findings marked *candidate bug* are source traces, not reproductions. No test,
build or clang-tidy run backs this document. Sizes: S is local, M is one workflow, L is a model or
persistence migration.

## 1. Candidate bugs (verify first)

| ID | Claim | Evidence | Status |
|---|---|---|---|
| B1 | A lane-key hold can be stranded. `place_virtual_bms_tap` consumes the primary hold while another lane key is still down. Begin admits by `is_keyboard()`, but release returns early on `!state.hold()`, so the second key's release is dropped and the gesture stays pending. | `src/core/note_placement.cpp:601`, `src/core/interaction.cpp:1384,1397` | handlers ✔, sequence unproven |
| B2 | File-job admission has gaps. Rendered audio, slicing and publication are checked against the workspace path, but Compose output export has a separate admission that does not consult rendered audio. One progress slot and a priority-chain cancel target cover all jobs. | `src/sys/app/application.cpp:1714-1739,4465-4474,4651-4658`, `src/sys/compose/actions/compose_resource_actions.cpp:284-300` | source trace |
| B3 | The real-time render path takes `preview_session_t::mutex_`, which control calls also take while allocating (`set_layer_tick_frames`, `set_metronome_enabled`). Possible priority inversion or dropouts. | `src/audio/preview_session.cpp:190,263-277` | lock ✔, dropout unmeasured |
| B4 | Recovery reimplements `project_session_binding_t::from`, then overwrites identity with a literal that clears `asset_base`, and skips the audio refresh that `project_open.h` promises. | `src/sys/notifications/recovery_notification_feedback.cpp:109-131`, `src/sys/app/application.cpp:2619` | plausible |
| B5 | A stale open completion clears the current close confirmation. | `src/sys/app/application.cpp:2655,2664` | plausible |
| B6 | Relative-path safety is implemented about seven times with different rules. The bmson writer accepts `.` components and control bytes that publication rejects. | formats lane F-04 | source trace |
| B7 | The four "a modal owns input" sets disagree: `preview_audio` and `chart_audio` are missing from `has_popup_input`. This may be deliberate. | Nuklear lane F5 | needs a decision |
| B8 | Two BMS scoped edits dereference `find_if` with no end check. They are safe only because target resolution ran first. | `src/core/bms_program_edit.cpp:1393,1543` ✔ | latent |
| B9 | Conversion reimport keeps a diagnostic's path but replaces every code with `target_diagnostic`, and BMS, osu and StepMania locations that are not strings are dropped. | `src/formats/conversion.cpp:161-181` ✔ | ✔ |

## 2. Findings by theme

### A. Implicit state machines

- **A1 Paint tool as three bools** (`src/sys/app/application_command_state.h:236-238` ✔). About 20 writers each clear a different subset. → one `paint_tool_t` enum with a single setter. *M*
- **A2 Draw source stored three times as magic 0/1/2 (3/4 for chips)**: app state, `src/ui/frontend/compose.h:1220`, Nuklear pointer capture. → `draw_source_t`. *M*
- **A3 Project replacement (New/Open/Close plus save and retry)** is spread over flags, latches and pending-import fields (`application_editor_views.h:31-44`, `application.cpp:2046-2217,2567-2695,3050-3065`). `project_identity_t`, `project_session_options_t` and `pending_close_t` hold the same facts under two name sets. → a private transition phase with a typed intent; dialogs derived from that phase. B4 and B5 live here. *M*
- **A4 Hold gesture modes as independent optionals**; an empty `gesture_source` means "allow everything" (`interaction_gesture_lifecycle.cpp:1205`). B1 comes from this. → a variant of hold modes. *M*
- **A5 No single "gesture in progress" predicate.** `require_no_gesture` (`compose_action_outcome.cpp:291-296`) misses the BGA stroke, razor, marker-draft and paste slots, which are checked ad hoc. *S*
- **A6 Menu and command popups as `open`/`release_pending` bool pairs**, spelled out about ten times in `ui/nuklear/app/frontend.cpp`, even though `retained_popup_t` exists. *S*
- **A7 Setup output family as a raw `int{4}`** (`setup_panel.cpp:103,166,178,748` ✔). In this field `4` means "none", but `4` is `bmson` in core, and a `< 5` guard drops midi and quaver. → the core enum plus an optional. *S*
- **A8 App lifecycle as three bools across two classes**: public `running`, private `started_`/`shutdown_started_`. *S*

### B. Async and job incoherence

- **B-1 File jobs** (B2 above): one admission query, with progress and cancel derived from the active job record. *M*
- **B-2 Rendered-audio exports** (`chart_audio_export.cpp:174-216`, `preview_audio_export.cpp:207-245`) duplicate admission, progress, cancel and cleanup around one shared publish. → one runtime that takes typed Range and Whole Chart requests. Depends on B-1. *M*
- **B-3 The update checker** owns its thread, mutex and phase latch, and does throttle file I/O on the start path (`update_checker.cpp:27-105`). → `async_job_t`. *M*
- **B-4 Waveform detail jobs**: the playing path reimplements generations and in-flight tracking, and the idle path uses `waveform_job_t`. `whole_song_task_t` is a third hand-rolled job shell that the async doc does not list. *M*
- **B-5 Six job owners copy a `cancelling_` flag**, because `async_job_t` has no cancel-requested query. *S*
- **B-6 Audition, preview and scrub refill workers** disagree on retry, failure disabling, stale filtering and buffer sizes. The pumps copy helpers, and `is_valid_source` exists six times. Stale reporting also differs: audition returns `stale_generation`, preview returns `not_started`. *M*
- **B-7 Setup preview is collected and mutated while building the view** (`project_view.cpp:275-376`). Four parallel vectors, and a frame can show both the old busy state and the new result. → an owned per-group record, collected in the job service before projection. *M*

### C. Data ownership: one table per fact

- **C1 "Saved" has several writers.** `application.cpp:2033` ✔ writes `saved_revision = stamp.revision` directly. `mark_document_saved` is called only from tests. Saving a captured stamp may need this; if so, give `document_history_t` a `mark_saved_at(revision)` member. *S*
- **C2 Metronome state has four owners**; the audio-side count-in is written but read only by tests. **The loop region has three owners**, with its validation and start-frame computation duplicated. *M*
- **C3 The role → key color fallback is written three times** (`lane_profiles.cpp:994-1005`, `player_preview.cpp:45-53`, `compose_canvas.cpp:1349-1358`), and `lane_profiles.cpp:1158` has a `default:` over the closed enum. *S*
- **C4 The note-kind table is written three times**; two sys copies use raw integers that are cast back (`application_commands.cpp:124`, `application_command_dispatch.cpp:139,1421`). One command kind is routed through four places in three vocabularies (enum, string id, action key), and `dispatch_file_command` has a `default:` (`application.cpp:3387`). *M*
- **C5 The import-copy asset name `<id>-<filename>`** is computed in `metadata_audio_section.cpp` and again in `core/resource_file_copy.cpp`, so the preview can drift from the file written. *S*
- **C6 `find_bms_program` returns null on an ambiguous difficulty** (`document.cpp:76-84`), while `bms_branch_editor.cpp:115` takes the first match. *S*
- **C7 `measure_index_t::row_of` is re-derived** in `document.cpp:1543` (`measure_lookup_t`), `stepmania.cpp:1467` and `bmson_writer.cpp:46`. *S*
- **C8 Transport is a 27-slot `std::function` bag** that forwards to same-named members, with about 32 call-site null checks. *M*

### D. Weak seams and parallel vocabularies

- **D1 Output-group identity is a vector position**, carried through views, actions, drafts, export and preview (`document.h:1059-1069`, `ui/frontend/project.h:271-324`, `setup_panel.cpp`, `project_view.cpp:418-448`). → a stable ID with a schema bump. *L*
- **D2 BMS slot identity is written as display text and re-parsed** in four copied writer blocks (`bms.cpp:367-720`, `bms_writer.cpp:573-655`) and again in `channel_map_editor.cpp:95-103`. `is_base36_digit` exists three times with different case rules (`bms.cpp:272`, `bms_writer`, `channel_map_editor.cpp:33` ✔). *M*
- **D3 BGA lane kind becomes a byte with a parallel rect array**, and 255 is cast back to the core enum at input (`compose_scene_view.cpp:516-526`, `compose.h:1382-1388`, `compose_object_input.cpp:274,729`). → a bounded list of `{rect, lane kind}` with hit testing on the view. *M*
- **D4 Boundary guard gap**: `compose_bga_panel.cpp:17` includes `core/document.h`. `cmake/check_ui_boundary.cmake` scans only `src/ui/frontend`. *S*
- **D5 Core validates a StepMania export policy by building writer options** (`chart_editor.cpp:326-338` → `stepmania_write_options_t::from`). → a policy check owned by core. After that, **D6**: Setup stops revalidating rows in the renderer and stops replacing the whole workspace on a bad row (`setup_state.cpp:5-25`, `frontend.cpp:3092-3108`). *S each*
- **D7 Slicer preview is pulled from Nuklear globals** (`application.cpp:4473`, `audio_state.cpp:12-34`), so Slice can be enabled by one draft and submit another. → a typed draft action, with the plan owned in sys. *M*
- **D8 Failure plumbing differs by format**: six throw/abort types, nine diagnostic-push helpers, two diagnostic caps (8 and 32). Conversion publication reports bare strings (`conversion_publication.h:120-138`). *M*
- **D9 `compose_view_t::input_occluded` is written by the frontend into a sys view** through an RAII scope. The parallel `timing_view_t::input_occluded` is dead. *S*

### E. DRY

- **E1** `bms_program_edit.cpp` repeats the "replace owner in `prepared_bms_programs`" sequence six times. It also has two near-identical scoped-edit stagers (`:1388`, `:1538` ✔). *S*
- **E2** `resource_assignment.cpp` duplicates the BGA and BGM stroke runners (preamble, 50,000-target cap, commit tail) and the event-move pairs. *M*
- **E3** The cancel-and-report skeleton is written 19 times in `sys/compose/input/`, and the note-move and bar-line handlers share a lifecycle. *S*
- **E4** Screen → viewport pixel conversion appears in 41 expressions across 10 Nuklear files. "Disable, draw button, enable" is reimplemented four or more times even though `Button` takes `enabled` (122 begin/end pairs). *S*
- **E5** Formats copy numeric, decimal and trim primitives despite `numeric_text.h` and `text_util.h`. Rational → decimal exists three times, and `multiply_divide_exact` is in both `sv_recipe.cpp` and `stepmania.cpp`. The BMS text codec is split, with two iconv loops. *S-M*
- **E6** The conversion reimport skeleton is repeated per target, and BMS uses a different success test (`conversion.cpp:676-736`). *S*
- **E7** The gesture runner repeats one `requires` concept and the `ensure_failure_view` wrapper four times each (`interaction_gesture_runner.h`). The legacy quantize and redivision paths hand-write the stamp, assign and commit steps (`command.cpp:561-607`). *S*
- **E8** The frame driver repeats its overlay tail three times in `frontend.cpp`. Panel context structs are redeclared per file, and `ResourcePanel` and `SoundsPanel` are identical. *S*

### F. Cohesion and fragmentation

| File | Lines | Problem | Suggested cut |
|---|---|---|---|
| `src/sys/app/application.cpp` | 4,876 | `implementation_t` (1682-4857), about 120 members: project lifecycle, transport, frame loop, options, tap assist | project-session controller (with A3), then file-job service (B-1), transport, frame presenter |
| `src/ui/nuklear/app/frontend.cpp` | 4,629 | about 70 mutable file-scope globals, a 60-function C ABI, eight or more responsibilities | menus/popups (A6), modal routing (B7), frame driver, export/progress |
| `src/ui/nuklear/compose/compose_canvas.cpp` | 4,087 | about 210 statics: cache, geometry, lanes, waveforms, notes | split by layer |
| `src/core/editor_scene.cpp` | 2,925 | five concerns | pure move |
| `src/formats/osu_mania.cpp` | 3,767 | parse, timing and write in one file | reader, writer, timing |
| `src/ui/nuklear/app/sdl_backend.cpp` | 1,839 | vendored backend plus overview cache and field rendering | move the app parts out |
| `compose_view_t` (`compose.h:1168-1624`) | 338 members, 116 bools | field-by-field resets (`compose_view.cpp:437-445`) | grouped sub-structs reset with `= {}` |
| `workspace_view.cpp` refill | — | save, reset, restore inventories duplicated per family; Metadata clears run twice (`1243-1254`, `1302-1309`) | one owner per projection family |

`native_project.cpp` textually includes two `.inc` files, and the metronome is spread over four files
with clashing basenames. Both are smaller fragmentation items.

### G. YAGNI and low-value code

- Never called (✔ grep over `src` and `tests`): `bms_program_document_t::read_resource`, `bms_wav_slot_owner()`, `storyboard_t::head_index`, `native_project_autosave_coordinator_t::last_autosaved_version`.
- Only tests use it: `transport_t::schedule_voice`, and the audio-side metronome count-in state.
- Dead or redundant: `timing_view_t::input_occluded`, the duplicate Metadata clears, nine orphaned comment blocks (`compose_input.cpp:1052-1072`), the stored derived flag `stem_zoom_changing_` (`field_renderer.h:196`).
- Low-value guards: the voice-id wrap-to-zero sentinel and the 2^64 overflow guards in audio.
- Hand-rolled code where a dependency already fits: the bmson duplicate-key scanner and its copied JSON tree (`bmson.cpp:57-143`), which recover an offset the nlohmann parser callback already has.
- Thread-local script context in `sv_recipe.cpp:28,1173` hides a dependency the signatures don't show.

## 3. Plan

Each phase can be cut into task cards. Earlier phases make later ones smaller.

**Phase 0: prove or close the candidate bugs (S each).** Event-harness repro for B1. Admission test
for B2: start rendered audio, then a group export. Recovery test for B4 and B5. Path-rule table test
for B6. Decide B7. These tests stay as regressions. B3 needs a design choice: a lock-free handoff
(SPSC or atomic snapshot) for control → render.

**Phase 1: mechanical quick wins (S, low risk, one batch).** Delete the G dead code. Remove the
duplicate clears and the orphaned comments. Then the single-fact helpers: C3 key color, C5 asset
name, C7 `row_of`, the D2 `is_base36_digit` consolidation, E4 viewport helper and button,
E3 `cancel_gesture_with`, E1 owner-replace helper plus an end check (B8), E7 runner concept, and the
`default:` removals (C3, C4). D4 guard extension and D9.

**Phase 2: make the state machines explicit (M).** A1 `paint_tool_t`, A2 `draw_source_t`, A7 family
enum, A6 `retained_popup_t`, A5 gesture-in-progress predicate, A8 lifecycle, A4 hold modes (closes
B1), C1 `mark_saved_at`.

**Phase 3: one job model (M).** B-5 `async_job_t::is_cancel_requested` first. Then B-1 the file-job
owner (fixes B2), B-2 rendered-audio runtime, B-3 update checker, B-7 Setup preview collection,
B-4 waveform jobs, B-6 refill-worker policy (or record exceptions in the async doc). B3 audio
handoff. C2 metronome and loop region owners.

**Phase 4: seams and vocabularies (M).** D5 → D6, D3 BGA lanes, D7 slicer draft, B9 + D8 shared
format diagnostics and typed publication errors, D2 typed slot identity, E5 numeric primitives,
E6 reimport skeleton, C4 one command vocabulary, C6 one program lookup policy, C8 transport as a
member interface.

**Phase 5: cohesion splits (pure moves, each with a reviewed complexity-baseline change).** The
`application.cpp` project-session controller lands *with* A3, and the file-job service with B-1.
After that, the `frontend.cpp` cuts, `compose_canvas.cpp`, `editor_scene.cpp`, `osu_mania.cpp`, the
`sdl_backend.cpp` app parts, `compose_view_t` groups, and the workspace refill owners. E2, E8 and
F-08 (BMS branch context) fit here too. Do not split a file just to split it. Each move should
follow an ownership change from Phases 2-4.

**Phase 6: migration (L).** D1 output-group IDs: schema bump, Undo and journal identity, rekeying
B-7's per-group record.

**Dependencies:** B-5 → B-1 → B-2. D5 → D6. B-7 → D1. A3 ↔ the application split. A4 closes B1.

## 4. Status (integration branch `refactor/audit-2026-12-04`)

**Rounds 1–2 (landed, gate 5,794/5,794 at `e413b7aa`):** Phase 0 bugs B1, B2, B4, B5, B6, B8 and B9
fixed with regressions; B3 render lock bounded. Phase 1 quick wins. Phase 2: A1, A2, A4, A5, A6, A7,
A8, C1. Phase 3: B-1, B-2, B-3, B-5, B-6, B-7, C2. Phase 4: D3, D5, D6, D7, C4, C7, E1, E2, E3, E7,
part of D8 and E5. Phase 5: the project-session and file-job cuts of `application.cpp` (with A3),
the `compose_canvas.cpp` layer split, E8.

**Round 3 (landed, gate 5,810/5,810 at `dd499801`):** the `frontend.cpp` split into owner files
with B7 (one modal-input table) and D9; C8 transport as `transport_commands_t` with its own owner
out of `application.cpp`; D2 typed BMS slots (`bms_slot_t`, `bms_source_slot_t`); the Nuklear
boundary guard made transitive with every chain cut, and E4 for icon buttons and checkboxes; D8
(one diagnostic cap of 32 and one push helper; native storage and recovery previously stopped at
8), E5, E6, the bmson parser-callback key scan and the `osu_mania.cpp` split; C5, C6, B-4 and the
`editor_scene.cpp` split.

**Open after round 3:** the `sv_recipe` thread-local script context (G), which needs an explicit
evaluation context through document validation and the four format writers; the disable scopes
left on purpose around `mode_button` groups and mixed widget groups, plus eight icon-button
scopes in the split frontend files.

**Not scheduled:** D1 output-group IDs (changes the saved project format; needs the owner's
go-ahead), `sdl_backend.cpp` app parts, `compose_view_t` groups, the workspace refill owners.
The `compose_view_t` groups belong to the program-wide
[domain narrowing pass](domain-narrowing-pass.md).
