# Code style and structure rules

[Back to technical decisions](../decisions.md). Owner-approved 2026-10-12/13 during the
[state ownership audit](../../audits/state-ownership-2026-10-12.md). The codebase is large enough
that free functions spread across headers, copied helpers and implicit ownership became the main
cost of reading it. These rules keep it navigable. Use them when writing code **and** as the
review checklist. Items marked *(T-6xx)* describe the shape that card is putting in place; follow
it in new code even before the card lands.

## Ownership and lifetimes

- **One owner per concept.** A concept's state, settings and operations live in one type (for
  example `metronome_t`, `project_audio_sources_t`, `bookmark_navigation_t`), not in loose locals,
  `std::function` services and long parameter lists. *(T-614, T-615, T-619)*
- **Application state has an owner.** `application_t` holds subsystems declared in dependency
  order; `main()` only constructs, runs and shuts down. Never add a reference mirror struct
  (`*_ref` members pointing back at locals). *(T-603, T-605)*
- **Group fields by lifetime** (app, session preference, project, chart, gesture, frame, cache), so
  a reset is `group = {}`. Never write "fresh object, copy the survivors back" resets or slice a
  base class to keep fields.
- **Shutdown order is explicit and RAII.** An idempotent `shutdown()` that the destructor also
  calls; workers are joined before platform teardown.
- **Stored callbacks capture `this` or one subsystem** and call named member functions; never
  capture locals by reference in a callback that outlives the statement.

## Types

- **Construction and basic queries live on the type.** Aggregates stay mostly public, built with
  designated initializers. A type with a single way to build it gets a static `T::from(...)` or
  `T::with_defaults()`, returning `std::optional<T>` or a result when it can fail. Never add a
  user-declared constructor to an aggregate. Classes with private invariants: a public constructor
  when construction cannot fail; a static `T::from` returning a result over a private constructor
  only when it can fail (core code does not throw). A class never needs a `from` that always succeeds.
  Types with many factories (lane profiles) belong in a catalog instead.
- **Name what a tuple means (owner, 2026-12-08).** The test: if knowing what each member
  means takes more than a quick read of the surrounding lines, the tuple is too vague. Use a
  named aggregate with `operator== = default` instead of a
  `std::tuple` or `std::pair`. This applies to cache keys, records, source bindings, return
  values, container elements and parameters. Examples: `pair<string, string>` labels,
  `pair<double, double>` points, and a key reached through `std::get<N>`. A tuple that outlives
  one expression, crosses a function boundary, or has more than three members almost always
  needs a name.
  - A key looked up without copying gets a borrowed query type with `==`, `assign` and
    `Key::from`, like `compose_recipe_rows_key_t`.
  - A field group that recurs across keys, such as document, stamp and session, gets one named
    type.
  - Read members by name, never with `std::get<N>`.
  - Still fine: short tuples whose meaning is clear where they are used, ideally under an alias
    that says what they map; `std::tie` for comparisons; structured bindings that name each
    member; and type lists that only parameterize a concept, such as `staged_proposal`.
- **Prove invariants by construction (owner, 2026-12-08).** When a fact must hold for code to be
  correct, make a type that cannot exist unless the fact holds. For example, a checked subrange
  can only be built when `p >= src` and `p + size <= src + src_size`. Check the fact once, in
  `T::from` or a constructor with private members, and pass the type inward. Code that receives
  the type does not re-check the fact; an `assert` is the most it adds. A proof lasts only as long
  as its source stays unchanged. Hold the proven value by value, or borrow it for a scope in
  which the source cannot change, such as one transaction stage. A revision stamp does not prove
  that a reference survives an in-transaction change or a projection switch.
- **Name the members you set (owner, 2026-10-17).** Build aggregates with designated initializers
  and leave the rest to their default member initializers (`{.diagnostics = d}`); the build does not
  warn about the omitted members. A positional brace list (`{a, b}`) must set every member; warnings
  are errors on our targets (`cmake/warnings.cmake`, T-669). Compiler-specific details are in
  [Building](../../building.md#compiler-requirements).
- **Members with rules are private.** When reaching a member has a rule (created lazily, finished once,
  resets something), the type is a class: the storage is private with a trailing `_` (`document_`) and
  the accessor that enforces the rule takes the plain name (`document()`), so code outside the type
  cannot reach past it.
- **Queries are members:** `measure_index_t::row_of`, `timing_index_t::seconds_at`,
  `chart_document_t::find_note`, `lane_definition_t::is_editable`. Find-or-add accessors are
  `owner.<x>_for(key)` members on the container's owner. *(T-617, T-623, T-626)*
- **Value types declare `operator==` (defaulted).** Never compare their fields by hand in callers.
- **One vocabulary per set of values.** Don't keep parallel enums or structs that code translates
  between; map them exhaustively (no `default:`) or `static_assert` the correspondence.
- Methods on structs are welcome when they express behaviour local to that data; free functions
  are for operations spanning several types, catalogs and commands.

## Functions and parameters

- If a function takes several objects that one owner already groups, take the owner (or one
  subsystem) instead. Seven or more parameters is a review flag.
- No `auto&` parameters or `template <typename Context>` used to avoid naming state types.
- Contexts are small stack bundles of references, built once per dispatch or frame and passed by
  reference. Never unpack a context into loose arguments only to rebuild a smaller one.
- Keep each function at cognitive complexity 25 or below by extracting named functions or members,
  not by moving branches into lambdas or `std::function` (see `AGENTS.md`).

## Narrowest domain (owner, 2026-12-05)

Every function works over the narrowest domain that still expresses its job: the most specific
type, the smallest slice of state, and the lowest layer whose vocabulary it needs. Merging
identical types into one is right, but it is no reason to widen what anything receives.

**Types: take the value, not where it lives.**
- If a function needs an ID, it takes the ID. If it needs one resolved object, the caller
  resolves the object and passes it. If it needs a list, it takes a `std::span` of the elements.
  It does not take the document, chart or view that holds them.
- Use a parameter type whose values are all meaningful: an `enum class`, a strong ID, `rational_t`,
  `snap_grid_t`, `bms_slot_t` or an optional. Avoid raw integers, strings or bool pairs that
  callers must keep valid by convention. Parse once at the edge (`T::from`) and pass the parsed
  type inward. Never pass display text inward and parse it again.
- Return the narrow fact the function computes (a value or an outcome type), rather than writing
  into a bundle the caller hands it.

**State: bundle where work is routed, slice at the leaf.**
- A context belongs to the code that routes work to several components: the frame driver, a
  panel dispatcher, a command runner. A specialized component (a panel section, a row renderer, a
  validator, one input handler) takes only the slice it uses, such as
  `const compose_sounds_view_t&` plus `compose_sounds_state_t&`. It does not take the root
  `compose_view_t`, the whole Nuklear compose state and the action window together.
- Keep reads and writes in separate parameters. What a function only reads is a `const`
  parameter of its own; what it mutates, and the action it emits, are other parameters.
- Giving a component its slice is not unpacking a context. The rule under "Functions and
  parameters" forbids tearing a bundle into loose scalars only to rebuild the same bundle further
  down. Use the owner when a function uses several of its parts, and only the part when it uses
  one. Narrow the input when a function touches under about half of a bundle.

- **A component's domain is itself.** The sounds panel's inputs are sounds-panel types: a
  `compose_sounds_view_t` holding the sound rows, slots, groups and filters it shows; a
  `compose_sounds_state_t` holding its catalog, filter, slot and dock state; and a sounds action it
  fills in. It should not be able to tell that it is rendered inside Compose. When it needs
  something shared, such as the edit stamp, pointer capture or the dock layout, it gets that as its
  own small type, never through the enclosing Compose view or state.
- **Except for real cross-cutting concerns.** Apply the rule where it fits. Some concerns
  legitimately cross components: another part of the app activating or focusing a component, a
  modal taking over input, the shared edit stamp, notifications. Those may reach in, but each one
  crosses as a named, narrow type or interface (for example `activate_sounds_panel(slot)` or an
  `input_available` flag). A cross-cutting concern is never a reason to pass the whole enclosing
  state.

**Placement: the lowest layer whose vocabulary the logic needs.**
- Pure logic about a domain concept lives with that concept, not where it was first needed. A
  rule about sound slots belongs beside `bms_slot_t` in core, and the Nuklear panel calls it. A
  query a Compose panel needs moves down out of `ui/nuklear/app/`, and the upper layer supplies
  its answer.
- Dependencies point down. A leaf never includes a layer above it.
- Compile against the narrow domain as well. A component's header includes only the headers for
  its types and slices, never the root view, root state or model header. Each slice is its own
  type in its own header, so an unrelated edit to the root doesn't recompile the component. If a
  slice doesn't exist yet, make it a grouped member of the owning type (reset with `= {}`)
  instead of passing the root.

**Box a churning slice (owner, 2026-12-06).** A slice held by value in a widely included root
(`compose_view_t`, the Nuklear Compose state) recompiles every includer of the root whenever one of
its fields changes. When a slice's fields change often, hold it as `indirect_t<slice_t>`
(`wormedit/core/indirect.h`, which mirrors C++26 `std::indirect`) so the root's header only
forward-declares it.
- The root declares its constructor, destructor, copy, move and `==` in the header and defaults
  them in its `.cpp`, which includes the slice's header. The root then loses designated
  initializers; tests set fields after construction.
- Only the slice's owners include the slice's header and reach `root.slice->field`. Everyone
  else crosses through the named seams above. `check_boxed_slice_users.py` checks direct
  includes against the slice's allowlist.
- A reference into a boxed slice does not survive move-assigning its root: the move hands over
  the other root's box, so `auto& form = *view.recipe_form;` dangles after `view = std::move(next)`.
  Fetch the slice again after the root is replaced. A plain member would have kept its address.
- Prefer `indirect_t` over `std::unique_ptr`: it copies the value, propagates `const`, compares
  values, and is never null.
- Box a slice because measured churn calls for it (the fan-in of the root times how often the
  slice's fields change), not for symmetry. A stable slice stays a plain member.

**Full types only where they're used (owner, 2026-12-10).** A header that names a type only by
reference, pointer, smart pointer, parameter or return type forward-declares it. The full header
goes in each `.cpp` (or test) that reaches its members or builds one. A shared header
includes the full type only when it needs it (a by-value member, an inline body that uses it) or
when most of its includers use the type anyway; below a majority, forward-declare and let those
few files include it themselves.
- Example: `compose_audition_requests.h` held the chart preview, the audio sources and both SDL outputs
  by reference but included all four headers. Through `compose_view.h` and
  `application_command_state.h`, `chart_preview_state.h` reached 119 `.cpp` files while 15 used it,
  so a one-line change there rebuilt most of Compose.
- Group the forward declarations per namespace at the top of the header, as
  `sys/app/application_transport.h` does.
- After moving includes, run `tests/scripts/check_header_fanout.py --update` to lower the
  baseline.

**Test:** if you can't unit-test a function without building a document, the application state or
a frontend fixture it barely uses, its domain is too wide.

Brief for a program-wide pass: [domain-narrowing-pass.md](../../audits/domain-narrowing-pass.md).

## Naming

| Form | Meaning |
|---|---|
| `make_` / `T::from` | builds a new value, no side effects |
| `build_` | computes a derived index or cache from existing data |
| `<x>_view_t::from` | a read-only view of the document for the frontend, when the view is its own C++ type (never `project_`, which means the song project) |
| `view.refill(…)` | refills a view kept across frames in place (`clear()`, then push), keeping its containers' capacity; the per-frame form of a frontend view, never `from` plus assignment (owner, 2026-10-20; see [the frontend rules](code-style-frontend.md)) |
| `build_<x>_view` | computes a derived projection into an existing C++ view or builds a plain container (`std::vector`, `std::array`); construction and queries belonging to a view type use its members |
| `create_` / `open_` | has side effects (files, sessions, OS resources) |
| `plan_` / `prepare_` | computes a proposal; changes nothing |
| `validate_` | checks and returns diagnostics; changes nothing |
| `apply_` | an undoable command, run through the document command transaction |
| `propose_`/`begin_` → `revise_` → `apply_`/`cancel_` | the lifecycle of a staged proposal |
| `is_` / `has_` / `can_` | yes/no checks (comparators keep `*_less`, `*_equal`) |
| `scope.x()` | inside a scoped owner (a transaction, a staged editor), the unqualified accessor is that scope's own object: `transaction.document()` is the document of the transaction. Only the exception is qualified (`source_chart(id)` for the committed version) |
| `owner.<x>_for(key)` | find-or-add accessor |

- Names must not lie: `folded_name` must fold; `fold` is reserved for real Unicode case folding
  (ASCII-only lowercasing is `ascii_lowercase`).
- One concept, one name across layers (a "Keysound" is "Keysound" everywhere; one tab table owns
  its labels).

## Commands, revisions and results

- **A chart edit is only its data change** (owner, 2026-10-15): the [edit pipeline](../../architecture.md)
  is the one model to learn. Two paths come in, direct commands and gesture dispatch, and one
  transaction changes the document. Adding a chart edit means writing its validation, the data it
  changes and its effect, plus one route entry or gesture kind. The stamp, copy, ready/no-op checks,
  commit, Undo record, stale message, exclusivity and result construction belong to the shared
  runners, which keep every one of these safeguards. The goal is that the right way is also the
  least work, not a restriction; when an edit needs a safeguard the runner lacks, add it to the
  runner so every edit gets it. Keep `docs/architecture.md` true
  when a runner changes. No scripting layer or reified command objects: undo is snapshots.
- **Document commands run through `document_command_transaction_t`:** build it with
  a constructor, reject through it, copy the document lazily and only once, commit through it.
  Never hand-write the stamp/copy/commit sequence. Staged edits are orchestration around it.
  Three reads, three guarantees: `document()` is the working copy (the first call copies the
  committed document, once); `current_document()` reads what the transaction sees now (the working
  copy if one exists, otherwise the committed document) without copying, for validation, ID
  allocation and stale checks; `source_document()`/`source_chart(id)` are always the committed
  version. Read with `current_document()` unless you are about to change something.
  Compose edits through `transaction.stage`: the runner supplies the working chart/document,
  nested stages share its copy, and only the outer boundary publishes. Never combine edits by
  invoking committing commands on a scratch history and adopting its document. The
  [execution audit](../../audits/edit-execution.md) records remaining legacy sites;
  `architecture.edit_execution` freezes their per-file footprint across first-party code.
- **Check a revision once, at the boundary.** Each entry point (and each item of an input batch)
  checks the action's stamp once; handlers below it don't. Synchronous core calls take no stamp.
  State captured earlier (gestures, previews, proposals, async results) carries a
  `document_stamp_t`/`chart_stamp_t` and is checked when used. Stale messages come from one helper.
  *(T-609, T-610)*
- **sys handlers return an outcome** (`compose_action_outcome_t`); one finisher rebinds and
  publishes feedback. No local outcome structs or per-file feedback helpers. *(T-618)*
- **Expected failures are values:** `result_t<T, E>` (an alias of `std::expected` under C++23) and
  `diagnosed_t<T>` for results that carry warnings. One success rule per type, no per-file
  `fail()`/`reject()`/`rejected()` builders, and no new bespoke `operator bool`. *(T-620)*
- **Outcome aliases name shared contracts or complex types.** Keep an alias when several
  signatures share it or it makes a hard-to-read type clearer. Spell a simple type used by one
  operation directly in its signature. An effect returned on both success and failure carries
  its status and partial work directly; do not wrap it in `result_t<T, T>`. *(T-633)*

- **Background work runs through one async shell** (owner, 2026-10-15): every job that leaves
  the UI thread is an `async_job_t` instance over the shared `task_scheduler_t`, with one
  `request` (a new request supersedes and cancels older generations), `poll`, `wait`, `cancel`,
  in-flight bound, generation and captured identity/stamp. An owner supplies only its request
  type, its work function and its payload; it never re-implements generations, in-flight lists or
  poll/wait plumbing. Real-time threads (audio callback, preview refill) are not jobs. *(T-635)*

## Shared helpers, facts and policies

- **Look for the home before writing a helper:** `text_util.h` (UTF-8, trim, ASCII case,
  bounded text), `rational.h` (conversions, `nearest_row`), `checked_math.h`,
  `timing_arithmetic.h`, `numeric_text.h` (`parse_integer`, `parse_exact_decimal`), the BMS
  base-36 helpers, and type members. A copy under a new name is still a copy.
- **Edge cases are named policies, not silent variants:** zero denominators, row clamping and
  chart-end behaviour take an explicit policy argument (`chart_end_policy_t`, clamp policy) instead
  of slightly different copies.
- **One table per fact.** Lists of values and labels live in one core catalog with stable ids.
  The UI receives labels through the view; actions carry ids, never list positions across the
  frontend boundary; `static_assert` enum counts against tables. Constants (object limits, default snap set)
  are defined once.
- **One snap owner (owner, 2026-10-20).** Every rounding onto the edit grid goes through
  `snap.h` with a `snap_grid_t` (denominator and Quantize's standard/authored space). Callers get
  the grid from `edit_snap_grid` (edits) or `active_snap_grid` (drawn lines, cursor steps); they
  do not check divisibility, compute `divisions / denominator` steps, or wrap the snap functions.
  Exact edits pass a zero denominator to the `_or_exact` helpers.
- **Pointer edits leave the cursor alone (owner, 2026-12-03).** Keyboard edits work at the
  cursor/playhead and may move it; mouse edits (clicks, holds, drags, paints) change notes without
  moving it, so stopped playback still starts where the cursor was. Each editor action handler
  declares `edit_cursor` beside `virtual_cursor`; dispatch puts it on `editor_edit_context_t`, and
  `commit_editor_edit` turns the effect's cursor into a `kept_editor_cursor_t` for
  `edit_cursor_policy_t::kept`: the cursor keeps its canvas row (through bar-line moves and
  measures authored over a virtual row) and adopts the edit's lane only where it is active there.
  Gesture code that moves the cursor mid-gesture checks the same policy; Compose input does not
  move or restore the cursor around pointer edits.
- **Use the dependency instead of hand-rolling:** FFmpeg, miniaudio, iconv, nlohmann::json,
  stb_image and SDL3 already cover their formats and utilities. A new hand-written binary or
  file-format parser needs a stated reason in this file.
  - `midi_phrase.cpp` reads and writes Standard MIDI Files by hand: it needs only the notes and the
    first tempo, a tenth of a library. craigsapp/midifile, the candidate (2026-12-25), reserves
    memory by the sizes a file claims, misreads some lengths and reports errors on stderr.
  - `native_record_text.cpp` and `embedded_payload.cpp` match text against the one spelling our own
    writer produces and leave everything else to nlohmann::json. A project can hold millions of
    notes, BGM events or BMS items in a gigabyte of JSON, and a tree or lexer pass over them took
    most of every save and load. They must never accept text that the library would reject or read
    differently.
- **Every persisted change bumps the native schema (owner, 2026-10-26).** Adding, removing,
  renaming or reinterpreting a field written by `native_project.cpp` raises
  `current_document_schema_version` and adds a migration step, even when the field is optional.
  Builds refuse newer schemas, so an unbumped optional field would be silently dropped by an
  older build's next save instead of refused.

## Repetition and scaffolding (owner, 2026-10-15)

- **Rule of three, by shape:** before adding a type, handler, job or action, find its siblings by
  what they do, not by name. If yours would be the third with the same skeleton (guards, stamp
  checks, unwraps, lifecycle status, poll/wait plumbing, preamble), extract the shared runner,
  shell or trait first and write only the part that differs; if that is out of your scope, stop
  and report it. A reader should reach the work (how it works, what it proposes, when it is valid,
  the commit) without unwrapping ceremony.
- **Every scaffold has a removal owner:** a temporary adapter, forwarder or compatibility alias
  is allowed only with the card that deletes it, named in a comment beside it
  (`// Temporary: removed by T-NNN`). Unowned scaffolds are bugs.
- **Complexity is not a reason to fragment:** when a function exceeds the cognitive-complexity
  limit because of boilerplate, move the boilerplate into the shared owner instead of splitting
  the function into single-use fragments.
- **Ratchets:** `cmake/ceremony_ratchet.txt` lists known ceremony patterns with a maximum count;
  the `documentation.ceremony_ratchet` test fails when a count grows. Lower the maximum in the same
  commit that lowers a count; raising one needs the owner's approval. When an audit finds a new
  ceremony pattern, add a row.
- **A migration finishes in its card, or it ratchets** (owner, 2026-10-18). "Convert it when you
  touch it" is a judgment call that people resolve differently, so both forms live on and new code
  copies whichever is nearby. A migration whose sites can be counted converts every site in one
  card (or one ordered lane of cards), and that card adds a ratchet row whose maximum ends at the
  remaining legitimate count. A migration too large for that may go gradually only if a ratchet
  row can detect the old form: new code cannot add it, and the count only falls. A migration no
  regex can detect is not ready to be gradual; sharpen the old form's definition or schedule a
  closing card. The frontend boundary migration completed in
  [T-690–T-699](../tasks/frontend-cxx-views.md); its temporary rows are retired.

## The plain folder (owner, 2026-12-16)

A newcomer with little practical experience must be able to fix a bug or add an edit without asking
and without reading documentation first. `src/edits/` is where that happens.

- **It stays in basic C++:** functions, `if`, indexed `for`, enums and plain structs. The rule of
  three, `T::from` and trailing return types do not apply there. Do not turn its tables or repeated
  `if`s into templates, traits or lambdas; `tooling.plain-edits` fails when that happens.
- **Decisions go in, machinery stays out:** which notes may overlap, where a key moves and what a
  format allows belong there. Undo, stamps and gestures stay in `src/core`, which calls the rule.
- **Signpost from the machinery:** a core file that calls a plain rule says so in its first line,
  because that is where a search or a stack trace lands.
- **No silent failure:** each mistake ends with a message that says whether the setup or the change
  is at fault, and where to look. `tests/scripts/check_edits_tests.py` makes the mistakes and checks
  the answers; add a case when a newcomer finds a new one.

## Tests (owner, 2026-10-15)

- **Regression tests are the bar, not coverage (owner, 2026-12-08).** The editor is not
  safety-critical. Add a test that pins behavior a change could break, and a regression test
  for each bug fixed. Untested branches are not a defect by themselves, and coverage is not a
  target. The owner's daily use exercises features that no test or status note records.

- **Review test value in bounded checkpoints** (owner, 2026-10-18). Name the family/shared owner,
  baseline, reviewed scope, evidence and remaining work. Distinguish bodies reviewed from tests
  merely indexed or retained conservatively. Limit conclusions to the reviewed cases; passing
  counts or a sample's removal rate do not establish the value or nonredundancy of the whole suite.
- **Test a safeguard where it lives.** A shared runner's checks (exclusivity, stale, not-ready,
  no-op, single commit, routing, completion) are tested once, at the runner. An owner tests its
  domain behavior plus one wiring test that it goes through the runner; it does not re-test the
  runner's safeguards. *(T-644)*
- **Assert the contract.** Assert a diagnostic's code; assert its text only where the text is the
  contract. Rules about source shape belong in the ceremony ratchet, not in a test that scans files.
- **Size limits small.** Prove a bound at the smallest size that exercises it; anything over a
  second needs a reason in the test or the `slow` label.

## Frontend boundary

The rules for what may cross between core/`sys` and the UI frontend (view models, `refill`, IDs in
views, C++ boundary types) are in [Code style: frontend boundary](code-style-frontend.md). Read
them before touching `src/ui/` or any frontend view or action type.

## Files and folders

- Group files in folders by subsystem and keep the file-name prefix
  (`sys/compose/compose_input.cpp`), so file names stay unique for grep, editor tabs and
  `#include` lines. *(T-621)*
- Internal headers declare shared helpers once; a split must not leave copies in each `.cpp`.

## Working practice

- **Find copies by what they do** (bodies, field sets, call shapes), not only by name. The
  name-based sweeps missed `fail`/`rejected`/`fold_ascii`/`folded`.
- **Rename with AST-aware tools** (`clang-refactor local-rename`, clangd rename), then grep for
  leftovers in macros, comments and docs. Never use plain text search-and-replace for symbols.
- **Unifying drifted copies** goes to the most careful variant, with a regression test per
  behaviour difference, and records the change on the card.

## Review checklist (pattern catalog)

1. A helper copied under another name? 2. The same struct repeated per kind? 3. Parallel
vocabularies translated by hand? 4. A query that should be a member? 5. A local outcome or result
type, or a failure builder? 6. State with no owner? 7. A fact written in two places, or a list
position crossing the frontend boundary? 8. A context unpacked and rebuilt? 9. A name breaking the table above?
10. Hand-rolled code a dependency provides? 11. Background work with its own generation, in-flight or poll/wait plumbing instead of the async shell? 12. A third copy of a skeleton instead of a shared runner? 13. A scaffold without a removal card? 14. A ratchet count raised? 15. A core edit or command surrounded by lifecycle, stamp, transaction or result plumbing that a shared runner should own, or a change to a runner without updating `docs/architecture.md`? 16. A frontend-boundary violation (a `WormUi*` C struct, core types in a view, a per-frame `from` instead of `refill`; see [the frontend rules](code-style-frontend.md))? 17. A migration left half done with no ratchet row holding the old form's count? 18. Snap step or divisibility math outside `snap.h`, or a bare denominator where a `snap_grid_t` belongs? 19. A function wider than its domain (see Narrowest domain): taking a container when it needs one value, a raw primitive where a domain type exists, a root view, context or state when it uses one slice, reads and writes mixed in one parameter, logic sitting above the layer whose vocabulary it uses, a leaf including a layer above it, a frequently changing slice held by value in a widely included root (see Box a churning slice), or a shared header including a full type that only a minority of its includers use (see Full types only where they're used)? 20. A fact re-checked in code that received a type proving it, or a fact that every caller checks by convention instead of a type that guarantees it (see Prove invariants by construction)? 21. A `std::tuple` or `std::pair` whose members a reader can't name where it is used, or a `std::get<N>` read, where a named aggregate belongs (see Name what a tuple means)?
