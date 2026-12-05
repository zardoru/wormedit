# Brief: program-wide domain narrowing pass

Written 2026-12-05 for a fresh agent or a set of lanes. The rule is
[Narrowest domain](../chart-editor-plan/decisions/code-style.md#narrowest-domain-owner-2026-12-05)
in the code-style doc, checklist item 19. This brief turns that rule into a whole-program pass.

## Why

The audit rounds merged identical types into one, which was right. One example is
`ComposePanelContext` in `src/ui/nuklear/compose/compose_resources.h`, which replaced the private
`SoundsPanel` and `ResourcePanel` structs. That bundle holds `nk_context*`, the whole
`compose_view_t`, the action window and the whole Nuklear compose state, and about 70
specialized helpers in `compose_sounds_panel.cpp` take all of it. The same problem shows up in
three forms across the program:

- **Wide types.** A function takes a document, view or display string when it needs one ID, one
  object or one parsed value. Round 3 fixed one case: BMS slots had been written as text and
  parsed again in four places until `bms_slot_t` replaced the text.
- **Wide state.**
  - A helper that reads one list and writes one flag takes a whole bundle.
  - `src/ui/frontend/compose.h` is 1,666 lines: one view struct with over 300 members.
  - Fan-in measured from the app's dependency files on 2026-12-05: of the app's 155 translation
    units, 96 include `compose.h`, 52 include `application_command_state.h` and 130 include
    `document.h`. An edit to one Compose sub-view rebuilds everything that sees the root.
- **Logic in the wrong layer.** Domain rules are written inside the panel or handler that first
  needed them. They can't be reused there, and testing them needs a UI fixture. Includes point
  upward: the sounds panel now includes `ui/nuklear/app/frontend_compose_input.h` for one
  occlusion query.

## Prompt

> You are running a whole-program domain narrowing pass on WormEdit. Read `AGENTS.md`,
> `docs/architecture.md`, `docs/chart-editor-plan/decisions/code-style.md` (especially
> "Narrowest domain", "Types" and "Functions and parameters") and `code-style-frontend.md`.
>
> **Goal:** every function works over the narrowest domain that still expresses its job:
> - the most specific type (an ID, an element span, or a parsed domain type, not a container or
>   raw text);
> - the smallest slice of state (a `const` slice to read, a separate slice to write);
> - the lowest layer whose vocabulary it needs.
>
> Bundles stay where work is routed: the frame driver, panel dispatchers and command runners.
> Legitimate cross-cutting concerns (activating or focusing a component from elsewhere, modal
> input occlusion, the edit stamp, notifications) stay, but each one crosses as a named narrow type
> or interface, never as the whole enclosing state. Behaviour and saved formats do not change.
>
> **Step 1, inventory (read-only, then STOP for review).** Survey `src/core/`, `src/formats/`,
> `src/sys/` and `src/ui/` for:
> - **Wide types.** Functions that take a document, chart, history or view but read one value or
>   one object. Raw `int`, `std::size_t`, `std::string` or bool pairs where a domain type exists or
>   should exist. Display text that is parsed again further in.
> - **Wide state.** Functions that take a bundle or root type and use a small part of it:
>   - `*Context` and `*_context_t` bundles;
>   - `compose_view_t`, `worm_ui_nuklear_compose_state_t` and `application_command_state_t`;
>   - the `implementation_t` members;
>   - deep `context.environment.x.y` chains.
>
>   Record which fields each one reads and which it writes.
> - **Misplaced logic.** Pure computations over domain concepts that live in a Nuklear panel, a
>   sys handler or `application.cpp` instead of beside their concept in core.
> - **Wide compile domains.** Headers of specialized components that include a root view, state
>   or model header for one slice (`tests/scripts/check_header_fanout.py --top 40`). Count each
>   root header's fan-in from the `*.o.d` files under `build/`, and rank it by fan-in times how
>   often the header changes (`git log --since=3.months --format= --name-only | sort | uniq -c`).
> - **Upward includes.** Compose or chrome code including `ui/nuklear/app/`, core including sys,
>   and so on.
>
> Deliver a ranked table with these columns:
> - the site and its form (type, state, placement or compile);
> - what it takes now and what it actually uses;
> - the proposed narrow type or slice, and the layer and header it would live in;
> - the expected gain (fan-in drop, a test it lets you write without a fixture, or copies removed);
> - size (S/M/L).
>
> Then propose lanes whose file ownership doesn't overlap, and stop there until the coordinator
> approves.
>
> **Step 2, per lane.**
> - **Types.** Change signatures to take the ID, element span or domain type, and have callers
>   resolve or parse once at the edge (`T::from`). Add the domain type where it is missing,
>   following the naming table.
> - **State.**
>   - Create slice types as grouped members of the owning view or state, reset with `= {}`, each
>     in its own header. Take the audit's "`compose_view_t` grouped sub-structs" item here.
>   - Leaves take a `const` read slice plus a write slice or action output.
>   - Dispatchers build the slices once and pass them down. Don't unpack them into loose scalars.
>   - Keep `ComposePanelContext`-style bundles only where code really routes work, and move them
>     into a panel-internal header.
> - **Placement.**
>   - Move pure domain logic down beside its concept, with a unit test that needs no app or UI
>     fixture.
>   - Move queries that leaves need down a layer, so every include points down.
>
> **Rules:**
> - Pure refactor: no behaviour change. Add tests where logic moves down or a seam changes.
> - Keep the complexity, header-fan-out and test-file-size ratchets green. Lower the fan-out
>   baseline with `--update` after each drop; never raise a number.
> - Finish with `scripts/gate.sh`, using the job count from `AGENTS.md`.
> - Report the fan-in of the root headers you narrowed before and after, and list the logic you
>   moved down along with its new tests.

## Worked target: the sounds panel

`compose_sounds_panel.cpp` should hold only sounds-panel state. Here is what it touches today,
counted 2026-12-05:

| Source | What the panel uses |
|---|---|
| `compose_view_t` (300+ members) | About 35 sound fields: `keysounds`, `keysound_*` rows and filters, `sound_slots`, `sound_slot_*`, `compose_sound_groups`, the group-review fields. A stamp: `project_id`, `chart_id`, `document_revision`. Four Compose-wide flags: `timing_focus`, `note_paint_mode_active`, `bmson_tools_available`, `sound_slots_mode`. |
| `worm_ui_nuklear_compose_state_t` | Its own state: `keysound_catalog`, `keysound_filters`, `keysound_slots`, `sounds_dock`. Shared pieces: `dock_layout`, `pointer_capture`, `resource_picker`, `input_queue`, `bmson_input`. |
| `compose_ui_window_t` | `compose`, `sound_import`, `stamp`, `input`. |

Target:
- **Its own types.** It receives a `compose_sounds_view_t` (the sound fields, plus the stamp as
  its own type) and a `compose_sounds_state_t` (catalog, filters, slots, dock), and writes a
  sounds action.
- **Shared needs as small explicit types.** The four Compose-wide flags become fields that Sys
  projects into `compose_sounds_view_t`, such as "input available" or "BMSON tools", because the
  panel only needs the answer. Pointer capture, the dock layout, the resource picker and the input
  queue each become a small parameter or interface.
- **Rules moved down.** Slot-numbering and filter rules that don't need Nuklear move beside
  `bms_slot_t` or into the sounds view's own queries.
- **Header.** `compose_sounds_panel.h` includes only those types.

Legitimate cross-cutting concerns stay, as named narrow seams: something elsewhere activating or
focusing the panel (for example revealing a slot after a free-slot search), a modal occluding
input, the edit stamp. List each one in the inventory. Don't narrow them away.

Done for this panel when editing an unrelated `compose_view_t` member no longer recompiles it.

## Known starting points

- **The Compose sounds and resources panels.** `ComposePanelContext` (four pointers) goes to about
  70 helpers. Several already take only `const compose_view_t&`. Slot-numbering and filtering
  rules inside the panel probably belong beside `bms_slot_t`. Move the occlusion query out of
  `ui/nuklear/app/`.
- **`compose_view_t`** (`src/ui/frontend/compose.h`): over 300 members that are reset field by
  field. Split it into grouped sub-views, one header per group.
- **`worm_ui_nuklear_compose_state_t`**: one state object that every Compose panel mutates.
- **`application_command_state_t`** and its `services` callbacks: command handlers that need one
  service, or only the transport interface, take the whole application state.
- **The `sys/compose/input/` handlers**: `context.environment.commands....` chains reach through
  the whole environment.
- **Functions that take `document_history_t&` or `song_document_t&`** to read one chart, one ID or
  one setting.

## Done when

- Every inventory item takes its narrow type or slice and sits in its proper layer, or the
  inventory says why it can't.
- The fan-in of `compose.h` and the other ranked root headers has dropped, measured the same way.
- No leaf includes a layer above it, and the checklist item 19 review finds nothing new.
