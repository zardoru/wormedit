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

> Hi! This is a refactoring pass on WormEdit, a rhythm-game chart editor in C++. The owner and I
> have been working through an architecture audit, and this pass comes out of a pattern we noticed
> along the way.
>
> Merging duplicate types into one was the right call, but some specialized code now receives far
> more than it needs. The clearest case is the Compose sounds panel. It takes the whole Compose
> view (300+ members), the whole Nuklear compose state and the action window, yet it uses about
> 35 sound fields and its own sub-state. That makes it hard to see what the panel depends on. It
> also means almost any Compose edit recompiles it, and it can't be tested without a large fixture.
> The owner's view: each function should work over the narrowest domain that still expresses its
> job. That means the most specific type, the smallest slice of state, and the lowest layer whose
> vocabulary it needs. A component's domain is itself; the sounds panel should hold sounds-panel
> state. The rule is "Narrowest domain" in
> `docs/chart-editor-plan/decisions/code-style.md`, and the rest of this file gives the
> background, a worked target and the starting points we already know about.
>
> Please read `AGENTS.md`, `docs/architecture.md` and the code-style docs first. They hold the
> house conventions (naming, contexts, the frontend boundary) and the build, gate and ratchet
> mechanics. Read them as the reasoning behind how this codebase is shaped, not as a checklist.
>
> **What I'd like from you first** is a survey across `src/`: where do functions or headers take a
> wider domain than they use? The forms we know about are:
> - **Types:** a container or display text where an ID, a span or a parsed type would do.
> - **State:** a root view or bundle where a slice would do.
> - **Placement:** domain logic sitting in a UI or sys layer above its concept.
> - **Compile scope:** headers that pull in a root type for one slice, and includes that point
>   upward.
>
> You will likely find forms we haven't named. Use your judgment about what is worth changing. The
> point is clearer ownership and smaller rebuilds, not uniformity. Some things legitimately cross
> components: activating or focusing a component from elsewhere, modal input occlusion, the edit
> stamp, notifications. Those should stay as named narrow seams rather than be narrowed away.
> Fan-in numbers help with ranking: count the `*.o.d` files under `build/` that list a header, and
> look at how often it changes in git.
>
> Please bring back a ranked inventory and a proposed split into lanes that don't share files.
> Then check in with the coordinator before changing code, because the owner will want to weigh
> in on the larger items.
>
> **When lanes start**, the usual constraints apply:
> - Behaviour and saved formats stay as they are.
> - The complexity, header-fan-out and test-file-size ratchets stay green. Lower baselines when
>   numbers drop; never raise them.
> - `scripts/gate.sh` decides when a lane is done.
>
> Moving logic down to its concept is a good moment to give it a small unit test that needs no app
> fixture. Report the before and after fan-in of whatever you narrowed. If something resists
> narrowing for a good reason, say so; that is a useful finding too.
>
> Thanks, and enjoy it. There's a lot of clarity to gain here.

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

## Survey

The 2026-12-05 survey inventory, lanes and owner questions: [domain-narrowing-inventory.md](domain-narrowing-inventory.md).
