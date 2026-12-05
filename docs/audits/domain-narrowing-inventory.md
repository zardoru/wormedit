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
| `src/ui/frontend.h` | 89 | 283 | 25,187 |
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
2. **Frontend umbrella edges.** These headers include `ui/frontend.h` but need much less:
   - `recipe_form.h`, `compose_bgm_bar.h` and `compose_timing_geometry.h`;
   - `timing_preview.h`, which includes `compose.h` for a single marker value.

   Removing the three umbrella edges could drop `frontend.h` from up to 26 TUs. Size S.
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

## Owner questions

1. Sounds actions: should they go through a narrow adapter over the existing Compose request slot,
   or through a separate public request type?
2. Occlusion: should the Sounds query only move behind the dock dispatcher, or should an explicit
   policy be passed through every Compose input route?
3. Slot API: should the public free-slot search change to a typed namespace and result now, or
   stay as it is with typed internals?
4. Public headers: callers add direct includes immediately, with no compatibility umbrellas.
   Coordinator decision, following the narrowest-domain rule.
