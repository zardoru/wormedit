# Dialogs: one shared dialog surface, Unsaved changes, Tap timing and tooltip occlusion (2026-10-05 feedback)

[Back to the task card index](../tasks.md).

User feedback from 2026-10-05 on two screenshots. The Tap timing window is badly
designed. Modal padding is uneven left to right with gaps at the bottom. Unsaved
changes shows an unrelated import diagnostic and empty space below it. Nuklear's
draggable title bar is useless on a dialog nobody moves, and in fact cannot move.

The causes, found while planning:

- Every dialog calls `nk_begin` with `NK_WINDOW_TITLE` and a hard-coded height, so leftover height becomes bottom gaps.
- Windows without `NK_WINDOW_NO_SCROLLBAR` reserve a scrollbar gutter on the right, so the padding looks uneven.
- `render_close_confirmation` prints `close_feedback` as `status_text`, which is the last routine notification, not anything about closing.
- The stray "\udio is unavailable…" box over Tap timing is the status-bar overview tooltip (`render_status_minimap`). Its hover check is a raw rectangle test, so it fires through windows on top.

## Dialog design rules (apply to every card here)

- **Surface:** `chrome::paint_surface` at elevation 2 (T-436): rounded corners of 8 px, a soft shadow that falls over the workspace, and a 1 px `border_hover` stroke. No Nuklear title bar. Alerts remain immovable; settings tools may opt into a grip and draggable header (T-532).
- **Padding:** 16 px on every side, and 8 px between rows. No scrollbar gutter unless the body really scrolls.
- **Header:** a 15 px title row (bold or `text_strong` color) with a ghost close icon at the right for non-modal tools. Confirmation dialogs have no close icon, and Escape cancels them.
- **Body:** say a thing once, and put secondary explanations in tooltips. No wall of help sentences.
- **Footer:** buttons are right-aligned and the same height (28 px). The primary action is rightmost, uses the accent fill, and Enter triggers it. A destructive action sits at the far left, separated by space. Escape triggers Cancel.
- **Size:** the height fits the content, measured on the previous frame (two-pass). The dialog is centered in the window. Modal dialogs dim the window behind them with `rgba(0,0,0,0.35)`. Options is a settings-tool exception (T-527/T-532): it opts into retained resizing and header movement, expands its scrollable panes and anchors actions at the bottom. Existing confirmations keep content-fit sizing.

## T-407 Add a shared `chrome::Dialog` component

- **Status:** done
- **Mockup:** [unsaved-changes.svg](../mockups/unsaved-changes.svg) (reference: match its structure and hierarchy)
- **Outcome:** `chrome::Dialog` draws a dialog that follows the rules above. Unit tests show equal left and right insets, a height that fits its content within 1 px after the second frame, Escape mapped to cancel and Enter mapped to the primary action, and no dragging.
- **Read first:** `src/ui/nuklear/chrome/chrome.h` (`menu_panel`, `menu_surface_begin`), `src/ui/nuklear/chrome/context_menu.h` (a lifecycle component with the same shape), `src/ui/nuklear/app/frontend.cpp` (`begin_project_modal`).
- **Files owned:** new `src/ui/nuklear/chrome/dialog.h`, new `src/ui/nuklear/chrome/dialog.cpp`, `src/ui/nuklear/chrome/chrome.h`, `CMakeLists.txt`, `tests/CMakeLists.txt`, new `tests/ui/dialog_tests.cpp`, this card.
- **Result (2026-10-09):** `src/ui/nuklear/dialog.h/.cpp` add `chrome::Dialog` with `dialog_begin`, `dialog_footer_begin(buttons, destructive_first)`, `dialog_button(label, role)` and `dialog_end` returning `DialogResult` (primary, secondary, destructive, cancel). It paints through `surface_window_begin` at elevation 2 with 16 px padding and 8 px spacing (restored afterwards), NO_SCROLLBAR, no title bar and no dragging; a modal draws a dimming backdrop window (`rgba(0,0,0,0.35)`) that swallows input; the height is the previous frame's measured content, centered, clamped with a 16 px margin (the body then scrolls). Escape maps to cancel, Enter to primary when a primary button was drawn. `chrome.h` was not edited. Eight unit cases in `tests/ui/dialog_tests.cpp` (insets, height fit within 1 px, restore, Escape/Enter, roles and right alignment, no dragging, modal blocking, clamp) run in the event-harness executable with the `event-harness` label. Existing ad-hoc dialog windows for the migration cards are listed in the batch report.
- **Steps:**
  1. Give the API `begin(context, id, title, {modal, closable, width})` → bool, `footer_begin()`, `button(label, role)` with roles primary, secondary and destructive, and `end()` → a result enum.
  2. Begin with `NK_WINDOW_NO_SCROLLBAR | NK_WINDOW_BORDER`, transparent window fills and a painted surface. Set `window.padding` to (16, 16) and `spacing` to (8, 8) for the duration, and restore them afterwards.
  3. Remember each dialog's measured content height from the last frame (`layout->at_y` minus the start), and use it for this frame's bounds.
  4. Draw the backdrop for modal dialogs on the background window's canvas.
  5. Write the tests listed in **Outcome**.
- **Invariants:** input never passes through a modal dialog to the workspace.
- **Reject/failure behavior:** a window too small for the dialog clamps it to the window with a 16 px margin, and the body scrolls.
- **Verify:** `cmake --build build`; `ctest --test-dir build --output-on-failure -R 'dialog'`; `clang-tidy -p build src/ui/nuklear/chrome/dialog.cpp`.
- **Out of scope:** migrating existing dialogs (T-408, T-409, T-411).

## T-408 Rebuild Unsaved changes on the shared dialog

- **Status:** done
- **Mockup:** [unsaved-changes.svg](../mockups/unsaved-changes.svg) (reference: match its structure and hierarchy)
- **Outcome:** the dialog shows the title "Unsaved changes", then "Save your changes before quitting WormEdit?" (or "…closing this project?"), then a footer with `[Discard changes]` at the left and `[Cancel] [Save]` at the right, where Save is primary. It shows no import or other notification text and leaves no empty space.
- **Read first:** `src/ui/nuklear/app/frontend.cpp` (`render_close_confirmation`), `src/sys/app/main.cpp` (`close_confirmation_view`, `close_feedback`), the former frontend contract (`WormUiCloseConfirmationView`).
- **Files owned:** `src/ui/nuklear/app/frontend.cpp`, `src/sys/app/main.cpp`, the former frontend contract (`status_text` of the close view only), event-harness tests, this card.
- **Result (2026-10-09):** `render_close_confirmation` now uses `chrome::Dialog` (modal, 440 px, footer `[Discard changes]` far left, `[Cancel] [Save]` with Save primary, Escape cancels, Enter saves) and the same decision, project and revision stamps and save flow as before. `src/sys/app/main.cpp` stops passing the last notification: `pending_close_t::save_failure` is set to "Save failed: <reason>" only when a save started from this dialog fails, and the view shows it as a conflict-colored line. The Dialog API grew `dialog_text` (wrapped paragraphs, no hand-picked row heights) and a `button_width` footer argument, and it now zeroes Nuklear's square window border while open (it left stray corner pixels over the painted rounded border). Four event-harness cases (text, each button with stamps, Escape and Enter, the failure line). Real-window Xvfb before and after captures: `/home/zardoru/devel/wormedit-scratch-builds/t408/` (`before.png`, `after.png`).
- **Steps:**
  1. Stop passing `close_feedback` into the view. Show a status line only for a failed save from this dialog, such as "Save failed: <reason>".
  2. Render with `chrome::Dialog` and modal mode on. Escape cancels and Enter saves.
  3. Add event-harness cases for each button, Escape, Enter and the save-failure line.
- **Invariants:** the decision, project and revision stamps are unchanged. Save without a native path still opens the file dialog.
- **Reject/failure behavior:** a stale revision closes the dialog without acting, as now.
- **Verify:** `cmake --build build`; `ctest --test-dir build -L event-harness`; an Xvfb capture of the dialog, checked against the rules.
- **Out of scope:** other dialogs.

## T-409 Redesign the Tap timing tool

- **Status:** done (2026-10-11; compact panel, native font/input fixes and complete integration verified)
- **Mockup:** [tap-timing.svg](../mockups/tap-timing.svg) (reference: match its structure and hierarchy)
- **Outcome:** Tap timing matches the layout below in an Xvfb capture. It is 420 px wide and fits its content. Each tap pulses the ring, and the result is a large BPM readout instead of five help sentences.
- **Read first:** `src/ui/nuklear/audio/tap_timing_panel.cpp`, the former frontend contract (`WormUiTapTimingView`), `src/ui/nuklear/app/frontend.cpp` (font atlas setup near `nk_font_atlas_add_from_file`).
- **Stale-plan audit (2026-10-11):** the old tool is 470×530 with a stock title bar, text estimate and combo. The current font atlas lives in `font_atlas`, so a second stable atlas handle must be added there rather than in SDL setup. Existing tap keys/math/Apply remain reusable.
- **Files owned:** `src/ui/nuklear/audio/tap_timing_panel.cpp`, `src/ui/nuklear/app/frontend.cpp` (second font size only), `src/ui/nuklear/app/sdl_backend.cpp` (if the atlas lives there), `src/ui/nuklear/render/theme.h`, the former frontend contract (tap view fields such as last-tap time), `src/sys/audio/tap_timing_runtime.cpp` (projecting those fields), event-harness tests, this card. Coordinator-approved supporting scope (2026-10-11): `src/ui/nuklear/font_atlas.cpp/.h` (real 28 px atlas entry and stable rebake handle), `src/sys/audio/tap_timing_runtime.h` (accepted-tap pulse state), `src/sys/app/main.cpp` (`project_tap_timing` scalar projection, document-backed music-role availability helper and its call only), `tests/sys/tap_timing_runtime_tests.cpp`, `tests/ui/font_atlas_tests.cpp`, `tests/ui/timing_settings_tests.cpp` (Tap fixture), new `tests/ui/tap_timing_panel_event_harness_tests.cpp`, and `tests/CMakeLists.txt`. Frontend support additionally covers a local modeless Tap view copy that blocks input under Options/popups and retires only plain Escape when Tap closes. Coordinator-approved fixture maintenance also covers the two existing covered Tap tooltip cases in `tests/ui/nuklear_event_harness_tests.cpp`: move the compact shared tool by its actual header over each target and retain coverage assertions.
- **Layout:**

  ```text
  Tap tempo                                         ✕
  ┌────────────┐
  │  ◜ ◝      │   174.02 BPM            ← 28 px font
  │  ◟ ◞      │   ±1.8 ms · stable      ← muted, green when stable
  └────────────┘   beat 0 at 12.3 ms
  ▮▮▮▮▮▮▮▮▮▯▯▯▯▯▯▯  9 / 16 taps          ← thin progress bar
  Tap T or Space on the beat              ← one hint line; it changes by state
  Round to   ( Raw | 1 | 0.5 )            ← segmented control, not a combo
  ───────────────────────────────────────────────────
  [Reset]                                  [Apply 174 BPM]
  ```

- **Steps:**
  1. Add a second font atlas entry at 28 px for numeric readouts, exposed as `theme::display_font`.
  2. Build the ring at 96 px beside the readout. Flash the segment of the last tap for 120 ms, and keep the beat follow-light while playing.
  3. Until four taps exist, the readout shows "— BPM" and the hint says "Play the song and tap T or Space on the beat". When the song is stopped, the hint says "Start playback to tap". With no music, it says "Add a music track to tap".
  4. Replace the BPM combo with a three-way `chrome::Segmented` (T-436).
  5. Make the footer a ghost Reset button on the left and a primary "Apply <n> BPM" on the right. When Apply is disabled, its tooltip gives the reason, such as unstable taps or locked timing. Move "First tap assigns the downbeat…" into that tooltip.
  6. Use `chrome::Dialog` with non-modal and closable set.
- **Invariants:** the tap capture keys, estimate math and Apply action payload are unchanged.
- **Reject/failure behavior:** Apply against a stale revision shows the reason in the hint line and keeps the taps.
- **Implementation notes (2026-10-11):** shared movable, closable modeless Dialog at 420 px; 96 px ring, accepted-tap segment flash for 120 ms, existing follow-light, true 28 px numeric font, compact deviation/beat-zero readout, thin progress, state/error hint, Raw/1/0.5 segmented control, ghost Reset and primary Apply. Added pulse state does not alter estimation or payloads; reset/clock changes clear flashes and rolling buffers keep advancing ring segments.
- **Focused evidence (2026-10-11):** all affected production and test translation units compile. Scratch-linked runtime checks passed 12 cases/103 assertions (`/tmp/t409-runtime.log`); genuine 28 px stable-handle/rebake regression passed 1 case/15 assertions (`/tmp/t409-font-fix.log`), including exact digit and em-dash glyph identity. Configured clang-tidy reports no new complexity violations (main remains 34; existing status-bar/test violations unchanged). The rebuilt integrated UI checks passed 12 cases/120 assertions (`/tmp/t409-integrated-events.log`), including modeless key capture, Apply revision, rounding, hint states and Options/Escape ownership. Both covered tooltip cases passed 2 cases/13 assertions (`/tmp/t409-covered-final.log`) with actual drag geometry retained.
- **Native review/fixes (2026-10-11):** inspected `/tmp/timing-native-open.png` and `/tmp/timing-native-proposal.png`: compact panel, readable em dash and 28 px numeric estimate, progress and active ring are visible on the actual Compose field. Native review exposed a retained font range pointer to automatic storage; the display ranges now have static lifetime. It also exposed a modal input guard that treated every held mouse button as an editor gesture; Tap now blocks real document gestures and higher popup/modal owners while allowing its own first drag. Replacing the last rounding-cell `nk_spacing` with an empty widget removes an extra blank row before the footer. These fixes preserve T/Space routing and estimator/Apply semantics.
- **Final acceptance (2026-10-11):** Normal/release builds pass; full CTest 3,293/3,293 and 432 production event cases / 6,048 assertions pass. Native stable taps show the estimate, ghost grid and enabled Apply; native Apply/Undo confirms preserved action semantics (T-239). Native stopped-state capture confirms “Start playback to tap”. Stopped music availability includes existing music-role resources, even without an explicit transport selection; the visible-only fallback scans the document instead of retaining a stale boolean. Final affected complexity has no new/increased violations. Evidence: `/tmp/timing-final-{ctest,events,frontend-tidy,focused}.log`, `/tmp/timing-hint-{build,release}.log`, `/tmp/timing-native-{proposal,applied,undone}.png`, `/tmp/timing-stopped-music-hint.png`.
- **Remaining:** None.
- **Verify:** `cmake --build build`; `ctest --test-dir build --output-on-failure -R 'tap'`; `ctest --test-dir build -L event-harness`; `scripts/smoke-compose-virtual-x.sh` with the tool open, compared with the layout.
- **Out of scope:** the estimate algorithm.

## T-410 Hide tooltips whose widget is covered by another window

- **Status:** done (2026-10-09; covered-widget tooltips hidden, uncovered ones unchanged; event-harness cases pass)
- **Done so far:** `tooltip::hovered(context, bounds)` (`tooltip.h/.cpp`) requires the pointer over `bounds` and the current window to be the topmost visible window under the pointer. Topmost is found by walking `ctx->begin` in draw order, minimized windows count as their header only. Nuklear's own `nk_window_is_hovered` only tests the rectangle, so it cannot see a covering window. `frontend.cpp`: the status-bar overview tooltip, the two menu-item tooltips (`bgm_menu_disabled_tooltip`, the sound-tooltip check in `render_workspace_menu`) and the transport timing tooltip in `report_transport_seek_hover` now use it. The transport action (`hover_source_frame`) keeps its raw rectangle check, because it feeds state, not a tooltip. Tests in `tests/ui/nuklear_event_harness_tests.cpp`: "Overview tooltip shows on an uncovered overview label" and "Overview tooltip stays hidden under a covering Tap timing window" (the second asserts the label lies inside the Tap timing bounds). A mutation check with the raw check restored made the covered case fail.
- **Follow-up units (approved 2026-10-09, tooltip paths only):** converted to `tooltip::hovered`: `chrome.h` `button_feedback` (the tooltip only; the hover highlight still uses `button_hovered`), `components.cpp` (`hit_t::tooltip_hovered` feeds `tooltip_if_hovered`; `hit.hovered` keeps driving the hover look), `compose_toolbar.cpp` (inline offset error and the audio offset lock tooltip), `compose_note_menu.cpp` (pending BGM tooltip), `compose_canvas.cpp` (lane label, BGA event and BGA resource tooltips), `compose_panel.cpp` (only the timing tooltip; the raw gate still sets hover state, so it is kept). `tooltip::hovered` takes a const context so `hit_test` can use it. Left as they are: `context_menu.cpp` `button_hovered` (disabled-reason tooltip, not in the approved list), the `button_hovered` hover highlight, and the click or state checks listed earlier (`frontend.cpp` 1620, 1925, 2141, 2174, `compose_inspector.cpp` 619-620, `compose_note_menu.cpp` 288, `compose_layers_panel.cpp` 122).
- **Event-harness coverage:** the overview pair (uncovered shows, covered under Tap timing hides; the covered case fails with the raw check restored). Component pair "Chart row button tooltip" (`Open` strip button, `Open in Compose`): uncovered shows; covered under Tap timing hides. Honest gap: the covered component case does not fail with the raw `hit.hovered` restored, because `hit_test` already returns no hover while the covering window is the active one, which is the case the harness reproduces. The fix matters only when the covered workspace is the active window, which I could not reproduce with harness clicks.
- **Not reached:** the Xvfb capture with Tap timing over the status-bar overview. A status-bar overview needs a song with audio (BGM events or a waveform); a template chart has neither, so the event-harness cases stand in for the real window.
- **Outcome:** with Tap timing (or any window) over the status-bar overview, hovering the dialog never shows "Audio is unavailable for this chart overview." An event-harness case checks a covered widget and an uncovered one.
- **Read first:** `src/ui/nuklear/chrome/tooltip.h`, `src/ui/nuklear/chrome/tooltip.cpp`, `src/ui/nuklear/app/frontend.cpp` (`render_status_minimap`).
- **Files owned:** `src/ui/nuklear/chrome/tooltip.cpp`, `src/ui/nuklear/chrome/tooltip.h`, `src/ui/nuklear/app/frontend.cpp`, `tests/ui/nuklear_event_harness_tests.cpp`, this card. Follow-up paths (approved 2026-10-09): `src/ui/nuklear/chrome/components.cpp`, `src/ui/nuklear/chrome/chrome.h`, `src/ui/nuklear/compose/compose_toolbar.cpp`, `src/ui/nuklear/compose/compose_note_menu.cpp`, `src/ui/nuklear/compose/compose_canvas.cpp`, `src/ui/nuklear/compose/compose_panel.cpp`, `src/ui/nuklear/chrome/tooltip.h`., `src/ui/nuklear/chrome/context_menu.cpp` (disabled-reason tooltip, approved 2026-10-09).
- **Result (2026-10-09, t410-menu):** `context_menu_button` (`context_menu.cpp`) now uses `tooltip::hovered` for the disabled-reason tooltip, so a covered menu item no longer shows it. No new event-harness case yet; the covered path is not reproduced in the harness.
- **Steps:**
  1. Add `tooltip::hovered(context, bounds)`. It requires `nk_input_is_mouse_hovering_rect` and that the current window is the hovered one, using `nk_window_is_hovered` together with Nuklear's top-window check.
  2. Replace the raw rectangle checks that feed tooltips in `frontend.cpp`, then grep the other Nuklear units for the same pattern.
  3. Add the event-harness cases.
- **Invariants:** tooltips on uncovered widgets keep their timing and placement.
- **Reject/failure behavior:** not applicable.
- **Verify:** `cmake --build build`; `ctest --test-dir build -L event-harness`.
- **Out of scope:** tooltip styling.

## T-411 Move the remaining dialogs onto the shared dialog

- **Status:** done
- **Mockup:** [unsaved-changes.svg](../mockups/unsaved-changes.svg) (reference: match its structure and hierarchy)
- **Outcome:** Timing Settings, External player preferences, Review sound import, Group selected sounds, Assign BMS WAV slots, the new project wizard and the project modals use `chrome::Dialog`. `grep -n NK_WINDOW_TITLE src/ui/nuklear` lists only windows the user may drag: Options, Notifications and Player preview.
- **Read first:** `src/ui/nuklear/chrome/dialog.h`, each listed source (`grep -rn 'nk_begin(' src/ui/nuklear`).
- **Files owned:** `src/ui/nuklear/timing/timing_settings_panel.cpp`, `src/ui/nuklear/preferences/external_player_panel.cpp`, `src/ui/nuklear/resources/sound_import_dialog.cpp`, `src/ui/nuklear/resources/sound_slot_batch.cpp`, `src/ui/nuklear/app/frontend.cpp` (`begin_project_modal` and wizard), affected tests, this card.
- **Result (2026-10-09):** one commit per dialog, event harness green after each: Timing Settings, External player preferences, Assign BMS WAV slots, Review sound import, Group selected sounds, the Create project wizard and the BMS text encoding dialog all use `chrome::Dialog` (`begin_project_modal` is deleted). Repeated prompts are gone (the sound-import and group review lead sentences, the group title label, the wizard's "Choose the initial chart layout", the BMS encoding heading, the three count-in sentences, the template line); the explanations moved to tooltips (count-in, argument fields, slot-batch header, Leave all ungrouped). Dialog API additions: `escape_cancels`, `enter_confirms` (modal default on, tools off), `no_input`, a `button_width` footer argument, and non-modal tool windows no longer steal focus every frame; Enter now acts through the enabled primary button. Modal dialogs now cancel on Escape and confirm on Enter; Timing Settings and External player preferences are non-modal closable tools (their close icon replaces the Nuklear title-bar X; External player Close and Save are footer buttons). Tests updated where they hard-coded coordinates or the old text; new event-harness cases per dialog.
- **Still breaking a rule or not covered:** `grep -n NK_WINDOW_TITLE src/ui/nuklear` still lists Frame timing (a draggable debug window), the BMS branches dock (not a dialog), Tap timing (T-409), Notifications, Player preview and Options. The first-frame size of a dialog is a 120 px default until measured (one frame). Xvfb captures exist for Timing Settings, External player preferences, Group selected sounds and the Create project wizard in `/home/zardoru/devel/wormedit-scratch-builds/t411/`; Assign BMS WAV slots, Review sound import and BMS text encoding open only from native file pickers, which cannot be driven in the isolated X server, so they are covered by event-harness cases only.
- **Steps:**
  1. Migrate one dialog per commit, then rebuild and run the event harness after each.
  2. For each one, delete help text that repeats a label, and move explanations into tooltips.
  3. Take one Xvfb capture of each dialog, and record any rule it still breaks on this card.
- **Invariants:** dialog actions and stamps are unchanged.
- **Reject/failure behavior:** not applicable.
- **Verify:** `cmake --build build`; `env -u DISPLAY -u WAYLAND_DISPLAY ctest --test-dir build --output-on-failure`; Xvfb captures.
- **Out of scope:** the Options window layout.

## T-436 Regularize the UI components: one set of sizes, radii, gaps and state colors

- **Status:** done (2026-10-05; headless suite and event harness pass, 1829/1829; SDL window not built or captured in the cloud: Zar to run the gallery capture locally)
- **Mockup:** [components.svg](../mockups/components.svg) (reference: match its structure and hierarchy)
- **Outcome:** `src/ui/nuklear/chrome/ui_metrics.h` defines the tokens, and `chrome` provides each component once, with all its states, built on those tokens. A hidden "UI gallery" window (opened with `--ui-gallery` or a debug command) draws every component in every state, and an Xvfb capture of it matches the mockup's structure. The components later cards use (Dialog, Checkbox, Segmented, ChipGrid, SelectionBar) come only from here.
- **Why:** the 2026-10-05 designs add a dialog, segmented controls, chips, drawn checkboxes and a selection bar. Built separately in five cards, they would drift in height, radius and state color, the way today's `mode_button`, `IconButton`, `DrawnIconButton` and ad-hoc `button_style` calls already have.
- **Tokens:**
  - **Control heights:** 24 (compact rows and chips), 28 (default) and 32 (primary actions).
  - **Radii:** 4 (controls), 12 (chips), 6 (bars and inspector groups) and 8 (menus and dialogs).
  - **Gaps:** 4, 8 and 16.
  - **Font sizes:** 12, 13, 15 and a 28–30 display size.
  - **Elevation (shadows):** three levels. 0 is flat (inspector groups and bars). 1 is menus, context menus and tooltips: an 8-step soft shadow offset 4 px down (today's `menu_panel`). 2 is dialogs and floating tools: 12 steps offset 6 px down, slightly darker. One function, `chrome::paint_surface(context, bounds, elevation)`, draws every level.
  - **List groups:** a group's header actions end flush with the row-highlight edge (8 px inset), and the header title starts at the row-highlight edge too (user, 2026-10-05: its left margin matches the buttons' right margin; row text keeps its 8 px inset inside the highlight). Headers and rows share both edges, as in [bookmarks-sections.svg](../mockups/bookmarks-sections.svg).
  - **State colors:** the lime `accent` means a mode or toggle is on (tools, W/F/C). Blue `selected` means the chosen value, the selection, or the primary action. Coral is destructive or a conflict. Disabled is the surface fill with faint text, and its tooltip gives the reason.
- **Read first:** `src/ui/nuklear/chrome/chrome.h` (`IconButton`, `DrawnIconButton`, `mode_button`, `button_style`, `menu_panel`), `src/ui/nuklear/render/theme.h`, `src/ui/nuklear/chrome/context_menu.h`, [mockups](../mockups/README.md).
- **Files owned:** new `src/ui/nuklear/chrome/ui_metrics.h`, `src/ui/nuklear/chrome/chrome.h`, new `src/ui/nuklear/chrome/components.cpp`, new `src/ui/nuklear/chrome/ui_gallery.cpp`, new `src/ui/nuklear/chrome/ui_gallery.h`, `src/ui/nuklear/app/frontend.cpp` (gallery entry point only), `CMakeLists.txt`, `tests/CMakeLists.txt`, new `tests/ui/components_tests.cpp`, this card.
- **Steps:**
  1. Write `ui_metrics.h` with the tokens.
  2. Add `Button` (primary, secondary, ghost and destructive), `Checkbox` (on, off and mixed), `Segmented`, `ChipGrid` (fixed columns, so rows align), `SelectionBar` and `Surface` (menu and dialog), each with hover, active, focus and disabled states, keyboard support where it applies (Segmented takes Left/Right), and tooltips.
  3. Re-express `IconButton`, `DrawnIconButton` and `mode_button` on the tokens without changing their call sites.
  4. Generalize `chrome::menu_panel` into `paint_surface`:
     - make the window's own background transparent, as `menu_surface_begin` does;
     - widen the scissor around the bounds by the elevation's reach, clamped to the **render target** rather than the parent window (backends reject scissors outside the target);
     - draw the shadow steps, then the rounded fill and stroke, and restore the window's clip.

     Top-level windows (dialogs, Tap timing, toasts) can then cast shadows over the workspace, because their command buffers render above lower windows. Popups keep their parent clamp only where Nuklear requires it. Record on this card whether nested popups need it.
  5. Build the gallery window and an Xvfb capture of it, including a level-2 dialog over the workspace and a level-1 menu near the window edge.
  6. Write unit tests for the hit areas, keyboard handling and disabled non-activation, plus a headless draw-command test: a level-2 surface emits shadow fills outside its window bounds, and every scissor stays inside the render target.
- **Invariants:** existing screens keep their behavior. Visual changes to existing widgets are limited to the token values, and smoke captures are compared before and after. Shadows never take input, because hit-testing stays on the window bounds.
- **Reject/failure behavior:** a disabled component never emits an action.
- **Verify:** `cmake --build build`; `ctest --test-dir build --output-on-failure -R 'components'`; `ctest --test-dir build -L event-harness`; gallery capture; `clang-tidy -p build src/ui/nuklear/chrome/components.cpp`.
- **Out of scope:** migrating whole screens. That is done in T-407, T-411, T-415 and T-419, and in later cleanup. Theming the stock Nuklear widgets with these tokens is [T-225](panels-menus.md#t-225-theme-every-nuklear-widget-from-the-design-tokens), merged with this card on 2026-10-07.
- **Result:**
  - `ui_metrics.h` holds the tokens, `chrome::paint_surface` (levels 0-2) replaces `menu_panel`'s body (`menu_panel` now calls it at level 1 with its parent window as the clamp), and `chrome::surface_window_begin/end` give top-level windows a transparent fill plus the shadow.
  - `components.cpp` implements `Button`, `Checkbox`, `Segmented`, `ChipGrid` and `SelectionBar` once, from the tokens. Looks come from the pure functions `button_look` and `chip_look`. Segmented keeps keyboard focus in a caller-owned flag (a click takes it, a click elsewhere drops it) and Left/Right step the selection without wrapping.
  - `IconButton`, `DrawnIconButton` and `mode_button` already shared `button_style`; its literals now read the tokens, so call sites and colors are unchanged.
  - Gallery: `ui_gallery.cpp`, drawn instead of the workspace when `WORMEDIT_UI_GALLERY=1` (environment variable, not a `--ui-gallery` flag, to avoid touching `main.cpp`). `scripts/smoke-compose-virtual-x.sh <out.png> gallery` captures it.
  - Tests: `tests/ui/components_tests.cpp` (11 cases, `ctest -R components`): tokens, shadow clip, a level-2 surface emits at least 12 shadow fills outside its window and every scissor stays inside the render target (our scissors; Nuklear's own `nk_null_rect` reset is skipped), button, checkbox, segmented, chip and bar hit areas, disabled components never act, and the whole gallery draws inside the target. `clang-tidy` on `components.cpp` and `ui_gallery.cpp` is clean.
  - Supporting-file extensions (within the card's outcome): `tooltip::viewport()` getter (the render-target clamp for top-level surfaces), `scripts/smoke-compose-virtual-x.sh` gallery mode, and the `ui_gallery.cpp` entry in `CMakeLists.txt`.
  - Disabled/destructive/faint colors are constants in `ui_metrics.h` (`destructive`, `destructive_text`, `text_faint`) because the theme files do not carry them yet; T-270 should move them.
  - Nested popups: they keep the parent-window clamp (`menu_panel`); Nuklear clips popup content to the parent, so widening to the render target would not show the shadow anyway. Not verified visually.
- **Not done / unverified:** no Xvfb gallery capture and no before/after smoke comparison (this container has no Vulkan ICD or `xdotool`, and the SDL app is not built here). Buttons, chips and checkboxes have no keyboard focus because Nuklear has no widget focus; only Segmented takes keys. The chip row uses a fixed 4 px gap and the group that wraps it in the gallery may need its height tuned after the first capture.
