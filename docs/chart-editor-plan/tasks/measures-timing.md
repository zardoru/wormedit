# Task cards: measures and timing

[Back to the task-card index](../tasks.md).

Stage 3 measure, layout, timing-navigation, and beat-fitting leftovers from
[authoring/export](../stages/authoring-export.md). The Timing pane already has
marker drag/delete, kiai/anchor lanes, and a meter-change form
(`timing_meter_*` in `src/sys/app/main.cpp`); do not rebuild them. Apply the
stale-plan check (rule 9) first.

## T-70 Add Insert/Remove measure controls

- **Status:** done (2026-10-02; `src/sys/compose_measure_commands.cpp/.h`, `tests/sys/compose_measure_commands_tests.cpp`)
- **Implementation notes (2026-10-02, Claude):** the three actions are buttons in a **Measure at cursor** inspector section (not the measure-rail context menu). Insert copies the cursor measure's definition; Remove uses `delete_measure_action_t`, shows the core rejection when not empty, and moves the cursor to the neighboring measure's start on success.
- **Outcome:** Compose's measure-rail context offers **Insert measure before**, **Insert measure after**, and **Remove empty measure**, each one undoable command through `apply_measure_edit`.
- **Read first:** `include/wormedit/core/measure_editor.h`, `src/sys/app/main.cpp` (existing meter form handler calling `apply_measure_edit`), `src/ui/nuklear/compose/compose_canvas.cpp` (measure rail), `src/sys/compose/actions/compose_actions.cpp`.
- **Files owned:** `src/sys/compose/actions/compose_actions.cpp`, the former frontend contract, `src/ui/nuklear/compose/compose_inspector.cpp`, `tests/core/measure_editor_tests.cpp`.
- **Steps:**
  1. Add three Compose actions through the standard pattern, targeting the measure that contains the cursor.
  2. Insert copies the cursor measure's definition; Remove uses `delete_measure_action_t`.
  3. Show the core rejection message in the status line when Remove fails because the measure is not empty.
- **Invariants:** stable measure IDs; BMS measure-number projections repaired by core, not by the UI.
- **Reject/failure behavior:** nonempty or referenced measures reject with no history entry.
- **Verify:** standard build/test; manual insert, undo, remove on a BMS fixture.
- **Out of scope:** removing nonempty measures (T-71), virtual BMS measures (already materialize on demand).

## T-71 Remove nonempty measures by deleting their contents

- **Status:** done (2026-10-08; core BGA deletion, `measure_editor.cpp`; cursor-measure confirmation in `compose_inspector.cpp`)
- **Scope approval (user, 2026-10-03):** All supporting-file ownership extensions documented in this card’s audit and approval step are approved, including their integration/test linkage. This extends **Files owned** only for the existing outcome and supersedes the historical pending-approval statements below.
- **Implementation notes (2026-10-01):** core is done: `remove_measure_with_contents_action_t` and `propose_measure_removal` in `measure_editor.h` (counts of deleted notes/BGM, shortened holds, moved positions). Holds ending inside are cut to the start of the following measure, and other positioned objects (timing, BGA, warps, markers, sections, sound channels, layout segments) move to its row 0. It rejects the last measure when it holds positioned objects, branch-owned or sound-linked objects, retained BMS BPM/pause projections or control tree, and a sole measure. Tests in `tests/core/measure_editor_tests.cpp`. The confirmation UI (step 3) remains.
- **Stale-plan audit (2026-10-03):** The core proposal/removal API exists, but confirmation still needs unowned the former frontend contract and `src/sys/compose/views/compose_view.cpp` to project exact counts for the current cursor measure. The core currently retargets BGA events via `for_each_free_position`, while the outcome requires deleting contained BGA events; preserve that remaining core correction rather than treating step 2 as fully complete.
- **Result (2026-10-08):** core deletes contained BGA events (proposal `deleted_bga_events`); Remove measure shows an inline confirmation with counts for nonempty measures (Confirm applies `remove_measure_with_contents_action_t` as one undo step; empty measures still remove at once). Tests: `core` 1654/1654, `measure` 130/130, event-harness 249/249, `documentation` 1/1 passed.
- **Result (2026-10-08, visual-sweep fixes):** (a) removing a measure with contents left the removed notes in `selected_notes`, so the next field scene was rejected ("field-scene index, view, or geometry is invalid") until Undo; `remove_measure_with_contents` in `compose_measure_commands.cpp` now clears selection and retained spans (test in `tests/sys/compose_measure_commands_tests.cpp`, failed before). (b) on BMS charts with retained control flow the proposal is blocked with zero counts, so Remove fell through to the plain empty-measure delete and failed as "unknown measure"; `measure_holds_positioned_objects` (core) lets the projection open the confirmation with its blocked reason instead (Confirm disabled; tests in `measure_editor_tests.cpp`). (c) the confirmation text now wraps (`nk_label_wrap`) instead of clipping. Real-window before/after captures in the job's `sweep/` directory. Full suite 2866/2866, event-harness 255/255.
- **Outcome:** removing a measure that still contains objects deletes its notes, holds that start in it, and BGM/BGA events in it (after a confirmation that lists counts), moves timing events located inside it to its start row, and shifts everything after it earlier by the measure's length, as one undoable command (user decision 2026-09-30).
- **Read first:** `include/wormedit/core/measure_editor.h` (`delete_measure_action_t`, `apply_measure_edit`), `src/core/measure_editor.cpp`, `docs/chart-editor-plan/document-model.md` (measure ownership paragraph), T-70.
- **Files owned:** `include/wormedit/core/measure_editor.h`, `src/core/measure_editor.cpp`, `tests/core/measure_editor_tests.cpp`, `src/sys/compose/actions/compose_actions.cpp`, `src/ui/nuklear/compose/compose_inspector.cpp` (confirmation only). User-approved supporting scope (2026-10-03): the former frontend contract, `src/sys/compose/views/compose_view.cpp`.
- **Steps:**
  0. Scope extension approved by the user (2026-10-03).
  1. Proposal function returning the counts of objects to delete and timing events to move, without mutating.
  2. Command: delete contained objects; holds that start in the measure are deleted, holds that start earlier and end inside are shortened to the measure start; timing events inside move to row 0 of the measure (keeping source order) before the measure is removed; later content keeps its musical position relative to the following measures (stable measure IDs make this automatic).
  3. Confirmation in the UI shows the counts; Remove on an empty measure needs no confirmation (T-70 behavior).
  4. Tests: delete with notes, with a hold crossing in, with a BPM change inside; undo restores everything.
- **Invariants:** stable IDs of untouched objects; BMS measure-number projections repaired by core.
- **Reject/failure behavior:** stale revision or a branch-owned object inside the measure rejects with the reason.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^core\.'`.
- **Out of scope:** merging measures.

## T-72 Add a global redivision control

- **Status:** done
- **Result (2026-10-08):** Metadata chart section has a Resolution field (projected from the chart, reset with Revert) and a Redivide button that dispatches `WORM_UI_METADATA_EDIT_REDIVIDE_CHART` through `apply_redivision_command`; success reports the moved count, rejections report the diagnostic with the offending object id (core diagnostics carry no measure/row). Added `chart_divisions_per_standard_measure` and `metadata_redivision_resolution` to the frontend contract. Tests: `frame-arena.metadata redivision action...` (960→192 succeeds, inexact chart rejects untouched) added to `tests/sys/metadata_notification_tests.cpp`; 44/44 metadata tests, 1651/1651 `^core\.`, 139/139 `^frontend-state\.` pass. clang-tidy complexity clean on changed files. Event-harness label has 0 tests in this build (app target not built).
- **Scope approval (user, 2026-10-03):** All supporting-file ownership extensions documented in this card’s audit and approval step are approved, including their integration/test linkage. This extends **Files owned** only for the existing outcome and supersedes the historical pending-approval statements below.
- **Implementation notes (2026-10-01):** step 1 and 2 are done: `apply_redivision_command(history, revision, chart, resolution)` in `command.h` returns the moved positions, rejects stale revisions, unknown charts and inexact positions without touching history, and treats the current resolution as a no-op. Tests in `tests/core/command_tests.cpp`. The Metadata field and Apply (step 3) remain.
- **Stale-plan audit (2026-10-03):** Core exact redivision and its tests already exist. After T-42, the requested chart section lives in unowned `src/ui/nuklear/metadata/metadata_difficulty_section.cpp`; its persisted draft needs unowned `src/ui/nuklear/metadata/metadata_state.h` (and reset/init changes in `metadata_state.cpp` if necessary). No resolution field is currently rendered.
- **Outcome:** Metadata's chart section offers a resolution field (default 960, also 192 etc.); Apply runs exact global redivision as one command and reports how many positions moved, or rejects if any position is inexact.
- **Read first:** `include/wormedit/core/document.h` (`redivide_chart_exact`), `include/wormedit/core/command.h`, `src/ui/nuklear/metadata/metadata_panel.cpp`, `src/sys/metadata/metadata_actions.cpp`.
- **Files owned:** `include/wormedit/core/command.h`, `src/core/command.cpp`, `src/sys/metadata/metadata_actions.cpp`, `src/sys/metadata_view_projection.cpp`, the former frontend contract, `src/ui/nuklear/metadata/metadata_panel.cpp`, `tests/core/command_tests.cpp`. User-approved supporting scope (2026-10-03): `src/ui/nuklear/metadata/metadata_difficulty_section.cpp`, `src/ui/nuklear/metadata/metadata_state.h`.
- **Steps:**
  0. Scope extension approved by the user (2026-10-03).
  1. Core: `apply_redivision_command(history, revision, chart, new_resolution)` wrapping `redivide_chart_exact`.
  2. Tests: 960→192 with only 1/4 notes succeeds; with a 1/5 note rejects untouched.
  3. Wire the field and Apply through the standard pattern.
- **Invariants:** exact-only; never rounds.
- **Reject/failure behavior:** an inexact position rejects with the first offending object's measure/row.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^core\.'`.
- **Out of scope:** snapping to make redivision possible (that is quantization).

## T-73 Suggest time signatures from a measure length

- **Status:** done (2026-10-02; `src/ui/nuklear/timing/timing_state.cpp`, `src/ui/nuklear/timing_panel.cpp`)
- **Implementation notes (2026-10-01):** steps 1 and 2 are done: `suggest_meters(rational_t) -> std::vector<meter_t>` in `include/wormedit/core/measure.h` (denominators 4, 8, 16 in order; at most three entries; empty when no exact candidate or for zero/overflowing input) with tests for 1, 3/4, 5/4, 7/8, 1/3 and degenerate inputs in `tests/core/measure_tests.cpp`. Step 3 (buttons in the meter form) remains and touches UI files. **Step 3 (2026-10-02, Claude):** the meter form shows a `Suggest` row of up to three buttons computed from the typed numerator/denominator by `worm_ui_nuklear_suggest_meters` (`src/ui/nuklear/timing/timing_state.cpp`, a core-free mirror of `suggest_meters` because the Nuklear layer does not include core headers; tested in `tests/ui/nuklear_timing_state_tests.cpp`). Picking one rewrites numerator and denominator to an equal length. Nuklear side uncompiled here; the state test was compiled standalone.
- **Outcome:** when a measure length is entered, the meter form lists candidate signatures (for example length 3/4 → 3/4, 6/8) and fills the chosen one.
- **Read first:** `docs/chart-editor-plan/document-model.md` (measure length paragraph), `include/wormedit/core/measure.h`, `src/ui/nuklear/timing_panel.cpp` (meter form).
- **Files owned:** `include/wormedit/core/measure.h`, `src/core/measure.cpp`, `tests/core/measure_tests.cpp`, `src/sys/timing/timing_view.cpp`, the former frontend contract, `src/ui/nuklear/timing_panel.cpp`.
- **Steps:**
  1. Core: `suggest_meters(rational length) -> bounded list` using denominators 4, 8, 16 in that order.
  2. Tests for 1, 3/4, 5/4, 7/8, 1/3 (no suggestion).
  3. Show suggestions as buttons in the meter form.
- **Invariants:** suggestions never change the length.
- **Reject/failure behavior:** no candidate → no buttons.
- **Verify:** standard build/test.
- **Out of scope:** automatic detection on import.

## T-74 Add a lane-layout change command at a measure boundary

- **Status:** done
- **Implementation notes (2026-10-01):** done: `apply_lane_layout_edit` in `include/wormedit/core/lane_layout_editor.h` with insert/update/delete actions and a `lane_layout_change_policy_t` (default `measure_boundaries_only`, `any_row` for later). Provisional answer to question 6 applied. Any note left on a lane the active layout lacks rejects with the count, and the chart-start segment cannot be removed. Tests in `tests/core/lane_layout_editor_tests.cpp`.
- **Outcome:** a core command inserts, updates, or removes a `lane_layout_segment_t` at a measure start, validating that every note after it maps to an existing lane.
- **Read first:** `include/wormedit/core/document.h` (`lane_layout_t`, `lane_layout_segment_t`), `docs/chart-editor-plan/decisions/open-questions.md` (question 6), `include/wormedit/core/lane_profiles.h`.
- **Files owned:** new `include/wormedit/core/lane_layout_editor.h`, new `src/core/lane_layout_editor.cpp`, new `tests/core/lane_layout_editor_tests.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`.
- **Steps:**
  1. Use the provisional answer to question 6 (measure boundaries only) behind a policy enum; say so in the report.
  2. Insert/update/delete actions with revision checks.
  3. Tests: 7K→5K segment with notes in lanes 6–7 afterwards rejects; empty region succeeds; undo restores.
- **Invariants:** notes are never moved implicitly.
- **Reject/failure behavior:** unmapped notes reject with their count.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^core\.'`.
- **Out of scope:** UI (T-75), mid-measure changes.

## T-75 Expose lane-layout changes in Compose

- **Status:** done
- **Implementation/verification (2026-10-03):** bounded segment projections draw blue marks on the right of the measure rail. A family-aware profile picker inserts or updates the segment at the displayed cursor measure, capturing chart, revision and measure before dispatch. Existing lane IDs follow display order; added lanes receive fresh IDs; orphan-note rejection uses the core diagnostic. The rail marks draw after the cached grid pass. Isolated Xvfb checks inserted a four-lane segment at measure 2, updated it to dance-solo with the same segment ID and first four lane IDs, explicitly saved, and undid both edits to restore the entire original document; resources and the second chart were unchanged. Exact marker pixels appeared on insertion and disappeared on undo. The required Compose smoke PNG was inspected. Application build, configured clang-tidy (no new violations), and the complete 1,667-test suite pass (`/tmp/wormedit-lanes-branches-all.log`); GUI evidence is in `/tmp/wormedit-t75/`.
- **Outcome:** right side of the measure rail shows layout segments; an inspector form inserts or edits one at the cursor measure.
- **Read first:** `include/wormedit/core/lane_layout_editor.h`, `src/sys/compose/views/compose_view.cpp`, `src/ui/nuklear/compose/compose_inspector.cpp`.
- **Files owned:** `src/sys/compose/actions/compose_actions.cpp`, `src/sys/compose/views/compose_view.cpp`, the former frontend contract, `src/ui/nuklear/compose/compose_inspector.cpp`, `src/ui/nuklear/compose/compose_canvas.cpp`.
- **Steps:** 1. Project segments. 2. Form with profile picker (from `built_in_bms_lane_profiles` or the chart's family). 3. Wire through the standard pattern.
- **Invariants:** field geometry already follows segments; do not change the scene composer.
- **Reject/failure behavior:** core rejection text shown in the status line.
- **Verify:** standard build/test; smoke PNG.
- **Out of scope:** per-chart key-count migration (T-126).

## T-76 Use the active snap for Timing-pane insertion

- **Status:** done (2026-10-02; `timing_stage_grid_step` in `src/sys/app/main.cpp` and `src/sys/timing/timing_view.cpp`)
- **Implementation notes (2026-10-02, Claude):** the Timing pane already snapped to the active Compose snap (`timing_position_from_fraction`); the missing part was the documented fallback, so an unrepresentable snap now uses one standard measure instead of rejecting. The helper lives in `main.cpp`, so no automated test covers it; verify by double-clicking a Timing lane with a snap the chart's resolution does not divide.
- **Outcome:** double-clicking an empty Timing-lane row snaps to the active Compose snap instead of the fixed quarter beat, falling back to one measure only if the resolution cannot represent it.
- **Read first:** `src/sys/timing/timing_view.cpp`, `src/sys/timing/timing_edit_runtime.cpp`, `include/wormedit/core/grid.h`.
- **Files owned:** `src/sys/timing/timing_view.cpp`, `src/sys/timing/timing_edit_runtime.cpp`, `tests/ui/nuklear_timing_state_tests.cpp`.
- **Steps:** 1. Find the fixed quarter-beat snap constant. 2. Replace it with the workspace's active snap. 3. Test both a supported and an unsupported snap.
- **Invariants:** Compose snap state is read, never changed, by the Timing pane.
- **Reject/failure behavior:** unsupported snap uses the documented measure fallback.
- **Verify:** standard build/test.
- **Out of scope:** Up/Down navigation inside the Timing pane.

## T-77 Project audio-time bookmarks onto beats for navigation

- **Status:** done
- **Scope approval (user, 2026-10-03):** All supporting-file ownership extensions documented in this card’s audit and approval step are approved, including their integration/test linkage. This extends **Files owned** only for the existing outcome and supersedes the historical pending-approval statements below.
- **Implementation notes (2026-10-01):** steps 1 and 2 are done in core: the beat `navigate_markers` overload takes an optional trailing `const timing_index_t*`; audio-time bookmarks and section boundaries are projected by `musical_position_at` (warp side = entry), floored to the containing row, and returned with both `beat_position` and `audio_milliseconds`. Out-of-range markers are skipped with a warning diagnostic naming the object, and an unusable index falls back to beat markers with one warning (status stays `found`, so callers check `status`, not `operator bool`). Without an index behavior is unchanged. Tests in `tests/core/marker_navigation_tests.cpp`. Step 3 (build the index in `src/sys/app/main.cpp`, pass it in, and enable the commands when any marker kind exists) remains and touches `main.cpp`.
- **Stale-plan audit (2026-10-03):** The core overload and tests exist, but the actual dispatcher in `src/sys/commands/application_command_dispatch.cpp` still omits the timing index and rejects usable found-with-warning results. The owned `main.cpp` slice permits enablement changes only; completing dispatch requires supporting-file ownership approval.
- **Result (2026-10-08):** The dispatcher builds the chart timing index only when the chart has audio-time markers (`marker_timing_index` in `src/sys/commands/application_command_dispatch.cpp`), passes it to `navigate_markers`, falls back to beat markers with one warning if the build fails, accepts `found` results carrying warnings and posts them. `main.cpp` enables previous/next marker when `has_marker_navigation_targets` (new core helper) is true. Tests: dispatcher audio-time next-marker test in `tests/sys/application_commands_tests.cpp`, core helper test in `tests/core/marker_navigation_tests.cpp`. `ctest -R 'application_commands|marker'` 46/46, `^core\.` 1652/1652, `^documentation\.` 1/1, `-L event-harness` 249/249; clang-tidy reports no function I added or changed; `refresh_application_command_states` (27) and `main` (27) are pre-existing and unchanged.
- **Outcome:** Previous/Next marker navigation also stops at audio-time bookmarks and section boundaries, converted to exact rows through the timing index.
- **Read first:** `include/wormedit/core/marker_navigation.h`, `include/wormedit/core/timing.h` (`musical_position_at`), `tests/core/marker_navigation_tests.cpp`.
- **Files owned:** `include/wormedit/core/marker_navigation.h`, `src/core/marker_navigation.cpp`, `tests/core/marker_navigation_tests.cpp`, `src/sys/app/main.cpp` (enablement condition only). User-approved supporting scope (2026-10-03): `src/sys/commands/application_command_dispatch.cpp`.
- **Steps:**
  0. Scope extension approved by the user (2026-10-03).
  1. Accept an optional timing index; when present, include audio-time markers by inverse lookup (warp side = entry).
  2. Tests: marker inside a stop maps to the stop row; out-of-range marker is skipped with a diagnostic.
  3. Enable the navigation commands when any marker kind exists.
- **Invariants:** beat-anchored behavior unchanged when no timing index is passed.
- **Reject/failure behavior:** timing index failure falls back to beat markers only.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^core\.'`.
- **Out of scope:** converting a marker's anchor type.

## T-78 Decide local beat-drag and time-anchored note behavior

- **Status:** done (user decision 2026-09-30: question 7 → preserve only the previous anchor, the following grid moves; question 5 → notes move with the beat grid by default, keeping audio time is an explicit option. Follow-ups: T-283, T-280.)
- **Outcome:** answers recorded in `docs/chart-editor-plan/decisions/open-questions.md`.
- **Read first:** `docs/chart-editor-plan/decisions/open-questions.md`.
- **Files owned:** `docs/chart-editor-plan/decisions/open-questions.md`, this file.
- **Steps:** 1. Recorded. 2. Follow-up cards T-283 and T-280 added.
- **Invariants:** none.
- **Reject/failure behavior:** none.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^documentation\.'`.
- **Out of scope:** implementation.

## T-79 Preview audio-timed objects during beat fitting

- **Status:** done (already implemented: `src/sys/compose/views/compose_view.cpp:1685`, `src/sys/compose/views/compose_waveform_overlays.cpp:332`, `src/ui/nuklear/compose/compose_canvas.cpp:531`)
- **Outcome:** during offset and interval-fit drags, audio-time bookmarks/sections stay fixed on the waveform while beat-anchored objects move; the preview labels the two groups differently.
- **Read first:** `src/sys/compose/views/compose_waveform_overlays.cpp`, `src/sys/compose/input/compose_input.cpp` (fit drag), `memory/chart-editor-status/implemented/editing-frontend.md` (fit preview paragraph).
- **Files owned:** `src/sys/compose_waveform_overlays.cpp/.h`, `src/sys/compose/views/compose_view.cpp`, `src/ui/nuklear/compose/compose_canvas.cpp`, the former frontend contract.
- **Steps:** 1. Draw audio-time markers from their sample frame, not from rows, during the drag. 2. Use the existing committed-marker color for them and amber only for moving beat objects.
- **Invariants:** no document change until commit.
- **Reject/failure behavior:** cancel restores the prior overlay exactly.
- **Verify:** standard build/test; manual drag with one audio-time bookmark.
- **Out of scope:** onset snapping (T-80).

## T-80 Detect waveform onsets for fit snapping

- **Status:** done
- **Stale-plan audit (2026-10-03):** no onset detector exists. This owned audio-only cut follows the user’s testing priority: use cached RMS bins, source-aligned windows, a bounded result, and generated-click/silence/coverage tests; UI remains in T-81.
- **Implementation/verification (2026-10-03):** `detect_waveform_onsets` uses source-zero-aligned RMS windows from cached base bins, maximum channel energy, fixed request thresholds and separation, and capped window-start frame results. Bin/window grids must align, and full requested windows plus the previous baseline are validated before output; unavailable/incomplete coverage or incompatible bin grids return `not_ready`, and capacity/invalid-data failures return no partial frames. Only the result vector grows with candidates. Eleven PCM-generated detector regressions use the actual decoder/waveform analyzer and cover click timing, silence, one-channel signals, determinism, source tails, subranges, missing baseline/tail coverage, alignment, malformed RMS, and capacity. All 155 audio tests pass (`/tmp/wormedit-t80-audio-tests.log`); the application builds, configured clang-tidy passes both new source/test files, and the complete suite passes 1,623/1,623 (`/tmp/wormedit-t80-all-tests.log`). UI query/snapping remains in T-81.
- **Outcome:** a core function returns onset frames for a source range from the existing peak/RMS pyramid, deterministic for a given input.
- **Read first:** `include/wormedit/audio/waveform.h`, `include/wormedit/audio/aligned_waveform.h`, `tests/core/audio_waveform_tests.cpp`.
- **Files owned:** new `include/wormedit/audio/onset.h`, new `src/audio/onset.cpp`, new `tests/core/audio_onset_tests.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`.
- **Steps:** 1. RMS-rise detector with fixed window and threshold parameters. 2. Tests with a generated click track (onsets within ±1 window) and silence (none).
- **Invariants:** bounded output count; no allocation proportional to source length beyond the result.
- **Reject/failure behavior:** incomplete waveform ranges return "not ready", not partial onsets.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^audio\.'`.
- **Out of scope:** UI (T-81).

## T-81 Snap fit drags to the nearest onset

- **Status:** done (2026-10-09 visual gate, see below)
- **Visual gate (2026-10-09):** done. Isolated Xvfb, `lanes-music` project (click track, 120 BPM, lane-bound BMS with a music-role resource), Compose zoomed to 375 px/measure, rail drag from a beat square with Ctrl+Alt held. The mid-drag capture shows the cyan onset tick centred on the snapped target line (status "Fit 120 -> 120.185 BPM", "Previewing exact sample-frame beat fit"): `tmp/verify/shots/t81-onset-tick-middrag.png`, zoom `t81-rail-tick.png`, sweep frame `sw/c-427.png` (about 30 extra cyan pixels over the 32-pixel baseline only at y 421–436).
- **Visual gate progress (2026-10-09):** isolated Xvfb recipe: a 120 BPM click track (`click.ogg`, a click every 0.5 s) in a `.bme` with lane channels and `#PLAYER 1`, converted with `build/wormedit-convert`, a `music` role on the click resource, and opened via argv. Compose then shows the overview. A rail drag with Ctrl+Alt previews an unquantized fit ("Fit 120 -> 112.106 BPM"), but no capture shows the onset tick yet: the 30 ms window is about 3 px at 192 px/measure. Next: zoom in, or drag to a row whose audio time is within 30 ms of a click. Artifacts are in the 2026-10-08 job scratch `tmp/verify/`.
- **Scope approval (user, 2026-10-03):** All supporting-file ownership extensions documented in this card’s audit and approval step are approved, including their integration/test linkage. This extends **Files owned** only for the existing outcome and supersedes the historical pending-approval statements below.
- **Stale-plan audit (2026-10-03):** No onset snapping exists. Input runs before waveform-overlay projection, and the existing Ctrl bit already means BPM-step quantization. One-query-per-drag candidates require unowned `src/sys/compose/views/compose_view.h` state (and, for direct input data, `src/sys/compose/input/compose_input.h`/`src/sys/app/main.cpp`); an independent modifier or distinct tick would also need the former frontend contract/`src/ui/nuklear/compose/compose_canvas.cpp`. Any chosen modifier must avoid BPM-step rounding moving the snapped target off its onset. Do not retain global drag state to bypass the existing state owner.
- **Outcome:** holding the snap modifier during an interval-fit drag snaps the target frame to the nearest onset within 30 ms.
- **Read first:** `include/wormedit/audio/onset.h`, `src/sys/compose/input/compose_input.cpp` (fit drag update), `src/sys/compose/views/compose_waveform_overlays.cpp`.
- **Files owned:** `src/sys/compose/input/compose_input.cpp`, `src/sys/compose/views/compose_waveform_overlays.cpp`, `src/ui/nuklear/compose/compose_input_panel.cpp`. User-approved supporting scope (2026-10-03): `src/sys/compose/views/compose_view.h`, `src/sys/compose/input/compose_input.h`, `src/sys/app/main.cpp`, the former frontend contract, `src/ui/nuklear/compose/compose_canvas.cpp`.
- **Gesture decision (user, 2026-10-04):** Ctrl+Alt during a captured fit drag snaps to onsets; literal Ctrl is retained on every platform, with no Primary/Meta alias. Plain Ctrl retains BPM quantization. Ctrl+Alt bypasses BPM quantization and consumes fit-wheel input without changing its BPM step. Timing quick-insert rejects Ctrl+Alt, and Shift offset fitting rejects Ctrl/Alt; no conflicting active-drag gesture remains.
- **Implementation supporting scope (coordinator, 2026-10-04):** `src/sys/compose/compose_onset_snap.h`, `tests/sys/compose_onset_snap_tests.cpp`, `tests/sys/compose_beat_fit_tests.cpp`, `tests/ui/compose_beat_fit_tests.cpp`, `tests/CMakeLists.txt`, `src/ui/nuklear/compose/compose_viewport_input.cpp`, `src/ui/nuklear/compose/compose_input_internal.h`, `src/ui/nuklear/compose/compose_state.h`, and `memory/coordination/tap-apply.md`, in addition to the approved state, main, input, overlay, frontend and canvas paths above.
- **Steps:** 0. Supporting scope and gesture approved. 1. Query onsets for the visible range once per drag. 2. Snap and draw a tick at the chosen onset.
- **Invariants:** without the modifier, behavior is unchanged.
- **Reject/failure behavior:** no onset in range → unsnapped.
- **Verify:** Debug application build passed (`/tmp/wormedit-batch-implementation/timing-onset-final-verified-build.log`); focused onset/fit checks passed 232 assertions in 10 cases (`timing-onset-final-sys.log`), and all 122 event-harness cases passed (`timing-onset-final-events.log`). Actual events cover Ctrl/Alt changes without motion, Ctrl+Alt wheel consumption, Meta exclusion and release. Fit tests cover exact snapped frame, plain Ctrl rounding, no candidate, one commit/Undo, source identity/rate guards, cache refresh without re-query, negative audio time and outside-chart viewports in both scroll directions. Clang-tidy passed all new/affected functions; inherited `main` 28, command-state refresh 27 and header speed graph 29 remain unchanged. Direct documentation and whitespace checks passed. Manual visual drag is pending: isolated Xvfb socket creation was rejected by the sandbox/automatic approval review; no desktop window or escalation. Keep ready until this gate is satisfied.
- **Out of scope:** local Ctrl-drag fit (T-78 follow-up).

## T-235 Toggle the metronome on and off

- **Status:** done
- **Outcome:** a metronome toggle (status-bar icon button, command `transport.toggle_metronome`, default off) enables or silences metronome clicks immediately, including during playback, without rebuilding the preview schedule.
- **Read first:** `src/sys/audio/chart_preview_state.cpp` (`include_metronome = !metronome_bindings.empty()`), `include/wormedit/audio/preview_bridge.h` (`metronome_head_`), `src/sys/audio/audio_source_registration.cpp` (internal metronome sources), `src/ui/nuklear/app/frontend.cpp` (`render_status_bar`).
- **Files owned:** `include/wormedit/audio/preview_bridge.h`, `src/audio/preview_bridge.cpp`, `tests/core/audio_preview_bridge_tests.cpp`, `src/sys/chart_preview_state.cpp/.h`, `src/sys/app/main.cpp` (state and dispatch only), `src/core/command_registry.cpp`, the former frontend contract, `src/ui/nuklear/app/frontend.cpp`; user-approved immediate-silence and wiring extensions: `include/wormedit/audio/transport.h`, `src/audio/transport.cpp`, `include/wormedit/audio/preview_session.h`, `src/audio/preview_session.cpp`, `src/sys/commands/application_commands.h`, `src/sys/commands/application_commands.cpp`, `src/sys/application_frame_projection.cpp`, `src/sys/compose/views/compose_view.h`, `src/sys/commands/application_command_dispatch.cpp`, `src/sys/audio/transport_player_actions.cpp`.
- **Steps:**
  1. Always compile the metronome queue; add an atomic `metronome_enabled` flag to the bridge. While disabled, the bridge advances the metronome head without scheduling voices, so re-enabling resumes on the next beat rather than replaying missed clicks.
  2. Test: disabled → zero metronome voices over 4 measures; enable mid-play → first click lands exactly on the next beat frame.
  3. Status-bar button (Lucide `audio-lines` or a metronome-like glyph from the vendored subset) and registry command; the state persists for the session. T-51's Timing Settings panel reuses the same flag.
- **Invariants:** music, keysound, and BGM scheduling unchanged; Stop semantics unchanged.
- **Reject/failure behavior:** none.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^audio\.'`; manual toggle during playback. Integrated build and full suite 957/957 passed (50.71s, `/tmp/wormedit-t235-t248-integrated-ctest.log`); literal core/audio prefix 849/849 passed (21.21s, `/tmp/wormedit-t235/core-audio-prefix.log`). Real isolated Xvfb/SDL-dummy UI confirmed default off, toggle on/off during playback, selected icon retained after Stop, and the corrected one-row Compose footer/minimap (`/tmp/wormedit-t235/ui-corrected-compose.png`). Actual parser/registry/command and icon dispatcher harness passed unavailable rejection, checked state and exactly two callbacks (`/tmp/wormedit-t235/commands`). Actual SDL postmix capture passed at 1x, 0.1x and 0.1x with keep pitch: disable tails were zero frames within measured device/stretcher buffer budgets; disabled music stayed at approximately 0.1 amplitude and re-enable restored clicks. Logs `/tmp/wormedit-t235/postmix.log`, `/tmp/wormedit-t235/postmix-slow-final.log`, `/tmp/wormedit-t235/postmix-slow-pitch.log`; raw resampling has measured finite-sinc ringing at rectangular click edges, with no music silence. User-authorized isolated PCM verification replaces physical listening; physical listening remains unperformed. Production/new-test clang-tidy checks passed; old test complexity warnings are unchanged.
- **Out of scope:** metronome volume and accent patterns (T-51).

## T-236 Estimate BPM and phase from taps

- **Status:** done
- **Outcome:** a headless `tap_tempo_estimator_t` turns tap times (in audio source frames of the playing song) into a BPM, a beat-zero phase (the audio frame of a downbeat), and a confidence, using the last 4 measures of taps.
- **Read first:** `include/wormedit/core/timing.h` (frames/seconds conversions), `include/wormedit/core/rational.h` (exact float→rational helper), `docs/chart-editor-plan/playback-audio.md` (beat-fit modes).
- **Files owned:** new `include/wormedit/core/tap_tempo.h`, new `src/core/tap_tempo.cpp`, new `tests/core/tap_tempo_tests.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`.
- **Steps:**
  1. Window: the last `4 × beats_per_measure` taps (16 in 4/4) held in a fixed-size array; no heap growth.
  2. Estimate with a least-squares line through (beat index, tap frame), not an average of intervals: the slope is frames per beat, the intercept is the phase. Keep running sums (Σi, Σt, Σi², Σit) updated as taps enter and leave the window. Also offer a "whole session" mode that keeps only the sums, with no window.
  3. Beat indices: the first tap is beat 0; each later tap's index advances by the nearest integer number of estimated beats, so a skipped tap does not halve the tempo. The first 4 taps use raw intervals to seed the estimate.
  4. Outliers: after the seed, infer the nearest positive integer beat advance first, then ignore an interval per advanced beat under 0.5× or over 1.75× the current estimate. Rejected taps retain the last accepted anchor; 2 seconds without an accepted tap resets the estimator (also exposed through an explicit expiration check). This skipped-beat clarification was approved by the user on 2026-09-30.
  5. Outputs: BPM (double and exact rational from the helper), suggestions rounded to 1 and 0.5 BPM, phase frame, residual standard deviation in ms, tap count, and "stable" when at least 8 taps and std-dev under 12 ms.
  6. Tests with synthetic taps: exact 120 BPM → 120.000; ±10 ms jitter → within 0.3 BPM; one skipped tap; one double tap; tempo change resets through the window; the downbeat phase falls within 5 ms of the true value.
- **Invariants:** deterministic; no allocation after construction. Meters of 1–32 configured beats use a fixed 128-entry maximum array; zero rate or an unsupported meter rejects taps. The first tap is assigned beat zero; confidence is coverage up to eight taps multiplied by a linear residual score that reaches zero at 24 ms.
- **Reject/failure behavior:** fewer than 4 taps → no estimate.
- **Verify:** integrated build passed; `ctest --test-dir build --output-on-failure -R '^core\.'` passed 726/726, including 10/10 tap-tempo cases; the full suite passed 913/913. Exact 120 BPM, ±10 ms jitter within 0.3 BPM, skipped and double taps, four-measure tempo adaptation, phase within 5 ms, whole-session sums, two-second expiry, invalid input, long source offsets, and no allocation after construction are covered. Private isolated compilation also passed 10 cases / 65 assertions. Clang-tidy is clean for both new sources.
- **Out of scope:** UI (T-237), audio onset detection (T-80).

## T-237 Add an osu!-style tap timing assistant

- **Status:** done
- **Outcome:** a modeless "Tap timing" panel shows a circle divided into N segments (N = beats per measure of the current meter, default 4) that light in turn on the estimated beat while the song plays, with a bright flash on the downbeat; the tap key (T, or Space while the panel has focus) records taps at the event-time estimate of the audible music source frame; the panel shows BPM, ms per beat, offset ms, deviation ms, and taps n/16, with Reset.
- **Read first:** `include/wormedit/core/tap_tempo.h`, `src/sys/audio/audio_transport_frame.cpp` (current source frame), `src/ui/nuklear/audio/player_preview.cpp` (a modeless overlay to copy the window pattern from), `src/core/command_registry.cpp`.
- **Files owned:** new `src/ui/nuklear/tap_timing_panel.cpp/.h`, new `src/sys/tap_timing_runtime.cpp/.h`, the former frontend contract, `src/sys/app/main.cpp` (ownership, dispatch, and view only), `src/core/command_registry.cpp`, `CMakeLists.txt`, `src/ui/nuklear/app/frontend.cpp`, `src/sys/application_commands.h/.cpp`, new `tests/sys/tap_timing_runtime_tests.cpp`, `tests/CMakeLists.txt`, `tests/sys/application_commands_tests.cpp`, `tests/core/command_registry_tests.cpp` (scope extensions approved by the user).
- **Steps:**
  1. The runtime owns the estimator; SDL event timestamps are mapped onto the audible music source-frame estimate by checked rate-aware interpolation within an unchanged transport epoch. The backend has no historical sample-exact device-position record; seek, Stop, rate changes, and snapshots spanning a transition invalidate queued older events. No frame-start position is used.
  2. The circle is drawn with `nk_fill_arc`, one segment per beat, using the theme roles (accent for the current beat, selected for the downbeat).
  3. Tapping works only while the song is playing; otherwise show "Play the song, then tap on the beat".
  4. Registry commands `timing.tap_assistant` (open/close) and `timing.tap` (tap).
- **Invariants:** tapping never edits the document.
- **Reject/failure behavior:** stale transport sessions (seek/stop) reset the estimator.
- **Verify:** integrated application build passed; the full suite passed 936/936 in 33.39 seconds, including the tap runtime, parser, registry, and frontend guards. New production functions and new test cases pass the cognitive-complexity check. Controlled events over generated audio in isolated Xvfb with SDL dummy audio replace manual tapping as approved: T records ten taps; focused Space records five after Reset; 0.5× playback with one-second taps estimates 120.656 BPM with 3.278 ms deviation (stable); seek to 19 seconds, rate changes, pause, and Stop clear the estimate. The complete panel, accent segment, and downbeat flash were inspected. Saving the native fixture preserves all canonical document fields after the existing revision-zero load normalization; a separate held-key/open-panel/release/close-panel control permits two subsequent lane-note edits, proving release routing remains usable. Evidence: `/tmp/wormedit-t237/visual/`, `/tmp/wormedit-t237/final-production-tidy.log`, `/tmp/wormedit-t237-t264-final-ctest.log`.
- **Out of scope:** clicks (T-238), applying the result (T-239).

## T-238 Click on the estimated beat while tapping

- **Status:** done
- **Outcome:** while the assistant is open, the metronome clicks on the **estimated** grid (not the chart's timing) so the user can hear whether the estimate matches the music; the accent click falls on the estimated downbeat; the T-235 toggle controls it.
- **Read first:** `include/wormedit/audio/preview_bridge.h`, `src/audio/preview_bridge.cpp`, `src/sys/audio/tap_timing_runtime.h`.
- **Files owned:** `include/wormedit/audio/preview_bridge.h`, `src/audio/preview_bridge.cpp`, `tests/core/audio_preview_bridge_tests.cpp`, `src/sys/audio/tap_timing_runtime.cpp`, `src/sys/audio/tap_timing_runtime.h`, `include/wormedit/audio/preview_session.h`, `src/audio/preview_session.cpp`, `src/sys/app/main.cpp` (assistant publication only; these four extensions explicitly approved by the user).
- **Steps:**
  1. Add a bounded "assist click" queue to the bridge that the control thread refills with the next few predicted beat frames (lookahead about 200 ms) from the current estimate.
  2. While it is active, chart metronome clicks are muted so the two grids never sound together.
  3. Test: with a 120 BPM estimate, clicks land exactly on the predicted frames; changing the estimate replaces only clicks not yet scheduled.
- **Invariants:** voices are scheduled on the control thread only; `render()` unchanged.
- **Reject/failure behavior:** no estimate → no assist clicks.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^audio\.'`; user-authorized isolated generated-audio PCM and Xvfb checks substitute for physical listening.
- **Out of scope:** count-in.

Verification (2026-09-30): seven bridge regressions pass (62 assertions), including exact 120 BPM frames and meter accents, retained handed voices, replacement of unscheduled predictions, the 0.1x exclusive lookahead boundary, invalid-grid rejection, and no clicks beyond music EOF. The actual audio-prefix command passes 110/110; the integrated suite passes 984/984. The session publishes on the control thread under its mutex; main caches unchanged publications and republishes on playback epochs. Real runtime/session/SDL dummy postmix checks show no clicks without an estimate or after Reset/toggle-off, an accented estimated downbeat, chart-grid restoration when hidden, and uninterrupted generated music in every phase. Isolated current-app Xvfb checks cover no estimate, tapping, Reset and closing. Physical listening remains unperformed under the approved substitution. Evidence is in `/tmp/wormedit-t238/`.

## T-239 Apply the tapped BPM and offset to the chart

- **Status:** done (2026-10-11; native ghost preview, atomic Apply/Undo and stale-input gate verified)
- **Visual gate progress (2026-10-09):** the same lane-bound click-track project works, and the SDL dummy audio driver advances the transport clock under Xvfb (Space shows 0:03 after 3 s). The tap-and-apply capture is not done yet.
- **Visual gate progress, second pass (2026-10-09):** 16 taps sent with `xdotool key t` and `sleep 0.5` reach "Stable" and enable Apply ("Apply 116.519 BPM, beat zero 780.726 ms"). Apply dirties the project and one Undo restores the clean state. Still missing: a capture of the ghost grid before Apply, and the BPM and offset values before Apply, after Apply and after Undo. Apply also posts "Compose input ignored because the chart or document revision changed"; check whether that warning is expected or a stale-revision bug in the input path. Captures `t239e-*.png` are in the 2026-10-08 job scratch `tmp/verify/shots/`.
- **Implementation scope (coordinator, 2026-10-04):** Root approved the contract in `memory/coordination/tap-apply.md`. Supporting owners: `src/sys/audio/tap_timing_runtime.h`, `src/sys/app/main.cpp`, the former frontend contract, `src/ui/nuklear/app/frontend.cpp` (modeless pointer ownership), `src/ui/nuklear/audio/tap_timing_panel.h`, `src/sys/compose/views/compose_waveform_overlays.h`, `src/sys/compose_view.h/.cpp`, `tests/sys/tap_timing_runtime_tests.cpp`, new `tests/sys/tap_timing_apply_tests.cpp`; required for revision/session-bound Apply and its combined ghost projection. Luna owns only the three new core API/implementation/test files; Sol owns integration and manifests in this isolated tree.
- **Stale-plan audit (2026-10-11):** Atomic BPM/offset Apply, rounded choices, stale/lock/session rejection and combined waveform ghost preview are already implemented. The post-Apply warning is a real dispatch-order defect: successful tap Apply commits the document before `process_compose_frame_action` dispatches the frame's old passive Compose snapshot. The approved minimal main.cpp fix treats successful Apply as a mutation barrier before shortcuts/input/navigation; rejected/no-Apply routing stays unchanged and stale payloads are never restamped. No runtime or core timing changes are required.
- **Current ownership coordination (2026-10-11):** Codex Glaurung owns only `main.cpp` `process_compose_frame_action` and its post-tap-dispatch callsite plus this T-239 card section. Codex Smaug owns T-409 tap panel and accepted-tap runtime flash fields, including separate `project_tap_timing` scalar projection; Codex Ruth owns T-266 status/frontend validation and waveform projection. Coordinator owns integrated builds/full suite and native ghost/Apply/Undo acceptance.
- **Outcome:** "Apply" in the assistant sets the chart's initial BPM (raw, 1-rounded, or 0.5-rounded, chosen in the panel) and moves the audio offset so the estimated downbeat nearest the chart start becomes beat zero, as one undoable command; the result is previewed as a ghost grid on the waveform before Apply, like the existing offset drag.
- **Read first:** `include/wormedit/core/bpm_editor.h` (`apply_bpm_edit`), `include/wormedit/core/audio_offset_editor.h` (`apply_audio_offset_edit`, offset drag preview), `include/wormedit/core/command.h`.
- **Files owned:** new `include/wormedit/core/tap_timing_apply.h`, new `src/core/tap_timing_apply.cpp`, new `tests/core/tap_timing_apply_tests.cpp`, `src/sys/audio/tap_timing_runtime.cpp`, `src/ui/nuklear/audio/tap_timing_panel.cpp`, `src/sys/compose/views/compose_waveform_overlays.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`. Supporting ownership: `src/sys/audio/tap_timing_runtime.h`, `src/sys/app/main.cpp`, the former frontend contract, `src/ui/nuklear/app/frontend.cpp` (modeless pointer ownership), `src/ui/nuklear/audio/tap_timing_panel.h`, `src/sys/compose/views/compose_waveform_overlays.h`, `src/sys/compose_view.h/.cpp`, `tests/sys/tap_timing_runtime_tests.cpp`, new `tests/sys/tap_timing_apply_tests.cpp`.
- **Steps:**
  1. Core: one command that updates the row-0 BPM and the signed beat-zero offset together (exact rational offset from the phase frame), revision-checked.
  2. If the chart already has later BPM changes, Apply only sets the initial segment (user decision 2026-09-30); later BPM changes keep their musical positions. Say so in the panel.
  3. Ghost preview reuses the offset-drag overlay path.
  4. Tests: apply on an empty chart; undo restores both values in one step; timing lock rejects.
- **Done so far (2026-10-11):** Existing core/sys Apply tests pass 12 cases / 259 assertions (`/tmp/t239-audit-core-sys.log`): raw/rounded proposal, changed ghost coordinate, atomic Apply/Undo of both values, unchanged later BPM and note beat positions, and stale/session/source/lock/unstable rejection. Existing production tap panel events pass 3 cases / 22 assertions (`/tmp/t239-audit-panel-events.log`). Main mutation-barrier fix is frozen in `/tmp/t239-apply-barrier.patch`; production syntax passes (`/tmp/t239-main-syntax.log`). Affected clang-tidy has no new or increased complexity violations (`/tmp/t239-main-tidy.log`): changed dispatch stays <=25; existing main34, command-state refresh27 and speed-graph29 are unchanged.
- **Final acceptance (2026-10-11):** Normal/release builds and the complete 3,293-check suite pass; all 432 production event cases / 6,048 assertions pass. Authenticated TCP Xvfb native generated-music fixture reaches stable taps and visibly projects the gold ghost grid (`/tmp/timing-native-proposal.png`). Native Apply changes initial BPM 110 → 112.1650393526442 and beat-zero offset 0 → 195.41950113378684 ms, without changing later BPM 135 or any authored measures/notes. One native Undo and Save restores the entire original document except revision (`/tmp/timing-native-{before,after,undo}.json`, `/tmp/timing-native-value-check.log`). Applied capture shows “Applied initial BPM and audio offset.” with no stale Compose warning (`/tmp/timing-native-applied.png`, `/tmp/timing-native-app.log`). Synthetic native acceptance uses SDL dummy audio with a 256-frame buffer request; estimate math/thresholds are unchanged.
- **Remaining:** None.
- **Invariants:** notes keep their beat positions (they move with the grid), as with the existing offset edit.
- **Reject/failure behavior:** a stale revision or unstable estimate (not "stable") disables Apply.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^core\.'`; manual tap-and-apply on a fixture song.
- **Out of scope:** multi-segment tempo detection.

Implementation review (2026-10-04): Atomic Apply, rounded choices, combined cached ghost projection and revision/session rejection implemented. Core suite 1342/1342 and tap/settings focused 274 assertions in 14 cases pass; production panel event workflows 74 assertions in 6 cases pass. Required fixture tap-and-apply visual Verify remains unperformed because isolated Xvfb socket creation was sandbox-rejected; root final integration/visual gate pending. See `memory/coordination/tap-apply.md` for exact ownership and evidence.

## T-283 Ctrl-drag a single beat to fit the audio (local fit)

- **Status:** done
- **Outcome:** Ctrl-dragging an unlocked beat marker in the Compose rail pins that beat to the pointer's audio frame by changing only the BPM segment from the previous anchor (or previous BPM change) to the dragged beat; the grid after it moves with the beat (user decision 2026-09-30, question 7); preview and commit work like the existing interval fit.
- **Read first:** `include/wormedit/core/bpm_editor.h` (`beat_interval_drag_t::propose`, `proposal_t::revise`, `apply_proposal`), `include/wormedit/core/timing_anchor_editor.h`, `src/sys/compose/input/compose_input.cpp` (existing rail drag), `docs/chart-editor-plan/playback-audio.md` (beat-fit modes).
- **Files owned:** `include/wormedit/core/bpm_editor.h`, `src/core/bpm_editor.cpp`, `tests/core/bpm_editor_tests.cpp`, `src/sys/compose/input/compose_input.cpp`, `src/ui/nuklear/compose/compose_input_panel.cpp`.
- **Steps:** 1. Core solver: insert or update one BPM change at the previous anchor so the dragged beat lands on the target frame exactly (rational). 2. Reuse the interval-fit preview path. 3. Tests: fit with and without an existing BPM change at the previous anchor; locked anchor between them rejects; undo.
- **Invariants:** anchors before the previous anchor never move; locked anchors after the dragged beat block the drag with a message instead of moving.
- **Reject/failure behavior:** non-positive or overflowing BPM rejects.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^core\.'`; manual drag.
- **Out of scope:** preserving both neighbors.
- **Result (2026-10-08):** `begin_beat_interval_anchor_drag` anchors at the latest earlier BPM change or timing anchor; with no BPM change there it inserts one BPM change (exact rational, one undoable command, no-op release commits nothing) and otherwise updates the existing one. Locked-anchor and non-positive BPM rejects are kept; compose_input.cpp no longer rejects a timing-anchor-only anchor. `ctest -R '^core\.'` 1654/1654 passed, `-R 'beat fit|BPM|bpm'` 50/50 passed, event-harness 249/249 passed, `-R '^documentation\.'` 1/1 passed; clang-tidy reports no new complexity warnings in bpm_editor.cpp or compose_input.cpp (pre-existing: update_bmson_bgm_move, build_speed_graph).

## T-280 Add a time-anchoring policy for BPM edits

- **Status:** done (2026-10-22)
- **Outcome:** BPM and timing edits keep every object's musical position by default (objects move in time with the grid, user decision 2026-09-30, question 5); a per-edit option "Keep audio time of notes" re-positions playable notes, BGM, and audio-time markers so their audio times stay fixed, shown in the edit preview.
- **Read first:** `include/wormedit/core/bpm_editor.h` (`apply_bpm_edit`), `include/wormedit/core/timing.h` (`musical_position_at`), `docs/chart-editor-plan/document-model.md` (positioning domain paragraph), `include/wormedit/core/quantize.h` (exact repositioning helpers).
- **Files owned:** `include/wormedit/core/bpm_editor.h`, `src/core/bpm_editor.cpp`, `tests/core/bpm_editor_tests.cpp`, `src/sys/timing/timing_edit_runtime.cpp`, `src/ui/nuklear/compose/compose_inspector.cpp`.
- **Supporting ownership approved (coordinator, 2026-10-22):** `include/wormedit/core/command.h`, `src/core/command.cpp`, `tests/core/command_tests.cpp`, `docs/architecture.md` (a shared read-only preview boundary owns disposable history, with no new manual execution allowance), `src/ui/nuklear/compose/compose_panel.cpp`, `src/ui/nuklear/timing/timing_stage_editor.h` (share controls with the production inline editor; clicking an option must not cancel its draft), `include/wormedit/core/timing_event_access.h`, `include/wormedit/core/pause_warp_editor.h`, `src/core/pause_warp_editor.cpp` (compose BPM/pause/warp edits before publication), `include/wormedit/core/timing_edit_policy.h`, `include/wormedit/core/timing_reposition.h`, `src/core/timing_reposition.cpp`, `src/core/chart_position_storage.h`, `src/core/quantize.cpp`, `include/wormedit/core/quantize.h`, `src/core/measure_editor.cpp`, `include/wormedit/core/measure_editor.h`, `include/wormedit/core/timing_lane_controller.h`, `src/core/timing_lane_controller.cpp`, `src/sys/app/application.cpp`, `src/sys/app/application_timing_stage.cpp`, `src/sys/timing/timing_view.cpp`, `src/ui/frontend/timing_preview.h`, `src/ui/frontend/actions.h`, `src/ui/nuklear/timing/timing_stage_editor.cpp`, `tests/core/timing_reposition_tests.cpp`, `tests/ui/timing_anchoring_event_harness_tests.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`, `docs/manual/chapters/timing.adoc`, `memory/chart-editor-status/resume.md`. Reuse the existing row-storage and collision validators, shared transaction stages and proposal lifecycle; expose the option on the actual timing form after T-621 rather than duplicating inspector state.
- **Implementation (2026-10-22):** per-edit anchoring composes exact old-time/new-row mapping into the shared timing transaction, including playable notes, hold tails, BGM spans and retained sound-channel events. Audio-time bookmarks/sections retain their stored times. The production inline BPM/pause editor and timing form share policy controls and movement/rounding counts; rejected confirmation keeps the draft editable. Explicit quantization permits rounding but cannot permit new collisions or invalid layouts. Existing snap, measure-extension, row-storage and quantizer validators are reused. Retained BMS control flow, source objects inside warps and invalid exact clocks reject audio anchoring; audible objects at a new warp plateau map to its playable exit. No per-object flags or increased execution/complexity allowances were added.
- **GCC/native evidence (2026-10-22):** GATE passes **4,456/4,456**, build, whitespace and **14-TU** changed-C++ complexity (`/tmp/t280-complete-gate.log`). Tests cover both policies on an osu!mania import, hold/BGM/channel endpoints, pause insertion/deletion, explicit rounding recovery, collision rejection, shared preview isolation and actual inline checkbox/rejected-popup emission. Two warp cases first failed (three assertions), then pass **44 assertions** after the exit-side/source-warp fixes (`/tmp/t280-warp-before.log`, `/tmp/t280-warp-after.log`). Isolated Xvfb native save/Undo/save plus independent rational-time inspection proves all eight notes retain exact times at **120→240 BPM**, chart growth **8→15** measures, and one Undo restores original rows/BPM/extent (`/tmp/t280-native-{preview,applied,undone}.png`, applied/undone `.wormedit` snapshots).
- **Clang evidence (2026-10-22):** Linux Clang configure/build succeeds and the final full suite passes **4,456/4,456** (`/tmp/t280-clang-final.log`). The initial run exposed a slicer cancellation-test assumption; its independent T-332 test correction accepts an output parent that was never created, with 30 focused passes under each compiler. No T-280 behavior failed that run. libc++ remains unavailable.
- **Steps:** 1. Policy enum on timing edit commands (default `musical`). 2. `audio` policy: compute each affected object's audio time before, its exact row after (inverse lookup), quantize only if the resolution cannot represent it (report count). 3. Preview counts; checkbox in the timing editor. 4. Tests for both policies with an osu!mania import.
- **Invariants:** default behavior unchanged from today.
- **Reject/failure behavior:** positions that cannot be represented exactly are reported and the edit is rejected unless the user allows quantization.
- **Verify:** `ctest --test-dir build --output-on-failure -R '^core\.'`.
- **Out of scope:** per-object anchoring flags.

## T-294 Keep imported cross-measure holds in their start measure

- **Status:** done
- **Outcome:** SM/SSC holds and rolls crossing a measure boundary belong to their head measure; editing audio offset, including Shift-drag, commits without a spurious note-container validation error.
- **Read first:** `src/formats/stepmania.cpp` (`pending_hold_t`, `append_hold_tail`), `src/core/audio_offset_editor.cpp`, `src/core/document.cpp` (`validate_chart_note`), `tests/formats/stepmania_tests.cpp`.
- **Files owned:** `src/formats/stepmania.cpp`, `tests/formats/stepmania_tests.cpp`.
- **Steps:** 1. Reproduce parsing and offset rejection with the user's `1998.sm`. 2. Retain the head measure index while parsing a hold and append the completed note there. 3. Verify SM/SSC hold and roll containment, offset undo, round-trip validation, and isolated Shift-drag with the actual file.
- **Invariants:** head/end timing and lane identities remain unchanged; offset editing remains one exact undoable command; the document validator remains strict.
- **Reject/failure behavior:** malformed unmatched hold heads/tails keep their existing parse diagnostics.
- **Verify:** `cmake --build build`; `ctest --test-dir build --output-on-failure -R '^core\..*StepMania'`; affected-file clang-tidy; actual `1998.sm` Shift-drag in Xvfb with SDL dummy.
- **Out of scope:** repairing previously saved invalid native projects; changing offset semantics or the drag gesture.

- **Verification result:** Full application build passed and all 1,017 tests passed (46.32 s), including SM/SSC cross-measure hold/roll offset, undo and round-trip regressions. Parsing the actual `1998.sm` now accepts the exact offset command. An isolated Xvfb/SDL-dummy Shift-drag changed the displayed offset from +0.000 s to +0.626 s and showed the successful waveform-drag status; the original song file was not modified. Affected-file clang-tidy was checked for new cognitive-complexity violations.
