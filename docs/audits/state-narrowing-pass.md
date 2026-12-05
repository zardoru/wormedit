# Brief: program-wide state narrowing pass

Written 2026-12-05 for a fresh agent or a set of lanes. The rule is
[Narrow inputs](../chart-editor-plan/decisions/code-style.md#narrow-inputs-owner-2026-12-05) in
the code-style doc, checklist item 19. This brief turns that rule into a whole-program pass.

## Why

The audit rounds merged identical types into one, which was right. One example is
`ComposePanelContext` in `src/ui/nuklear/compose/compose_resources.h`, which replaced the private
`SoundsPanel` and `ResourcePanel` structs. That bundle holds `nk_context*`, the whole
`compose_view_t`, the action window and the whole Nuklear compose state, and about 70
specialized helpers in `compose_sounds_panel.cpp` take all of it. The cost:

- **Readers can't see what a helper touches.** A function that reads one list and writes one flag
  takes the whole bundle.
- **Many files recompile for unrelated edits.** `src/ui/frontend/compose.h` is 1,666 lines (one
  view struct with over 300 members). Measured from the app's dependency files on 2026-12-05, 96 of
  the app's 155 translation units include it, `application_command_state.h` reaches 52 and
  `document.h` reaches 130. An edit to one Compose sub-view rebuilds everything that sees the root.
- **Dependencies point upward.** The sounds panel now includes `ui/nuklear/app/frontend_compose_input.h`
  for one occlusion query.

## Prompt

> You are running a whole-program narrowing pass on WormEdit. Read `AGENTS.md`,
> `docs/architecture.md`, `docs/chart-editor-plan/decisions/code-style.md` (especially "Narrow
> inputs" and "Functions and parameters") and `code-style-frontend.md`.
>
> **Goal:** every specialized function and header receives, and includes, only the state it uses.
> Bundles stay at the routing level (frame driver, panel dispatchers, command runners). Leaves take
> a `const` slice to read and a separate slice to write. Behaviour and saved formats do not change.
>
> **Step 1, inventory (read-only, then STOP for review).** Find wide inputs across `src/ui/`,
> `src/sys/` and `src/core/`:
> - Functions that take a bundle or root type (`*Context`, `*_context_t`, `compose_view_t`,
>   `worm_ui_nuklear_compose_state_t`, `application_command_state_t`, the `implementation_t`
>   members, deep `context.environment.x.y` chains) and use a small part of it. For each, record
>   which fields it reads and which it writes.
> - Headers of specialized components that include a root view, state or model header when they
>   need one slice (`tests/scripts/check_header_fanout.py --top 40` lists the heaviest headers).
> - Reverse fan-in: how many translation units include each root header (count the `*.o.d` files
>   under `build/` that list it). Rank by fan-in times how often the header changes
>   (`git log --since=3.months --format= --name-only | sort | uniq -c`).
> - Leaves that include a layer above them (Compose or chrome code including `ui/nuklear/app/`,
>   core including sys, and so on).
>
> Deliver a ranked table: site; what it takes; what it uses; the proposed slice type and the header
> it lives in; the expected drop in fan-in or fan-out; size (S/M/L). Then propose lanes whose file
> ownership doesn't overlap. Stop there until the coordinator approves.
>
> **Step 2, per lane.**
> - Create slice types as grouped members of the owning view or state, reset with `= {}`. Each
>   group gets its own header so leaves can include just that. Take the audit's
>   "`compose_view_t` grouped sub-structs" item here.
> - Change the leaf signatures to take those slices: a `const` read slice, plus a write slice or
>   action output. The dispatcher builds the slices once and passes them down. Don't unpack them
>   into loose scalars.
> - Move queries that leaves need down a layer, so includes only point down.
> - Keep `ComposePanelContext`-style bundles only where code really routes work to several
>   components, and move them into a panel-internal header.
>
> **Rules:**
> - Pure refactor: no behaviour change; tests only where a seam moves.
> - Keep the complexity, header-fan-out and test-file-size ratchets green. Lower the fan-out
>   baseline with `--update` after each drop; never raise a number.
> - Use `scripts/gate.sh` to finish, with the job count from `AGENTS.md`.
> - Report the before and after fan-in of the root headers you narrowed.

## Known starting points

- **The Compose sounds and resources panels.** `ComposePanelContext` (four pointers) goes to about
  70 helpers. Several already take only `const compose_view_t&`. Also move the occlusion query
  that panels include from `ui/nuklear/app/`.
- **`compose_view_t`** (`src/ui/frontend/compose.h`): over 300 members that are reset field by
  field. Split it into grouped sub-views, one header per group.
- **`worm_ui_nuklear_compose_state_t`**: one state object every Compose panel mutates.
- **`application_command_state_t`** and its `services` callbacks: command handlers that need one
  service, or the transport interface, take the whole application state.
- **The `sys/compose/input/` handlers**: `context.environment.commands....` chains reach through
  the whole environment.

## Done when

- Every specialized leaf in the inventory takes slices, or the inventory says why it can't.
- The fan-in of `compose.h` and the other ranked root headers has dropped, measured the same way.
- No leaf includes a layer above it, and the checklist item 19 review finds nothing new.
