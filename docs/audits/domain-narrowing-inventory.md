# Domain narrowing: survey inventory (2026-12-05)

Survey for the [domain narrowing pass](domain-narrowing-pass.md), done read-only on `main` at
`2de35f2b`. Below is the condensed record. The full report lives in the coordinator thread.

## Baseline

Measurement:
- Denominator: the 155 translation units in `build/CMakeFiles/wormedit.dir`, the executable's own
  target.
- Fan-in: the number of those `*.o.d` files that list the header, directly or transitively.
- Churn: `git log --since=2026-09-01 --format= --name-only -- <path> | wc -l`.
- Libraries such as `wormedit_ui_frontend_common` are measured separately. One example is
  `compose_sounds_panel.cpp`, which needs its own `.o.d` check.

| Header | Fan-in | Churn | Product |
|---|---:|---:|---:|
| Former frontend umbrella | 89 | 283 | 25,187 |
| `include/wormedit/core/document.h` | 130 | 93 | 12,090 |
| `src/ui/frontend/compose.h` | 96 | 50 | 4,800 |
| `include/wormedit/core/command.h` | 107 | 44 | 4,708 |
| `src/ui/frontend/actions.h` | 91 | 42 | 3,822 |
| `include/wormedit/core/vocabulary.h` | 150 | 21 | 3,150 |
| `include/wormedit/core/timing.h` | 82 | 31 | 2,542 |
| `include/wormedit/core/workspace.h` | 87 | 28 | 2,436 |
| `include/wormedit/core/storyboard.h` | 130 | — | via `document.h` |
| `src/sys/app/application_command_state.h` | 52 | 24 | 1,248 |

## Ranked inventory

1. **Sounds panel and projection.** Today it receives `ComposePanelContext` and the whole Compose
   root. Of the view, it reads 42 member names: 33 for sounds, 3 for the stamp, 4 mode flags and
   2 for the draw source. The target is `compose_sounds_view_t`, a panel-owned
   `compose_sounds_state_t`, and narrow action emission. Size L.
2. **Frontend umbrella edges.** At the baseline, these headers included the frontend umbrella:
   - `recipe_form.h`, `compose_bgm_bar.h` and `compose_timing_geometry.h`;
   - `timing_preview.h`, which includes `compose.h` for a single marker value.

   Removing the three umbrella edges could drop the former umbrella from up to 26 TUs. Size S.
3. **Storyboard data through `document.h`.** The document stores the model by value, but including
   it pulls in the OSB parser, emitter and evaluator declarations. Split out
   `storyboard_types.h`; about 76 TUs could drop the API header. Size S/M.
4. **Compose root and geometry helpers.** Group `compose_view_t` by consumer and lifetime. Have the
   geometry queries take a partition value or row span instead of the root. Size M per feature.
5. **Command state and services.** `restart_mute_scope_t` takes the whole application state just to
   keep a `transport_commands_t&`. Give `transport_commands_t` its own header. Size S/M.
6. **Playback schedule and timing evaluator.** `preview_bridge.h` pulls in `timing.h` for schedule
   value types. The measured payoff is small, about 5 TUs. Size M.
7. **BGA and Resources leaf helpers.** Each helper should take a row plus a `song_id_t`, a span or a
   `request_stamp_t`. After that, isolate the BGA panel. Size S, then M.
8. **Compose input families.** `resource_pointer_spec` reaches through the whole input context. It
   should take the facts that admission already established. Size S/M.
9. **Slot vocabulary.** The panel and the free BMP slot command each format slots locally. Core
   free-slot search takes `"WAV"`/`"BMP"` strings and a sentinel cursor. Size S, then M.
10. **Audio asset registration.** It uses `song_document_t` only for `document.id`. The preview
    presenter builds its cache stamp from the whole history. Size S.
11. **Marker navigation and BPM/pause validation leaves.** They take the whole song or chart
    context. Size S each.
12. **BMS writer `export_title_artist`.** It takes the song and chart documents but only uses their
    metadata. Size S.
13. **Command, workspace, frame-action and scene headers.** Split one only when a consumer is
    demonstrated. Size M/L, high risk.

**Left alone:**
- `vocabulary.h` and `diagnostic.h`: they are shared value contracts.
- `read_charts`, publication, the native codecs and autosave/journal snapshots: covering the whole
  song is their job.
- `preview_session_t` and `transport_t`: they are lifecycle owners.
- `project.h` and `preferences.h`: the survey found no split with a high payoff.

## Seams that stay

| Concern | Seam |
|---|---|
| Activation, focus and reveal | Stamped `run_targeted_ui_action`, plus a named dock activation/reveal operation that carries typed identity. |
| Modal occlusion | A scoped `compose_input_occlusion_scope_t`, resolved at dock dispatch. Whole-window admission stays a shared query. |
| Edit identity | `request_stamp_t` at the UI boundary; `document_stamp_t` and `chart_stamp_t` in the core runners. |
| Draw source, arming and drops | Named arming and draw-source operations. Panel bounds and stamped file results are separate handoffs. |
| Feedback and navigation | `compose_action_outcome_t`, the shared finisher, `notification_sink_t`, `workspace_navigation_t`. |
| Publication and transport | The transaction and `document_publication_observer_t`; `transport_commands_t`; the playhead snapshot. |

## Lanes

**Wave 1** owns disjoint files and needs no owner decisions:
- **A. Umbrella edges.**
- **B. Storyboard value header.**
- **C+D. Sounds slot values and audio registration identity.**

**Later:**
- **Sounds contract, then renderer.** One owner for `compose.h` and the Compose state. Waits for
  the owner's answers to questions 1–2.
- **E. Transport header and leaf scopes.**
- **F. Resource input admission.**
- Then BGA, Compose geometry slices, the marker-view extraction, and the schedule split.

## Owner decisions (2026-12-05)

1. **Sounds actions:** a narrow adapter over the existing Compose request slot. Frame arbitration
   (the first writer claims the frame) and the separate Draw-source queue stay as they are.
2. **Occlusion:** the dock dispatcher resolves occlusion and passes Sounds an "input available"
   answer. The view-specific occlusion scope stays. There is no program-wide input policy.
3. **Slot API:** type the public free-slot search now. It takes `bms_resource_namespace_t` and an
   optional starting slot (`nullopt` means before 01) and returns a typed slot. Wrap order and
   reserved-`00` handling stay as they are.
4. **Public headers:** callers add direct includes immediately; there are no compatibility
   umbrellas. This one is a coordinator decision, following the narrowest-domain rule.

## Measurement correction

The survey's warm build still held dependency files from before the sys target split. A fresh
configure at `7d74d8e6` has 83 TUs in `wormedit.dir` and 73 in `wormedit_sys_shared.dir`, and
`storyboard.h` appeared in 58/83 and 73/73. Measure later lanes on a fresh configure and report
both targets. The ranking in this document still holds; only its absolute numbers are stale.

## Progress (2026-12-05)

Measured on fresh configures: `wormedit.dir` has 83 TUs, `wormedit_sys_shared.dir` 73 and
`wormedit_ui_frontend_common.dir` 70.

- **Wave 1:**
  - **A.** Three Compose headers no longer include the former frontend umbrella, whose app fan-in went from 49
    to 42.
  - **B.** `storyboard_types.h` and `storyboard_draw_instance.h` were split out. `storyboard.h`
    went from 58/83 to 1/83 and from 73/73 to 0/73.
  - **C+D.** Typed slots in the Sounds panel; audio registration by song and asset ID.
- **Wave 2:**
  - **Sounds view contract.** `compose_sounds_view.h` was added. The coordinator accepted +1/+2
    on 76 ancestor headers.
  - **E.** `transport_commands.h` was added; the mute scope and skip origin take only what they
    use.
  - **F.** Resource input admission happens at the route, and the role calculation has
    fixture-free tests.
  - **Typed free-slot search.**
- **Wave 3:**
  - **Sounds renderer isolation.** The panel's dependency list went from 100 to 36 first-party
    headers. It no longer includes `compose.h`, `compose_state.h` or `ui/nuklear/app/`.
    `compose.h` went from 56 to 54 (app) and from 69 to 64 (UI library).
    `compose_sounds_panel.h` dropped under the fan-out limit.
  - **Core and format leaves (items 9–12).**
  - **BGA/Resources leaf helpers (item 7, first step).**
- **Sounds boxing.** C++ translation units under `src/` and `tests/` from fresh
  `-DBUILD_TESTING=ON` configures, measured with `clang-scan-deps -format=make`:

  | Header | Before (1,041 TUs) | After (1,042 TUs) |
  |---|---:|---:|
  | `compose_sounds_view.h` | 425 | 34 |
  | `compose_sounds_state.h` | 99 | 25 |
  | `compose.h` | 424 | 425 |

  The new `compose.cpp` owns the view's special members and accounts for the extra TU.

- **BGA and semantic-layers boxing.** Same method as Sounds (1,044 TUs before and after; no
  `.cpp` was added). The four slice headers are held as `indirect_t` in `compose_view_t` and the
  Nuklear Compose state. `compose.h` and `compose_state.h` only forward-declare them.

  | Header | Before | After |
  |---|---:|---:|
  | `compose_bga_catalog_view.h` | 425 | 22 |
  | `compose_semantic_layers_view.h` | 425 | 32 |
  | `compose_bga_catalog_state.h` | 98 | 19 |
  | `compose_layers_state.h` | 98 | 21 |
  | `compose.h` | 424 | 424 |
  | `compose_state.h` | 97 | 97 |

  Shared value types moved into leaf headers so the root does not include the slice:
  `compose_bga_event_view.h` (36 TUs; `compose.h` forward-declares the type for its
  `bga_events` vector) and `compose_semantic_layer_view.h` (43 TUs). `compose_bga_stack_state.h`
  (98 TUs, eight stable scalar fields) stays a plain member; boxing it would only add an
  allocation. The header fan-out ratchet dropped 76 rows by 1 to 3 and removed the three rows
  that had been added at 60 (`compose_quantize_request.h`, `options_runtime.h`,
  `update_service.h`). Nothing went up.

- **Sys semantic-layer state boxing.** `application_command_state_t::project_t::semantic_layer_state_t`
  became `semantic_layer_command_state_t` in `src/sys/app/semantic_layer_state.h`, held as
  `indirect_t` in `project_t`. `project_t` declares its special members and
  `application_command_state.cpp` defaults them; `reset_application_project_edit_state` still
  assigns `project = {}`, which now costs one box allocation per project reset. Same method as
  above: first-party TU entries (1,044 before, 1,046 after) from a fresh configure, with
  `clang-scan-deps -format=make`. The two extra entries are the new `compose_sound_selection.cpp`.

  | TUs that see the struct's definition | Before | After |
  |---|---:|---:|
  | through `application_command_state.h` / `semantic_layer_state.h` | 151 | 25 |
  | `application_command_state.h` itself | 151 | 153 |

  Counted by unique source file, the TUs that see the struct drop from 107 to 20. Two inline
  readers moved out of widely included headers: `compose_same_sound_objects` (new
  `compose_sound_selection.cpp`) and `semantic_layer_paint_target_layer` (`compose_input.cpp`). The
  header fan-out ratchet did not change: no baseline row moved and the new header is a leaf.

- **Recipe form boxing.** Same method (1,044 TUs before and after; no `.cpp` was added). The
  form slice moved into `compose_recipe_form_view.h` and is held as `indirect_t` in
  `compose_view_t`; `compose.h` only forward-declares it. Workspace resets reuse the box and the
  slice's own `reset()` keeps the containers and the stored form, as before.

  | Header | Before | After |
  |---|---:|---:|
  | `compose_recipe_form_view.h` (the view slice) | 424 (in `compose.h`) | 12 |
  | `compose.h` | 424 | 424 |

  `timing_recipe_form_t` and its helper types stay in `compose.h`. `compose_requests.h` (360 TUs)
  and the Nuklear Compose state hold it by value, and splitting it into a leaf header raised the
  header fan-out of every header that includes both. Boxing it needs the request payload to hold
  it as `indirect_t` too, which is a separate change. The fan-out baseline did not change.

- **Workspace panel views boxing.** Same method: 1,046 first-party TUs before and 1,047 after
  (the new `workspace.cpp` owns `workspace_view_t`'s special members and the reset helper). The
  Options, Setup, Metadata and Audio Slices views each got their own header and are held as
  `indirect_t` in `workspace_view_t`, which only forward-declares them. `reset()` still adopts
  the boxes through `workspace_view_t::adopting_panels_of`, so it allocates nothing.

  | TUs that see the view's definition | Before (old header) | After (new header) |
  |---|---:|---:|
  | Options: `options_notifications.h` → `options_view.h` | 188 | 44 |
  | Setup: `project.h` → `setup_view.h` | 287 | 33 |
  | Metadata: `metadata_audio.h` → `metadata_view.h` | 205 | 43 |
  | Audio Slices: `metadata_audio.h` → `audio_slices_view.h` | 205 | 31 |

  | Wide header | Before | After |
  |---|---:|---:|
  | `metadata_audio.h` (now only the waveform viewport and sound usage requests) | 205 | 88 |
  | `options_notifications.h` | 188 | 184 |
  | `project.h` | 287 | 288 |
  | `workspace.h` | 177 | 178 |

  `compose_lane_view_t` moved into the leaf `compose_lane_view.h` so that `options_view.h` does
  not pull in `compose.h`; `audio_view_limits.h` holds the three Audio constants. `project.h` and
  `workspace.h` gain one TU each only because `workspace.cpp` includes them. The header
  fan-out ratchet lowered 10 rows by 1 or 2 and raised 47 rows by exactly 1: every header that
  includes `compose.h` now also pulls in `compose_lane_view.h`. No row was removed.
  `workspace_view_t` members that had no initializer now have `{}`, because the out-of-line
  default constructor would otherwise leave them uninitialized.

- **Audio Slices compile isolation (2026-12-06).** Clang 23's `clang-scan-deps -format=make`
  counted 1,046 first-party C++ compile commands at `fda2ebf5` and 1,047 after the change.
  The Audio Slices panel fell from 77 to 44 first-party headers and drops both `compose.h`
  and `project.h`. Audio and Compose share the drag anchor, and the small out-of-line
  audio request implementation adds one TU with 20 first-party headers. Tap Timing dropped
  from 43 to 24, Player Preview from 47 to 30 and its texture backend from 34 to 15.

  | Header | TUs before | TUs after |
  |---|---:|---:|
  | Frontend `compose.h` | 370 | 342 |
  | Frontend `project.h` | 288 | 250 |
  | `options_view.h` | 44 | 32 |
  | `audio_slices_view.h` | 31 | 31 |
  | Core `document.h` | 711 | 693 |

  The recipe form, timing marker and pointer drag anchor each add one leaf to closures
  that still need their original owner. Those increases are cumulative in the fan-out
  ratchet (+2 on 43 rows and +3 on 13). The player preview presenter dropped below the
  60-header threshold.

**Next candidates:**
- Group the rest of `compose_view_t` by consumer.
- Compose geometry slices and the marker-value extraction.
- The playback schedule split (item 6, low measured payoff).
- Narrow the command, workspace and scene headers only when a consumer demonstrates the need.

### Frontend umbrella retired

Replaced the umbrella at its 59 direct include sites with surface headers and forward
declarations. The UI boundary check rejects recreating it. The metadata drop target now has
its own leaf header, and the runtime declarations no longer pull in the workspace action.

Clang 23's `clang-scan-deps -compilation-database <scratch>/compile_commands.json -format=make`
scanned 1,045 first-party C++ compilation commands under `src/` and `tests/` before and
after, including sources built into multiple targets. Both scans used an out-of-tree
`BUILD_TESTING=ON` configure with C++ module scanning, precompiled headers and the SDL
Wayland backend disabled so the database could be scanned before building generated files.

| Frontend header | Before | After |
|---|---:|---:|
| `compose.h` | 426 | 378 |
| `metadata_audio.h` | 383 | 205 |
| `options_notifications.h` | 305 | 188 |
| `project.h` | 373 | 287 |
| `runtime.h` | 299 | 146 |
| `timing_preview.h` | 394 | 231 |
| `actions.h` | 312 | 137 |
| `workspace.h` | 177 | 177 |
| Former frontend umbrella | 277 | 0 |

## Boxed-slice audit (2026-12-06)

This audit picks targets for the [boxed-slice idiom](../chart-editor-plan/decisions/code-style.md#narrowest-domain-owner-2026-12-05)
(`indirect_t`).

**How it was measured.**
- Fan-in: `clang-scan-deps` over a fresh `-DBUILD_TESTING=ON` configure. That is 1,057
  first-party TUs across all targets, tests included.
- Churn: commits since the frontend split on 2026-10-22.
- Field churn: per-commit `-U0` hunks inside each struct, grouped by field prefix.

**Root structs, by churn × fan-in:**

| Root | Header fan-in | Struct commits | Hottest field groups (commit touches) |
|---|---:|---:|---|
| `compose_view_t` | 424 | 27 | Sounds `keysound*` 24, `semantic_layer*` 11, `bga*` 10 |
| `worm_ui_nuklear_compose_state_t` | 98 | 20 | Sounds `keysound*`/`sound*` 73, `bga*` 20 |
| `application_command_state_t` | 151 | 19 | Spread out; `semantic*` 7 is the largest group |
| `workspace_action_t` | 312 | 18 | Already split into per-family request headers; most touches predate that |
| `song_document_t` | 709 | 9 | Spread out; it is the model, so it is narrowed by splitting type headers, not by boxing |

**Cost of a Sounds field edit before boxing.**
- `compose_sounds_view.h`: 425 TUs rebuild. About 43 source files use the Sounds view or state.
- `compose_sounds_state.h`: 99 TUs rebuild.

**Order.**
1. Box the Sounds view and state.
2. Extract and box a semantic-layers slice (about 30 flat `semantic_layer_*` fields in
   `compose_view_t`).
3. Extract and box the BGA catalog view and state.

Leave `application_command_state_t` and `song_document_t` as they are until a slice there shows
concentrated churn.

## Candidate churn measurement (2026-12-06)

This measurement was taken after the Sounds, BGA and semantic-layers boxing. Method:
- **Fan-in:** a fresh `clang-scan-deps` scan at `b559e030`, over 1,061 first-party TUs.
- **Field owners:** libclang lists every field of every struct in a first-party header with
  fan-in of 40 or more.
- **Churn:** for each struct, the number of distinct commits that added or removed a line
  declaring one of its current fields. The window is 2026-09-01 to 2026-12-05; the narrowing
  commits from 2026-12-05 on are excluded.

**Boxing candidates** (a concentrated slice behind a wide root):

| Slice | Header fan-in | Commits | Fields | Note |
|---|---:|---:|---:|---|
| `compose_recipe_form_view_t` (and `timing_recipe_form_t`) | 424 | 7 (+3) | 13 | Already its own struct in `compose.h`, so it can be boxed as it is. |
| `options_view_t` | 334 | 11 | 45 | Held in `workspace_view_t`. At the time of the audit, it was also reached through `actions.h` and the former frontend umbrella. |
| `metadata_view_t` / `audio_slices_view_t` | 435 | 7 / 7 | 76 / 28 | `compose.h` includes `metadata_audio.h` only for `waveform_row_view_t`. |
| `application_command_state_t::project_t::semantic_layer_state_t` | 151 | 6 | 22 | A nested sys struct; most of its fields changed in the last six weeks. |

**Umbrella edges to cut first.** These are cheap, and boxing the panel views is pointless until
they are gone:
- `compose.h` includes `metadata_audio.h` only for `waveform_row_view_t`. Move that type into a
  leaf header.
- `metadata_audio.h` includes `project.h` and uses nothing from it.
- `compose_requests.h` includes `project.h` only for `WormUiExistingFilesChoice`.
- `actions.h` includes `options_notifications.h` only for `options_action_t`,
  `notification_action_t` and two enums. Split the action types into a leaf header.
- The former frontend umbrella reached 277 TUs at the time of this audit. See
  [Frontend umbrella retired](#frontend-umbrella-retired) for the effect of replacing it.

**Not boxing candidates:**
- **The rest of `compose_view_t`.** Its churn is spread out: no field changed in more than 3
  commits, and the largest groups are timing lanes (7), the canvas BGA lane (7), waveform rows
  (5), area and selection previews (5) and BGM (4). Group them only when one of them heats up.
- **The core model.** `song_document_t` (16 commits), `chart_document_t` (13),
  `document_history_t` (11) and `chart_indices_t` (9) churn the most against a fan-in of 360–709.
  But they are the model, and their sub-types are held by value. Narrow their consumers instead,
  through type headers and `T::from` at the edges.

Caveat: the counts match by field name, so they include renames and the mechanical moves of
the October refactor cards.
