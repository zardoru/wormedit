# Edit pipeline

A song project can contain several playable versions of the same song. Each version is a
**chart**. It describes which notes to play, where they fall in the music, and which sounds
they trigger. **Compose** is the workspace where you edit a chart.

Suppose you draw over an existing note. Three different pieces of code answer three questions.
The canvas figures out which note is under the pointer. The brush rule in
[notes.cpp](../src/edits/notes.cpp) decides whether to keep it, remove it or block the stroke.
The editor collects the changes and makes them undoable together. If you want Draw to behave
differently on an occupied key, start with the brush rule.

This guide follows a change from user input to Undo. You can read it in parts.

- **Trying the code for the first time?** Start with the small experiment below.
- **Tracing a bug?** [Follow a keysound brush stroke](#follow-a-keysound-brush-stroke)
  or [find the files for a feature](#feature-to-owner-index).
- **Adding something?** Start with [a chart edit](#adding-a-chart-edit),
  [a change that spans the UI and core](#adding-a-cross-layer-surface) or
  [several edits that should undo together](#composing-edits).
- **Looking up a subsystem?** Jump to [feature details](#how-individual-features-use-the-pipeline),
  [opening and exporting files](#file-preparation-and-publication) or the [glossary](#glossary).

## Try one change in 30 seconds

Rotate left moves notes one playable key to the left on each side of the chart.
The first key wraps to the last key on that side. Scratch and pedal lanes stay put.

The keys are numbered from zero, so four keys have indices 0 through 3. This experiment
deliberately sends the first note to index 4 so you can see how the test catches the mistake.

Open [move_notes.cpp](../src/edits/move_notes.cpp). In `rotate_left`, change
`return count - 1;` to `return count;`. In VS Code, press Ctrl+Shift+B
(Cmd+Shift+B on a Mac) or use the [terminal command for your system](first-edit.md).

The check tells you which key doesn't exist. Put the subtraction back and run
it again. This uses a C++23 compiler and skips the editor build.

## Pick a task

| I want to… | Start here |
| --- | --- |
| Change what a brush stroke does | [Edit `paint_over_note`](../src/edits/notes.cpp) |
| Change a timing lane label or selection | [Edit its catalog row](../include/wormedit/core/timing_lane_catalog.h) |
| Fix a bug | [Turn the failing input into a test](first-edit.md#try-a-bug-fix) |
| Add a note edit | [Build a Swap outside keys button](first-edit.md#add-a-transform-button) |
| Add a playable lane | [Find the row that adds a second scratch](first-edit.md#work-on-a-lane) |
| Add an interactive strip like the measure lane | [Follow the canvas lane checklist](#adding-a-selectable-canvas-lane) |
| Find an existing feature | [Look up the files for paste, quantize, BGM and measures](#feature-to-owner-index) |

[Run focused tests](first-edit.md#run-the-focused-tests) · [Trace an edit](#the-model) ·
[Look up a term](#glossary) · [Find other code](#where-to-look)

## The model

First ask **what should change when the user finishes?** The answer tells you where to look.

| What the user does | Where the change lives | How long it lasts |
|---|---|---|
| Scrolls to a different measure | The editor's view of the chart | The chart data stays the same, even if the editor remembers the view. |
| Drags a note to try a new position | A pending interaction | The editor can draw the proposed position and discard it on cancellation. |
| Accepts a move | The song document, which contains the charts and shared project data | The change can be undone and will be included when the project is saved. |

The **live document** is the version the editor currently accepts as the project.
To change it, the editor groups related work into a **transaction**. Each step can inspect
the results of earlier steps. Only when the whole change succeeds does the editor make the
new version live. In this guide, that last step is called **publishing** the document.
Saving to disk is a separate operation.

### Follow a keysound brush stroke

A keysound is a sound that plays when you hit a note. Imagine choosing a snare sample,
dragging across two existing notes, then passing back over the first one before releasing
the mouse. You can follow the whole stroke in
[resource_paint_gesture.cpp](../src/core/resource_paint_gesture.cpp).
This brush assigns sounds to notes that are already there. The Draw brush above places notes.

1. **Press.** `pending_resource_paint_gesture_t::begin` checks that the editor has captured
   the pointer so it can keep receiving the drag. It checks the chosen sample and calls
   `revise` for the first note.
2. **Drag.** `revise` collects the IDs of editable notes. An ID identifies a particular note
   even when its screen position changes. The return trip over the first note adds nothing
   because its ID is already in `visited`. At this point the brush has two targets and
   neither note has changed sound.
3. **Release.** `apply` starts a transaction. `stage_resource_assignment` assigns the snare
   to both notes in the working copy. On charts with an osu! hitsound palette, the
   next step also writes the settings captured when the stroke began. Compose supplies
   the defaults if the user had no settings armed.
4. **Finish.** `commit_editor_edit` commits the change under **Paint keysounds**. One Undo
   restores both notes, including their previous hitsound settings.

Why wait until the end? Suppose the second step in `apply` cannot find a target. It returns
an error before the commit. Even though the first step wrote the snare into the working
copy, the live notes still have their original sounds. If the brush visited only locked
notes, the target list is empty and `apply` accepts the stroke without creating an Undo step.

### Commands, gestures and Undo

**Dispatch** means choosing the code that handles an input. A **direct command** has enough
information to run immediately. A **gesture** collects information over several input events.
Both can request the same underlying edit. For example, ordinary sound assignment and the
brush above both call [`stage_resource_assignment`](../src/core/resource_assignment.cpp).

```text
Menu or shortcut  →  command handler  ──────────────────┐
                                                      ├→ transaction → core edit on working copy
Press and drag    →  begin → update → release ─────────┘                   │
                               └→ cancel                                  ├→ changed → commit once
                                                                          ├→ unchanged → no Undo step
                                                                          └→ rejected → keep live document
```

#### Choosing and preparing an edit

Each command or Compose action has one route to its handler. A shortcut can arrive after
the selection changes, so the editor checks which commands are available for each input
event. `command_input_t` in `sys/commands/command_input.cpp` takes every shortcut, menu, command
palette and button request. It refreshes the command registry, then calls the handler.
`implementation_t::invoke_registry_command` in `application.cpp` lists the owners that handler
can belong to.

The **gesture runner** is shared code that starts, updates and ends gestures. It checks
whether another gesture is already active and whether the original target is still current.
The individual gesture supplies the rules specific to the tool, such as which notes to collect.

For a revisable preview, `proposal_t<Payload, Stamp>` pairs the proposed change (the payload)
with a record of what it was planned against (the stamp). Imagine previewing a paste and
then switching projects. The same row and note IDs might exist in both projects. Checking
the stamp prevents the old preview from writing into the new project. We call a proposal
**stale** when that check fails. `revise` updates a proposal and `apply_proposal` submits
it through the transaction.

#### Running the edit

[`document_command_transaction_t`](../include/wormedit/core/command.h) waits until it needs
writable data before copying the document. If the caller passes a stamp to the constructor,
the transaction checks it and rejects stale work. The keysound brush passes only the
document history because the gesture runner has already checked the captured context.

The copy shares note storage by measure. Read through a const chart or
`measure.notes.read()` when searching. Writable access to a shared buffer copies its notes.
Once a buffer has handed out a writable reference or iterator, subsequent snapshots copy
it so that writing through the reference cannot change a snapshot. Treat read views as
invalid after mutable access. A shared buffer stays read-only even after other owners
release it, so worker snapshots can detach independently.

History reuses successful chart validation against saved chart content and the
resource and audio-asset identities it was checked against. The cache owns
snapshots, so a note reference handed out before validation can still change the
live chart without changing the cached copy. Shared measure buffers make equal
untouched notes cheap to identify. Changed charts get the same full chart checks,
and the song-wide checks and metadata audio reference checks run at every commit.
History initialization primes the cache for projects with multiple authored
charts, at least 250,000 notes and an undo depth above one.


A **core edit** is
the code that checks the chart rules, changes that copy and describes the effect.
It can be a function or an operation with an `apply` method.

- Use `stage` to run one part of a larger edit. It finds the working chart and passes it
  to the edit. Nested calls share the same copy. If one fails, the outer commit is blocked.
  The copy stays alive until the calling functions return so their references remain valid.
- `stage<Operation>` also checks the operation's declared limits, event counts and resulting
  data. See `chart_edit_operation` in the same header for the required declarations.
- Use `execute<Operation>` when the operation is the whole command. It stages the change
  and finishes the transaction. The previous document moves into Undo and the validated
  working document becomes live. Each history entry owns one destination snapshot. Undo
  swaps that snapshot with the live document and moves the entry to Redo. Redo does the
  same in reverse. A new operation needs no separate implementation of its inverse.
  After publication, look up charts, resources and notes again by ID. References into the
  previous version can now point into Undo or Redo.

#### Showing the result to the user

An edit can explain a failure with **diagnostics**, such as a message identifying a locked
note. The editor first discards rejected changes and cleans up any gesture that ended.
Only then does `editor_interaction_result_t::ensure_view` fill in a missing view from the
caller's history and state. This keeps the screen consistent with the chart the user can edit.

| What you need to know | What to inspect |
|---|---|
| Did the transaction apply, and which document revision is current? | `document_command_result_t` carries those answers and the diagnostics. |
| Did the edit also produce data such as a count of moved notes? | `command_result_with_t<Payload>` includes that extra data. |
| How does the result reach the UI? | Gestures return `editor_interaction_result_t`. Direct Compose actions return `compose_action_outcome_t`. Shared finishing code delivers feedback and reconnects the editor to the updated data. |

When writing a helper, use `result_t<T, E>` for a value or an expected error and
`attempt_t<T>` for an optional value accompanied by diagnostics. If callers need a report
even after partial failure, return the report directly. `failure_code_t` identifies what
went wrong. Each feature records which step it was performing when it failed.

## How individual features use the pipeline

Use this section as a reference. An **owner** is the piece of code responsible for a
decision or a piece of data. For example, a timing dialog can display a draft, but the
timing editor decides what confirming it will do.

- [BMS branches and edit targets](#bms-charts-and-edit-targets) explain why the notes you
  can see may come from several places in a file.
- [Timing links](#timing-links-and-keysound-painting) explain how one edit can affect several charts.
- [Autosave and recovery](#autosave-and-recovery) explain how accepted changes survive a crash.
- [Input and selection](#compose-input-and-selection) and [lane keys](#lane-keys-holds-and-selection-history)
  explain what the editor remembers between input events.

### Timing drafts and project settings

When you type a new tempo, the editor needs somewhere to keep the unfinished value.
`sys::runtime::timing_edit_t` holds that draft and handles starting, revising, confirming,
moving, deleting and cancelling timing edits. The UI reads the draft through `stage_view()`.
The [event harness](frontend-event-harness.md) sends actions through the same dispatcher,
so a test can exercise confirmation exactly as the UI does.

Document-only metadata edits may set publication options on `document_edit_effect_t`.
The shared finisher passes them to commit; project settings preserve existing imported-source
flags without enabling passthrough for sources that were already edited *(T-263)*.

### BMS charts and edit targets

A BMS file can say “always play this passage, then choose one of two endings.”
Saving only the notes heard during one playthrough would lose the other ending.
Wormedit therefore keeps the instructions and both endings in a **program**. A
**projection** is a chart built from those instructions for a particular purpose.

- **Playback** follows the current choices and produces the notes the player will hear.
- **Authoring** lets you work on a particular part of the program, even the ending that
  playback skipped. You can see notes from the common passage alongside the ending.
  To edit a common note, select the part of the program that defines it.
- A **scope** is a region of the program, such as one branch of a condition. Within it,
  a capitalized **Chart** means a specific block of chart data. A scope can contain several
  blocks, so the edit target has to identify the exact block.

#### Finding the chart to read

Importing a BMS file, creating a project and opening a native save all use the same
representation. Each BMS difficulty has an immutable `bms_program_document_t` snapshot in
`song_document_t::prepared_bms_programs`. Other formats keep their difficulties in chart
vectors. There is only one editable source for each difficulty.

Use `read_charts` to list difficulties in project order regardless of where they live.
It returns a span of pointers into existing storage. If you replace that storage, change
the chart IDs, replace a BMS program or reorder the charts, ask for the list again.

The list uses a cached index. Each document copy checks its own storage before borrowing
the index. If several threads request the first index at once, they share one atomically
published result. Each projection also indexes the resources available to it. Once those
indices exist, looking up the selected catalog or chart list needs no new allocation.

#### Choosing the block to edit

Selecting a scope chooses its first direct Chart. `bms_program_edit_target_t` remembers
the exact Chart along with the scope, difficulty and document stamp. The active preview
accepts only targets that participate in playback. Use `for_authoring` to inspect an
inactive or unreachable block without changing which ending plays.

The choice of reader matters. `document_history_t::read_chart` and transaction reads
follow the editor's selected target. Calling `read_chart` on the document alone gives
you the playback version. That distinction lets the editor show the second ending while
the player continues to use the first.

The authoring view marks notes inherited from a surrounding block as read-only. An imported
hold presents a second problem. If playback cannot establish which start and end belong
together, the editor shows the endpoints as read-only markers with a warning. Guessing a
pair could change a different hold. These warnings and ownership markers exist only in
the view and never become part of the saved chart.

#### Checking the other branches

A change to the common passage can collide with a note in the ending you cannot see.
Before committing, the editor checks alternative choices for new collisions and references
that no longer resolve. The number of possible playthroughs grows with each independent
choice, so the editor limits how many it evaluates.

If checking every combination would exceed that limit, `every_bms_value_once` checks
each possible value of each selector at least once. This provides less coverage than
testing every combination. If even that smaller set exceeds the limit, the edit fails.

#### Reusing a projection

Each immutable program keeps the current playback result and one other result, each
with its diagnostics. Readers can keep using a result while another thread replaces the
cache. A lookup matches the playback choices and the exact authoring Chart.

On a flat difficulty with one Chart and no unpaired hold endpoints, authoring shows
the same objects as playback. The two views share the ownership index and object
buffers. The authoring view also marks which IDs are read-only.

For a drag of ordinary taps, the transaction can write the planned positions and
lanes directly to the program. Mixed selections and hold edits go through the
native chart adapter. Both paths stage one batch for the selected owner.

The new program compares the original and final items in the changed blocks.
When only point-note positions and lanes changed, it rebuilds each affected
measure once, regardless of the number of notes selected. Notes that cross a
bar line keep their program order in the destination, ahead of paired holds.
This requires a clean projection on the original grid, exact destination rows
and unchanged bindings. Otherwise the editor rebuilds the projection.

For these moves, the editor checks each destination against its measure and the
chart's single lane layout. If the projected song passed validation, those checks
keep it valid. Otherwise the editor runs validation again so any errors describe
the new locations. Clearing the flag that marks the imported source as untouched
affects only export, so it preserves playback and validation results.

Publication still checks the whole project's links and looks for new collisions.
When the projections share an ownership index, moving a point note cannot change
hold pairings. The collision check includes all notes in changed measures and
all holds, since a hold can reach into a changed measure from an untouched one.
For note-only drags, strictly ordered BGM cells within each measure prove that
no two events share a column and row. Other cases use the full BGM collision check.

#### Writing changes back to the program

Use `read_chart` to plan the change. The mutable `find_chart` only finds charts stored
directly in the older chart vectors. An operation that lacks an adapter for a scoped
program reports that it cannot make the edit.

The shared runner checks the proposed change on a separate copy. It takes the event or
object IDs explicitly named by the operation and builds a batch of changes to the
underlying program. `transaction.stage(bms_program_content_edit_batch_t)` applies that
batch to the block that owns each object. A batch cannot silently edit a second Chart.
Moving a hold across scopes needs an explicit operation.

The order of statements in the program determines which event takes precedence at runtime.
Offsets in the imported file tell us where a statement came from. They cannot tell us
which block should receive an edit.

New objects keep exact fractions of a measure, symbolic WAV and BMP references and nested
IDs. Layer definitions and defaults belong to the difficulty. Moving a timing event keeps
its definition reference. Editing an imported hold preserves its annotations and the IDs
and WAV values of both endpoints.

New background music (BGM) columns and batches allocate IDs above those already used by
the prepared program and document history. This prevents Undo from bringing back an older
object with an ID that has since been reused.

Flat BMS imports use one semantic Chart. Ordered opaque Text inside its content
retains blank lines, comments and unknown statements without creating another
edit target; leading Text can remain a separate node. Conditional imports retain
their ordered scope/Chart/Text boundaries. Both forms share the same Text byte
budgets, codec validation and writer, including source-equivalence verification.

### BMS note transfers and branch edits

#### Moving notes between blocks

Transferring notes is an exception to the usual one-Chart rule. The command names both
the source and destination Charts within one difficulty. It looks up the selected notes
in the source authoring view and builds a new program containing both updated lists.
The editor keeps the same source selection and playback choices.

A move keeps the note IDs. A copy gets fresh IDs above those used by the current project,
Undo and Redo. Both preserve positions, attributes and symbolic WAV references. The
destination's declarations decide what each WAV symbol means there.

The command requires a single source block and rejects retained sound-channel points.
For a hold, both endpoints must belong to that block and playback must establish that they
form a pair. This also applies to markers visible only in an inactive branch.

Before committing one Undo step, the editor checks the alternative outcomes described
above. It looks for hidden collisions and checks that the move did not accidentally pair
an untouched hold endpoint with a different partner.

#### Changing the range of RANDOM

Suppose a RANDOM selector allows values 1 through 3 and the user reduces its maximum to 2.
The editor keeps the IF or ELSEIF branch for 3 and warns that it can no longer run. If the
user had explicitly chosen 3 for preview, the editor clears that choice without picking
a replacement.

The same check removes choices for missing selectors before constructing the new program.
The range and preview choice change together in one Undo step. Invalid fixed settings or
an inability to check the required outcomes cause the entire edit to fail.

#### Deleting a branch

The preview shows the branch and all its descendants. Confirmation applies only to that
node in the original project, revision and difficulty. Deletion keeps shared resources
and removes preview choices only for selectors that disappeared.

The selected edit target can disappear after a commit, Undo or Redo. Before notifying
observers, the editor walks up the old tree to the nearest surviving scope and selects
its first Chart. If the project, difficulty or ancestry is unavailable, it clears the
target. If the current target survived, Undo leaves it selected.

#### Removing a condition while keeping its contents

**Unwrap** moves the contents up one level in their original order. The preview shows
which blocks can now run and which definitions apply. A passage that used to play only
sometimes could now play every time. That change needs its own explicit confirmation.

Affected IF continuations and selector-dependent branches become **bare scopes**, groups
with no condition. Converting a CASE also reports the loss of its selector-specific SKIP
behavior. Direct CASE promotion is unsupported. The editor also refuses a change if it
cannot establish which selector a fixed setting belongs to.

Surviving nodes keep their IDs and unrelated nested conditions keep their selectors.
The editor checks for collisions between passages that can now play together. Move,
Delete and Unwrap all preview on separate copies through the same proposal mechanism.

Native schema 15 introduced bare scopes. BMS export writes their contents in order
without surrounding conditional markers.

### BMS selection and gestures

#### What stays selected?

The branch you are editing is a session choice. Undoing a document edit leaves you in
that branch if it still exists. Switching branches clears selected objects, ranges and
temporary selection history. The cursor and visible part of the chart stay where they were.

A gesture remembers the target it started with. Switching branches cannot redirect an
insert that is already in progress. This also holds when the user releases one key of a
chord and keeps the other keys down. Edits to existing objects use their recorded owners.

#### What happens to an unfinished draft?

The project's BMS scope controller keeps the selected node, drafts and pending confirmations.
It caches the scope tree and diagnostics by document revision and selected node. Playback
has its own cache, since the playing branch can differ from the one being edited.

A rejected edit leaves the draft text available for correction. If the underlying document
has changed, you must explicitly reload the stale draft. Widgets send requests to the
controller. They cannot directly rewrite the program.

Delete, Unwrap and conversion to unconditional content each require a distinct confirmation.
The editor checks the project as well as the revision. Two projects can have the same
revision number.

#### Which edits work across branches?

Notes, holds, sound assignments and strokes, clipboard operations, timing points, Kiai
spans, recipes, metadata and offsets all use the target checks above. The same applies
to moving, resizing, deleting, quantizing or shifting a selection and editing hitsounds,
labels and layers.

Dedicated adapters handle unconditional measure layouts, extending the chart into empty
measures, complete lane mappings, importing catalogs into a scope and copying or importing
a whole difficulty. If a change requires unsupported work across owners, conditional
geometry or timing links, or rewriting retained stems, the editor explains the problem
and rejects the whole edit.

#### Why can a sound name change between branches?

The project shares resources and asset metadata across difficulties. A WAV or BMP symbol,
however, belongs to a particular Chart. The sound picker looks up the symbol in the
selected authoring view. A name defined in one branch therefore stays local to that branch.

### Saving BMS programs

#### What survives a round trip?

Since schema 16, native projects store the complete program, difficulty settings, exact
fractions of a measure, references to the shared catalog and information about where the
data came from. They also keep the original bytes of uninterpreted Text, such as comments.

The editor has a limit on how many rows it can use to represent a measure. The projected
grid must fit the shared measure layout exactly. An individual note may appear on the
nearest available row while the underlying program keeps its exact fraction.

Schema 29 records a difficulty's narrower import limit so playback, other branch choices,
editing and reopening the project all use the same grid. Older files without that field
use the historical default.

#### Resolving assets and older files

An import can find a file even if the extension or capitalization differs. The editor can
remember that match and preserve the original spelling on export. Once the user explicitly
links a different asset, the old match no longer justifies writing the original reference.

When an older project opens, the reader compares edited values with what the old codec
can establish from the source. It carries over annotations, layers, native events and
inactive branches. It assigns new IDs above those already used in the document and history.
If any difficulty is malformed or cannot be reconciled, the whole migration fails.

The old decoder and encoder remain available internally for that comparison and migration.
The raw statement editor, source mutation helpers and old panel routes have been retired.

#### Import and export choices

If a BMS file uses too few channels to identify its lane layout unambiguously, the import
dialog asks the user to choose a profile.

BMS export normally writes every branch. Choosing **flatten** exports the version selected
for playback. The usual export rules for handling information loss apply.

### Timing links and keysound painting

Two difficulties can share timing. If you move a bar line in the source chart, the editor
must work out where it belongs in the linked chart before accepting the move. If it cannot
place the bar line there, both charts keep their old timing.

Timing links materialize through `reconcile_timing_links` in the shared publication boundary,
before document validation and journal/Undo publication. It compares each unchanged active
association with its previous effective category, detaches actual local writes, then resolves
sources in dependency order with measure layouts first. Exact mappings and stable local IDs
belong to the timing-link owner. A failed mapping, missing source or capacity failure rejects the
entire initiating edit and its propagation. Detached transaction previews use this same path;
Undo/Redo restore already resolved snapshots. Domain edits contain no link lifecycle plumbing.

Explicit link/detach/relink edits stage through the same transaction and require confirmation
before replacing local category data.

Keysound painting collects existing note identities through the gesture runner, then stages the
optional catalog assignment and armed osu! hitsample in one transaction. Ordinary resource
assignment shares `stage_resource_assignment`; painting never invokes committing commands on
scratch histories. Locked/hidden/conditional notes are skipped, and retained-source conflicts
reject the entire stroke.

### Autosave and recovery

The recovery **journal** records accepted changes between full saves. A **seed** is a
complete starting snapshot. A **delta** records what changed since the preceding entry.
Recovery starts with a seed and applies the deltas in order. A preview never enters this
sequence, so a crash during a drag cannot turn an unconfirmed preview into a saved edit.

#### What happens when a project opens?

Startup and the editor's Open action install a recovery scan with the session. The Open
worker scans the bytes it already read for the primary file. Both paths check the primary,
its backup and explicitly requested entries before local journal generations. Newer local
files get priority when slots are scarce. General recovery directories use remaining slots.

The writer continues from the highest valid session sequence for this project. An unresolved
adjacent backup stays in place while a separate checkpoint in the same journal family
receives periodic autosaves. Replacing a session invalidates the old recovery actions.

#### What gets recorded?

The autosave loop can attach a `document_publication_observer_t` to live history. On commit,
Undo or Redo, the observer captures the resulting document, the previous revision and the
command label. Undo matters here. If you delete a note, undo the deletion and then crash,
recovery needs to know that you restored the note.

The editor can keep working while `command_journal_runtime_t` writes the entry through
`async_job_t`. A single writer keeps the last accepted snapshot and its sequence information
in memory so it can compare the next snapshot without rereading the file.

#### When does the writer need a full snapshot?

Version 2 uses the native project serializers and collection definitions. A delta identifies
changed items by ID and stores their accepted values. Each entry refers to the preceding
sequence number and checksum so recovery can tell which entries belong together.

For BMS, the writer first checks whether the two snapshots share the same immutable program.
If they differ, it compares nodes and their contents by ID. This catches edits to an inactive
ending and changes to the shared catalog even when the audible chart sounds identical.

The writer starts a new seed if it missed a change, cannot compare two versions safely,
reaches a size limit or would need more than 128 deltas for replay. It validates the entire
document when writing a seed. Repeating that work for every delta would make the cost of a
small edit depend on the size of the whole project.

#### How does recovery replay the journal?

Recovery reads a seed into a tree of encoded values. It remembers where collection entries
are so it can apply successive deltas by ID. It then validates the complete reconstructed
project once for that segment. If validation fails, recovery returns to the latest seed
and reports the problem. The reader still accepts version 1 journals.

Recovery also establishes where to resolve media paths for both snapshots and journals.
Generator recipes keep their frozen source and the project-relative paths used for Reload.

#### When can autosave discard old entries?

Suppose autosave captures the project and you move another note while the file is being
written. The save records its position in the journal when it starts. Once it succeeds,
the writer can compact the journal up to that position. It keeps the later move and the
seed needed to replay it.

The reader and writer share `command_journal_limits_t`. If the queue fills, a capacity
limit is reached or an I/O operation fails, the autosave coordinator requests an early
**checkpoint**, a full native save. A successful explicit save drains queued writes and
retires only the current writer's generation when the primary covers the live revision
and storage reported no warnings. Otherwise the writer records the live revision against
the new save baseline. Shutdown drains pending work and any required checkpoint.

#### Where does this code live?

The `wormedit::persistence` target contains the journal, autosave, recovery, startup and
filesystem services. It depends on the core document and codec interfaces. Individual
edits need no knowledge of the journal. Native saves use compact JSON, and readers also
accept indented JSON.

### Sound auditions

Accepted audition requests travel on edit outcomes to the shared finisher, which submits them
to the project-owned `compose_auditions_t`. Its input scope delivers the last object request,
then the last draft request, after the entire input batch. Its catalog scope delivers the
previous frame's catalog request before workspace actions can submit another. These scopes
borrow the existing audio services only while delivering; resetting project state clears pending
requests. Submission precedes rebinding, preserving an accepted request if rebinding later fails
*(T-652)*.

### View changes and background work

Not everything reaches the transaction. View-only actions such as zoom, scroll, selection, tool
switches and filters change interaction or UI state and stop at dispatch. Area-selection captures
permit cursor steps, page moves, position jumps and viewport scrolling while retaining their pointer
anchor; other gestures and document edits remain exclusive. Waveform analysis,
visual decoding, resource-copy and inspection requests, and conversion previews run through
`async_job_t` and publish their results on the UI thread. Autosave, transactional import/export,
and queue/progress services retain their domain lifecycles and publication rules; see
[async task scheduling](async-task-scheduling.md).

### Dock layout and display services

#### Arranging the right dock

`ui_layout_preferences_t` records which panels are visible, their order and size, and
whether they should sit side by side. The application saves this under `layout.compose_dock`
in its preferences file. Version 2 adds the side-by-side option. Older records open stacked.

The preferred layout and the layout on screen can differ. If the window is too narrow for
two columns, Compose stacks the panels. Widening the window restores the preferred layout
because the temporary fallback never overwrote the preference.

The right strip activates panels and switches arrangements. `src/ui/nuklear/dock.cpp`
tracks strip, divider and width drags until release. Hiding Compose or losing input cancels
the drag and prevents a stray click. `compose_panel.cpp` lets each panel scroll independently.

#### Sorting bookmarks

Markers and the popup chooser share the same bounded bookmark list and controls. Sorting by
position or name changes only the view. Manually reordering bookmarks changes the order saved
in the project, so it goes through the document transaction. Neither action moves a marker
along the timeline or changes BMS branch data.

#### Processing input while drawing

If a key goes down and up in one frame, the UI needs a chance to observe both transitions.
`sys/app/application_frame_services` holds the second transition for that key or button
until the next frame. Later SDL events stay queued in order.

When the window is hidden, minimized or covered, the application discards drawing commands
without submitting them. Input, audio, jobs and autosave continue. A watchdog checks an
atomic progress counter, reports a display stall once and stops before SDL shuts down.

SDL provides the cross-platform rendering interface. The project's private SDL override
waits at most 50 ms per frame for the display and only polls while stalled. Linux uses
presentation fences and requires the maintenance extensions at startup. Apple platforms
keep Metal. See [the override contract and checks](../cmake/sdl/README.md).

#### Why scrolling looks smooth between audio updates

1. **Choose a display time.** The application loop wakes at uneven intervals.
   `frame_cadence_t` converts those wake times into evenly spaced display times.
2. **Find the song position.** Audio reports arrive one block at a time. Following each
   report directly would make the chart jump. `presentation_clock_t` estimates a steady
   path through the reports and gives the song position for the chosen display time.
3. **Draw between pixels.** `scroll_motion_t` distinguishes steady scrolling from a jump.
   Compose moves the scrolling content together with `motion_scope_t`. In the player
   preview, notes can travel at different speeds, so `shape_slide_t` moves individual
   shapes. Stationary fields and the software renderer always use whole pixels.

If frames repeatedly miss refreshes, `frame_pace_t` selects a lower, even rate. For example,
a fixed 120 Hz display can show 60 evenly spaced frames per second. An adaptive display
can use 80. Only Metal can hold a frame.

To investigate a stutter, run with `WORMEDIT_FRAME_MOTION_LOG=<file.csv>`. Compare when
each frame appeared with the playhead and scroll positions used to draw it.

### Compose input and selection

#### Jumping to another chart

Clicking a sound or background animation (BGA) usage can take you to another chart.
Before moving, the editor checks that the usage still refers to the same revision and object.
For a BGA event it also selects that event.

`workspace_navigation_t` in `src/sys/project/workspace_navigation.h` prepares the chart
switch and cursor move together, using the usual workspace and editor actions. It makes
both views visible together. Notification jumps use the same route. These are changes to
what the user sees, so they need no document command.

#### Handling several inputs in one frame

A key press can place a note and a second key can move the cursor before the screen redraws.
The first edit changes the chart revision. If the editor checked the second key against the
original revision, it could incorrectly discard that input.

Lane keys therefore carry a chart stamp that advances after their own successful synchronous
edits, before feedback callbacks run. Keyboard navigation in the same batch uses that stamp.
An outside change or a failure to reconnect the editor to the updated chart stops the sequence.

Pointer input still depends on the geometry the user saw. The batch keeps the original
geometry revision for pointer and viewport events, even as the keyboard stamp advances.

#### Limiting selection to a layer

`effective_solo_layer` in `src/sys/app/application_command_state.h` determines which layer
can participate in selection for the current chart. Its implementation lives in the
corresponding `.cpp` so a change to the rule does not rebuild every consumer of the header.

Pointer input, Compose actions and scoped selection commands install this rule before
selecting. Same-sound queries read it directly. Building a view or scene request only reads
the rule. Refreshing application command state clears invalid targets and brush state.

#### Checking the information attached to an event

A frame can contain several events. Each needs its own data. For example, a paint event
must carry the brush choice for that event, even if a recipe command arrived in the same
frame. Once a gesture has captured a choice, its updates and release keep that choice.

`src/sys/compose/input/compose_input_admission.h` checks paint, Draw source, span handles
and recipe commands as each event arrives. It puts the checked data in the event's input
context. An unknown value, missing payload or mismatched event type produces ordinary
unsupported-input feedback before anything changes. The gesture and transaction runners
still check the target and stamp when they use that input.

### Lane keys, holds and selection history

Lane-key deletion publishes immediately while retaining the pressed key's original row as a
hold anchor. Moving away previews a new hold through the same gesture; release commits it.
Release at the anchor or cancellation leaves the deletion in place. The shared gesture runner
recaptures surviving keys after each publication, including independently released chord keys.

#### How selection interacts with Undo

Selecting notes and editing them both take a place in the same Undo sequence. History
assigns increasing event numbers so `apply_editor_history` can replay actions in order
whether the user invokes it from the keyboard or the command menu.

Selection snapshots have their own bounded, temporary storage. Changing the selection
does not mark the song as modified or change its saved revision. The project file contains
no selection history.

A pointer press starts tracking a possible click or selection rectangle. The previous
selection stays in place until release. The dispatcher records the accepted selection
once. Escape cancels the preview without also clearing the previous selection.

After Undo, making a new selection discards the old selection Redo but leaves document
Redo available. Making a new document edit discards both Redo branches.

Typed object membership owns the current selection. Interaction mutators maintain an
ordered note-only cache for specialized queries. Snapshots and editor commands restore
membership through the same owner. The retained range and virtual canvas measure remain
independent selection properties.

Note-paint proposals retain explicit canvas rows for virtual cells, without inventing authored
measure IDs for their previews. Release materializes the required extent and paints the stroke
in the same transaction and Undo step. Cancellation and erase-only strokes do not create empty
measures.

## Glossary

| Term | Meaning and owner |
|---|---|
| Document / history | The document holds the project data. History tracks accepted versions so the editor can undo and redo changes. |
| Revision / stamp | A revision identifies a version within a project. A stamp records the context an edit depends on, which can also include the project and selected BMS target. |
| Stage / commit | Staging changes a working copy. Committing makes the complete change visible to the rest of the editor. |
| No-op | A request that leaves the data unchanged. For example, a brush can pass over only locked notes. |
| Projection | A view derived from other data for a particular use, such as the playable notes for one choice of BMS branches. |
| Detached | Independent of the live editing session. A detached preview can try an edit without changing the user's Undo history. |
| Witness | Evidence kept to check a later decision. For example, a generator remembers its previous output so it can detect manual edits before regenerating. |
| Bar line / measure line | The selectable boundary that starts a measure. Core selection calls it `editor_selection_object_kind_t::bar_line`; projected grid geometry calls it `editor_grid_line_kind_t::measure`. `measure_id_t` is its identity. |
| Measure rail | The dedicated canvas strip from x=0 to `compose_measure_rail_width`. `compose_bar_line_bounds` in `src/ui/compose_timing_geometry.h` owns its handle geometry. It is not a timing-catalog lane. |
| BMS measure labels | Format-specific `#000`, `#001`, … presentation beside the grid. They do not identify or edit a bar line. |
| Split / merge | `split_measure_action_t` and `remove_bar_line_action_t` in `include/wormedit/core/measure_editor.h`; `add_bar_lines` and `remove_bar_lines` own the underlying structural changes. |
| Selection object | Stable `{kind, id}` identity carried by `editor_selection_object_t`. Scope flags decide which kinds participate. |
| Hit target | Geometry under a pointer at this frame. It selects an identity; it is not itself selection state. Shared bounds belong in geometry helpers used by drawing and input. |
| Area geometry | A snapshot of selectable rectangles used by area selection. `cache_area_object_geometry` projects visible scene objects; `editor_objects_in_row_range` supplies the row-range fallback when no snapshot exists. |
| Proposal | A stamped, revisable edit candidate, usually `proposal_t<Payload, Stamp>`. It owns validation and the eventual apply operation. |
| Report | Domain data retained from planning or completion: counts, mappings, warnings or partial-work facts. A report does not publish the document by itself. |
| Ghost preview | Presentation geometry derived from a proposal or report. Paste ghosts come from `paste_geometry`; the core proposal remains the authority for acceptance and commit. |
| Public entry | A command ID or frontend action/input type that starts a workflow. |
| Capability | The predicate and registry state that say whether the entry is currently available. |
| Workflow/session owner | Project-lifetime state for a multi-frame workflow, or the gesture/proposal owner for a bounded edit. |
| Completion | The typed transaction result plus any domain report, mapped once into shared command/interaction feedback. |

### Example of a preview report

Changing the tempo can keep notes on the same beats or keep them at the same times in
the audio. The second option also moves later timing events. Both choices go through
`stage_timing_reposition` in `core/timing_reposition.h`, composed before the shared transaction
publishes. Its report counts moved objects and positions requiring explicit quantization.
`document_command_transaction_t::preview` runs that same command boundary on an isolated
copy with no retained Undo, so preview reports and rejection use the real edit path without
publishing the live document. The timing controller owns only its candidate and report.

## Adding a chart edit

For a key reorder such as Rotate left, follow [Your first chart edit](first-edit.md).
`selection_transforms()` in `core/selection_transform.h` is the one table of Transform rows:
the `lane_moves()` plus Mirror, Random, S-Random, the time mirror and the snap shifts. The registry
turns each row into a `transform.<id>` command, so the inspector button, the command menu and a
user's shortcut all run `apply_selection_transform`. Core builds each stage's permutation from the
cursor layout. Mirror and the random rows look up each note's own layout.

[Note rules](../src/edits/notes.cpp) decide which kinds the palette offers, how
Draw and Toggle handle an occupied row, and what happens when a note changes
length. The gesture preview and commit use the same rules. Once core checks
collisions and locks, `resized_note_t::apply_to` updates one note in the working
chart. Both scoped BMS edits and ordinary chart edits call it.

You write only what changes:

1. **The operation:** what it validates against the current chart, the data it changes, and its
   effect (Undo label, what it selects or reports).
2. **One entry:** a route from its command enum (direct command), or a gesture kind's
   `begin`/`update`/`apply` (gesture). Drags that preview before committing are a `proposal_t`
   payload.

The runners exist to make this the easiest way to write an edit, not to restrict what an edit can
do. They keep every safeguard: the stale-document check, the single lazy copy, rejection without
publishing, the no-op check, one commit with its Undo record, the "another gesture is already
active" rule, the stale message, result construction and feedback. Writing an edit through them
gets all of these without having to remember them; writing them by hand is more work and the
first thing to drift. If a new edit needs a safeguard the runner lacks, add it to the runner so
every edit gets it.

## Where to look

| To find | Search |
|---|---|
| A direct command's route | `application_command_route_t::from` in `src/sys/commands/application_command_dispatch.cpp`; `compose_action_route_t::find` and the constexpr module route tables in `src/sys/compose/actions/compose_action_routes.h` and `src/sys/compose/actions/compose_actions.cpp` (with the area, resource, marker, bookmark, BGA and sound module tables). The typed route runners in `compose_action_routes.h` bind actions and use `run_compose_action` in `include/wormedit/core/proposal.h`; `finish_application_command` / `finish_compose_action` in `src/sys/compose/actions/compose_action_outcome.cpp` complete the outcome. |
| An editor action's capability and execution | `editor_action_handler_t<Action>` in `src/core/interaction.cpp`; `editor_action_dispatch_t` checks its declared virtual-cursor policy, prepares the view/cursor context once, and calls `perform`. Every variant alternative must satisfy the handler contract; there is no default. Gesture cancellation, stale capture, admission and terminal cleanup remain in `interaction_gesture_lifecycle.cpp`. |
| A gesture | `src/core/interaction_gesture_runner.h` (`editor_gesture`, `begin_gesture`/`revise_gesture`/`apply_gesture`/`cancel_gesture`, implementing begin/update/commit/cancel) and the gesture's own file |
| A proposal | `proposal_t<`, `apply_proposal` in `include/wormedit/core/proposal.h`, and the payload's type |
| The executor | `document_command_transaction_t` in `include/wormedit/core/command.h`: construct with history (and an optional captured stamp); `document()` creates the working copy once, `current_document()` reads without copying, `source_document()` / `source_chart(id)` read the committed version, and `outcome()` carries diagnostics. `is_ready()` reports a stale capture born rejected. |
| Shared edit values | `include/wormedit/core/document_command_types.h` owns stamps, results and effects; `position_types.h` owns measure-local positions and spans. Include these contracts when document/history/execution definitions are unnecessary. |
| Structural chart collections | `src/core/chart_collections.h` owns flat object-ID collection membership and structural position roles. Allocation, identity traversal, labels, focus, diagnostics, redivision, quantize and shifts derive applicable traversal from it. References, nested objects, optional positions, endpoint rules, timing-link categories, validation and codec fields retain their domain owners. |
| A committing note edit’s editor effects | `editor_edit_effect_t`, `prepare_editor_edit`, `run_editor_edit` and `commit_editor_edit` in `src/core/interaction_edit_commit.h`: stage a detached working document, commit once, then apply selection/cursor/lane, update surviving capture stamps and build the result. Internal delete/tap reuse shares action context preparation and staging instead of dispatching on scratch histories. Domain commands that already own a transaction use the same finisher. |
| A core edit | the editor in `src/core` named for the data (`bpm_editor`, `marker_editor`, …) |
| Area selection | `cache_area_object_geometry` in `src/sys/compose/views/compose_view.cpp` projects rectangles when a scene snapshot exists. `editor_objects_in_row_range` in `src/core/interaction_selection.cpp` is the row-range fallback; `is_scope_accepted` and `is_editor_selection_scope_accepted` filter both by scope. |
| Compose selection policy | `effective_solo_layer` on the semantic-layer session in `src/sys/app/application_command_state.h`, implemented in `src/sys/app/application_command_state.cpp`; registered, view-action and pointer dispatch install it before selection. Projection only reads it; same-sound selection uses it in `src/sys/compose/compose_sound_selection.h`. |
| Compose selector admission | `admit_compose_input_selector` and bounded family payloads in `src/sys/compose/input/compose_input_admission.h`; `dispatch_compose_input_event` in `src/sys/compose/input/compose_input.cpp` admits each event before routing. |
| Paste | `edit.paste` enters through `begin_compose_paste`; `compose_clipboard_workflow_t` in `src/sys/compose/compose_clipboard_workflow.h` and `src/sys/compose/compose_clipboard_workflow.cpp` owns admission, revision, application and the retained `compose_paste_session_t`. Input and projection call the owner's `revise`/`apply` directly. `chart_paste_proposal_t` in `include/wormedit/core/chart_clipboard.h` owns the core proposal; `build_compose_paste_geometry` and ghost projection remain in `src/sys/compose/views/compose_view.cpp`. |
| Retained application workflows | `src/sys/app/application_command_state.h` declares application services and project-lifetime workflow groups. Clipboard and quantize use their dedicated state owners; scene caches remain in `compose_view.h`. Quantize settings, presets and typed selection application share `src/sys/compose/actions/compose_quantize.cpp` and its route module. |
| The measure lane | The measure rail made editable: `compose_bar_line_bounds` in `src/ui/compose_timing_geometry.h` is the one handle rectangle for drawing, picking and area selection, derived from grid lines that carry `measure_id`. Placing a bar line is `split_measure_action_t`; deleting merges through `remove_bar_lines`; pasting splits through `add_bar_lines`. |
| A row move | `stage_shift_selection` in `include/wormedit/core/time_shift.h` is the one executor for moving objects and bar lines by chart rows (step moves, shift from cursor, bar-line moves with or without time propagation). The drag gesture keeps its own lane and collision planning and runs its row component through it inside its commit; bar-line geometry itself is `move_bar_lines` in `measure_editor.h`. |
| Frontend frame data | `ui::workspace_view_t` in `src/ui/frontend/workspace.h` owns C++ presentation data, including `compose_view_t`. The application retains main/Compare `sys::frontend_workspace_view_t` projection owners and calls `refill` in `src/sys/app/application_frame_view.cpp`; their live query caches and geometry scratch stay in sys. Views retain list/text capacity, with no frontend arena, pointer rebinding or C ABI codec. |
| Frontend dependency seam | `cmake/check_ui_boundary.cmake` covers private/public core, audio and format headers and implementations, and frontend contracts. Frontend direct imports admit a reviewed list of shared value headers; model/history/state services and resolved private first-party paths are rejected. The Nuklear renderer and the frontend contract may not reach core document, command, history or interaction headers through any chain of first-party includes (core value headers and sys helpers included). Guard regression cases live in `cmake/check_ui_boundary_tests.cmake`. Macro/alias dependency proofs remain outside this source guard. |
| Background work | `async_job_t` in `include/wormedit/core/async_job.h` |

Rules for writing each piece: [code style](chart-editor-plan/decisions/code-style.md).

### Feature-to-owner index

| Feature | Public entry and capability | Workflow/session owner | Core operation | Completion and regression home |
|---|---|---|---|---|
| Paste | `edit.paste`; `paste_target_available` and `refresh_application_command_states` in `src/sys/commands/application_command_dispatch.cpp` | `application.project.clipboard` is a `compose_clipboard_workflow_t`; `begin`/`revise`/`apply` and `compose_paste_session_t` in `src/sys/compose/compose_clipboard_workflow.h` and `src/sys/compose/compose_clipboard_workflow.cpp`. `begin_compose_paste` in command dispatch additionally reads the clipboard service and clears paint modes after admission. | `chart_paste_proposal_t` and `paste_chart_clipboard` in `include/wormedit/core/chart_clipboard.h` | `document_command_result_t`; `tests/core/chart_clipboard_tests.cpp`, `tests/sys/compose_notification_tests.cpp`, `tests/ui/walkthrough_bms_event_harness_tests.cpp` |
| Quantize | `edit.apply_quantize` and `WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE`; `refresh_selection_edit_commands` and `can_apply_compose_quantize` | `compose_quantize_editor_for` and `toggle_compose_quantize_preview` in `src/sys/compose/actions/compose_quantize.cpp`; retained state remains in `application_command_state_t::project.quantize` | Typed `apply_compose_quantize_selection` in `src/sys/compose/actions/compose_quantize.cpp`; `quantization_plan_t::from` and `apply_quantize_command` own the core operation | `quantize_command_result_t` mapped once to `compose_action_outcome_t` by the typed workflow; `tests/core/quantize_tests.cpp`, `tests/sys/compose_quantize_preview_tests.cpp`, `tests/sys/application_commands_quantize_tests.cpp`, `tests/sys/compose_action_notification_quantize_tests.cpp` |
| Note ↔ BGM | `edit.move_to_bgm`, `edit.move_next_to_bgm`, and `WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE`; `compose_move_to_bgm_available` | Current editor selection; BGM drop dispatch in `dispatch_note_to_bgm_input` and `move_selected_bgm_to_lane` | `stage_move_notes_to_bgm` and `stage_move_bgm_events_to_lane` in `include/wormedit/core/note_to_bgm.h` | `selected_note_to_bgm_result_t` or `editor_interaction_result_t`; `tests/core/note_to_bgm_tests.cpp`, `tests/sys/application_commands_selection_tests.cpp`, `tests/sys/compose_notification_tests.cpp` |
| Measure editing | `measures.split_at_cursor` and the measure-lane Compose actions; `require_no_gesture` | `application_command_state_t::project.compose_view` owns lane visibility/policy; `measure_resize_t` in `src/ui/nuklear/compose/compose_state.h` owns resize capture | `measure_edit_action_t`, `apply_measure_edit`, `add_bar_lines`, `remove_bar_lines`, `move_bar_lines` in `include/wormedit/core/measure_editor.h` | `document_command_result_t`; `tests/core/measure_editor_tests.cpp`, `tests/sys/compose_action_notification_editing_tests.cpp`, `tests/ui/compose_measure_resize_tests.cpp`, `tests/ui/nuklear_measures_event_harness_tests.cpp` |

### Fixed navigation exercises

These are the fixed prompts used before and after T-722. Reuse them unchanged for any later
comparison:

1. Find where keyboard quantize settings become a core request and where failure reaches feedback.
2. Find where paste is admitted, revised, rejected and committed, including the owner of its retained preview.
3. Find where bar-line toggling publishes document and cursor/selection changes.
4. Find the note-move gesture's domain implementation and its shared stale/cancel handling without confusing the two.

Keep model, effort, tools and starting context identical. Record source files inspected and wrong
turns first; wall time is secondary. A successful answer must identify mutation and
failure/completion boundaries. This is comparison evidence, not a performance gate.

## Adding a cross-layer surface

Use the measure lane as the worked example. These recipes list the touchpoints that must agree;
T-661 and compiler warnings from T-669 should enforce closed enums and table sizes where possible.

### Adding a selection object kind

1. Add the stable vocabulary value beside `editor_selection_object_kind_t::bar_line` in
   `include/wormedit/core/vocabulary.h`; carry it as `editor_selection_object_t`, never as a display
   number or container position.
2. Add scope participation beside `is_scope_accepted` in
   `src/core/interaction_selection.cpp`, plus row-range and projected-area collection where the
   object participates.
3. Project the same ID into the view and use it from hit testing and emitted actions. The measure
   path uses `ui::compose_grid_line_view_t::measure_id` and `append_area_bar_line_geometry`.
4. Cover direct selection, scoped area selection and unavailable/hidden cases in core, sys and
   event-harness tests.

### Adding a Compose action

1. Add the boundary action beside `WORM_UI_COMPOSE_ACTION_TOGGLE_MEASURE_LANE` in
   `src/ui/frontend/actions.h` when extending that legacy enum; new or converted surfaces use the
   C++ boundary types required by the frontend rule.
2. Give it one operation and route. The worked example is `toggle_compose_measure_lane_action_t`
   and its `compose_action_route_t` entry in `src/sys/compose/actions/compose_actions.cpp`.
3. Emit it once from the owning frontend control and verify both route and feedback. Closed action
   tables must fail at compile time when an entry is missing.

### Adding a toolbar button

1. Put rendering and emission in the owning toolbar group; `render_measure_lane_toggles` in
   `src/ui/nuklear/compose/compose_toolbar.cpp` is the example.
2. Update the toolbar layout count in the same file so the control is reachable at supported
   widths. Derive enabled/checked state from the view or command registry instead of duplicating
   capability rules.
3. Add an event-harness assertion for the emitted typed action and any visibility-dependent
   companion control.

### Adding a Compose view field

1. Define a backend-neutral C++ view type with owned storage and queries, like
   `compose_measure_lane_view_t` in `src/ui/frontend/compose_measure_lane.h`; add it to the owning
   Compose view in `src/ui/frontend/compose.h`.
2. Fill it at the sys projection owner (`src/sys/compose/views/compose_view.cpp` for the measure lane), carrying
   stable IDs for every selectable/editable object.
3. Read it in the frontend without reaching document/history state. Check frame ownership and avoid
   copying an enclosing view after adding owned containers.

### Adding a selectable canvas lane

1. Add the durable data and typed core edit first. The measure lane uses
   `split_measure_action_t`/`remove_bar_line_action_t` in
   `include/wormedit/core/measure_editor.h`.
2. Project identity and presentation, then put shared bounds at one geometry owner. The worked path
   uses `compose_bar_line_bounds`, `compose_bar_line_at` and `is_compose_measure_lane_press` in
   `src/ui/compose_timing_geometry.h`.
3. Use those bounds for drawing (`draw_compose_measure_lane`), ordered pointer claiming
   (`compose_pointer_start_hits_element` and `handle_compose_measure_lane_click`) and area geometry
   (`append_area_bar_line_geometry`). Do not add the lane to the timing catalog unless its domain
   semantics are timing events.
4. Test projection plus actual frontend emission, overlap priority, visibility/lock refusal and the
   committed core edit; inspect the real layout in isolated Xvfb when pixels change.

## Extension direction

New specialized lanes should add their domain data/projection, named drawing and targeting,
and edit/gesture payloads through the existing transaction. Common lane metadata and input
participation facts have their own owners; point/span/handle geometry, musical versus audio coordinates,
resource requirements, snapping and lock policies remain explicit.

For a new specialized lane, start with the contrasting families in the
[extension inventory](chart-editor-plan/tasks/extension-friction.md#lane-and-gesture-execution-inventory-2026-10-18)
and follow these extension sites:

1. Add its durable data, validation and typed edit at the core domain owner. Timing events use
   `timing_event_access_t` and the timing-lane controller; BGA resources, measure boundaries and
   audio sources retain their own editors and transactions.
2. Add the projected view at the matching sys owner: timing markers in `compose_marker_view.cpp`,
   SPEEDS spans in `compose_speed_spans.cpp`, BGA in `compose_scene_view.cpp`, measure/grid in
   `compose_view.cpp`, and audio overlays in `compose_waveform_overlays.cpp`. Retain the current
   scene-cache keys and frame-storage lifetimes.
3. Put each geometry fact at its existing shared owner and use it from drawing and targeting.
   `compose_timing_geometry.h` owns timing partitions and marker/bar-line bounds. Point heads,
   span bodies, handles, resource stacks and audio coordinates keep their distinct policies.
4. For a timing family, add its row in [the timing catalog](../include/wormedit/core/timing_lane_catalog.h).
   The row supplies both labels and maps between a timing lane and its selection kind in both
   directions. Timing geometry owns widths. Rendering owns icons and theme. Other specialized
   lanes stay outside this catalog.
5. Add named drawing and ordered pointer handlers, selection/area participation and one action
   route or gesture kind through the existing edit pipeline. Preserve visibility, locks, snapping,
   resource resolution and overlap priorities. Verify projection plus actual input emission;
   use isolated Xvfb for the resulting layout.

For a new UI gesture:

1. Keep its capture fields in the matching lifetime group in `compose_state.h`; use
   `compose_drag_capture_t` for the existing stamp, threshold and continuation decisions. Choose
   its domain release policy explicitly. Core edits use the core gesture/proposal runner.
2. Declare any hover/paint reservation in the participation table in `compose_input_queries_t`.
   Active and candidate flags may differ: a BMSON candidate reserves paint, while a hold candidate
   reserves hover. Captures handled entirely by an ordered consumer need no blanket reservation.
   Inline editors, popups and bookmark rename keep their separate editor/input gates.
3. Add the named consumer in the existing ordered routing path. Query participation again after
   earlier handlers can acquire input; never cache the query result across those handlers.
4. Register capture and candidate reset hooks with `cancel_compose_gestures` in
   `compose_input_panel.cpp`. The cancellation inventory owns cleanup, while the participation
   table owns consumer policy. Preserve capture evidence until hooks observe it; retain the
   separate stamp and deferred cancellation for audio-offset edits.
5. Add the actual production emitter to the lifecycle event fixture and its interruption/late
   release matrix. Check both its hover/paint policy and its distinct click/release/source-validity
   behavior. Navigation and view-only captures retain their own effects.

### Compiling scroll velocity (SV) recipes

A scroll velocity recipe describes how fast the chart should move over a range of rows.
The editor prepares that description once so preview and export agree about the speed
at a particular row. Export can then **bake** the result into individual chart events.

#### What values are available between rows?

`sv_recipe_prepared_t` in `core/sv_recipe.h` stores validated data and samples for the
inspector. A built-in formula can give an exact value at any position. A list of emitted
values instead keeps the preceding value until the next one arrives.

Post-processing runs in the chosen order before the editor combines recipes. The combination
uses the chart's own speed events as a baseline and multiplies overlapping factors. Preview
and export share this calculation. A prepared result belongs to the inputs that produced
it, so the caller must still check the project, chart and revision before applying it.

#### When does Lua run?

Core decides which positions to visit on a fixed or adaptive schedule. The scripting
implementation, `scripting::lua_curve_backend_t`, runs the script with limits.
`sv_recipe_evaluation_scope_t` installs that implementation on the worker or build thread
and restores the previous one when work finishes.

Each preview or export starts with a fresh session using the captured source and seed.
The output-group worker and headless converter each set up their own session. This keeps
Lua out of the format writers and the core library.

- **Ordered scripts** visit rows once in ascending order. Cycles divide that schedule,
  including the endpoint used for inspection. Output holds its value between emissions.
- **Pure scripts** must give consistent answers when a position is queried twice or
  positions are visited in reverse. The evaluator also checks the state the script retained.

#### What happens if evaluation fails?

The inspector runs evaluation through `async_job_t` and handles cancellation. When a
script fails, the last successful graph remains visible. Combining and post-processing
the prepared values never calls Lua.

On Apply, `sv_recipe_prepared_scope_t` supplies the matching result. If it is missing or
the inputs changed, Apply fails. Running the script again on the UI thread could block
drawing and input.

Native schema 17 stores the API-v1 script description and frozen source. Prepared samples
are temporary. Reload resolves the module path relative to the project and reads and hashes
the file on a worker.

The [extension checkpoints](chart-editor-plan/tasks/extension-friction.md) record the current
SV capability references, cross-cycle state direction, bounded lane/gesture findings,
the T-681–T-683 implementation scopes and their bounded verification evidence.

## File preparation and publication

Here **publication** refers to the point when a prepared result takes effect. For Open,
that means replacing the current project. For Export, it means putting the finished files
at their destination. Both operations can take time, so the editor prepares the result
separately and checks whether it should still be used when the work finishes.

### Opening a project

**Before opening**, `project_transition_t` records which file the user wants to open and
which project and revision are currently live. This happens before asking for confirmation.
If the user needs to save first or retry with different import options, the editor can
check that the request still applies.

**While reading**, `project_open_runtime_t` runs the confirmed request through `async_job_t`.
The worker tracks the path, text encoding and number of bytes read.
`open_project_file` in `sys/project/project_open.cpp` reads, parses and normalizes the file
into a separate `project_open_result_t`. The current project stays open throughout.

**If the user cancels**, reading can stop between chunks. A parser call already in progress
must finish, but the editor discards its result. This is why cancellation can take a moment
even when the editor has registered the click.

**When the worker finishes**, `project_lifecycle_t` in `sys/app/project_lifecycle.cpp`
checks that the job is still current, that it was not cancelled and that the captured
session still matches. `finish_open` handles errors and encoding retries. Only a
successful result reaches `publish_opened`, which replaces the session on the UI thread, sets the imported project's identity,
updates recent files and presents the collected warnings.

### Exporting a group of files

#### What Preview and Export share

An output group describes files that should be produced together. For example, a chart
may need its music, keysounds and images copied alongside it. Project Preview lists the
destinations and any problems it finds without writing files.

Both paths use `output_group_export_plan_t::from` in `sys/project/output_group_export.h`
to decide format details such as StepMania filenames and profiles or the layout of sliced
BMS output. `output_group_export_preparation_t::from` finds assets, plans copies, prepares
conversion and checks whether the result can be published.

#### When files appear at the destination

`output_group_export_t::start` checks whether it can accept the request before copying
the document. It collects the inputs the background task needs and submits the job.
`run_output_group_export` in `sys/project/output_group_export.cpp` performs the conversion.

The worker creates the files in a private staging area. Planned asset copies stay on
a list until the worker copies them there. Only a completed group is swapped into place.
If preparation fails, the user will not find a new half-filled output folder.

#### What happens if the user cancels

The worker checks for cancellation between writers and reimports, between files during
staging and just before the final swap. It cannot interrupt an individual writer or
filesystem call. File counts indicate progress, but the UI stays busy until the runtime
receives the final result.

A cancellation can arrive just after the swap. The completed files stay published.
The export keeps a separate record of that swap so the runtime can tell the user what
happened even if the job scheduler reports cancellation.

### Testing a chart in osu!

*Open in osu!* is the same export with a target of its own: `osu_test_archive_t::from`
(`sys/project/osu_test_archive.cpp`) runs it for one chart with `output_base` set to a private
temporary folder, so nothing is written beside the project. `mark_osu_test_chart` drops the online
IDs, since osu! deletes the beatmap set that shares them, and the result becomes one `.osz`.

osu! deletes archives it imports and may import them late, so an archive is never the user's own
file and is removed only by a later run, after a day. `runtime::osu_test_play_t` owns the
background job and opens the archive on the polling thread. `osu_program_t` starts osu!; on Linux it
looks for packages and the Flatpak, since `xdg-open` may give a ZIP file to an archive manager.

### Cutting sections from an export

Song-wide export cuts are source-song millisecond metadata, edited by the marker transaction.
`export_cut_timeline_t` owns union normalization and exact source/collapsed time queries;
`export_cut_axis_t` adapts this to source rows, while `export_cut_frame_timeline_t` quantizes
absolute edges once for audio. Compose keeps authored source identities and borrows these maps
for projection, pointer inversion, navigation, waveform sampling and prepared playback schedules.

Timing focus uses the full source clock. The existing audio-span capture owns both preview and
cut-edge drags; release routes the cut proposal through the same transaction as typed edits.

`export_cut_transform_t` creates a detached export document and generated-audio plans. Common
conversion applies it before target writers; the decoder/publication owner renders the plans
inside existing staging, so rejection or cancellation cannot replace published files. Export
uses one 48 kHz generated clock, preserving exact integer-millisecond seams across charts and
music assets. The no-cut path retains its original conversion and audio behavior.

### Exporting audio from a selection

Selected-area audio export belongs to `runtime::preview_audio_export_t`
(`sys/audio/preview_audio_export.h`) over `async_job_t`. Its admitted request owns the
document snapshot, source paths, row interval and trim/fade/encoder settings. The worker
uses the ordinary timing schedule, shared music binding and hitsound resolver with
`render_offline_interval`, then encodes Vorbis and decode-verifies a same-directory
temporary owned by `prepared_atomic_file_t`.

UI-thread polling checks the document stamp
and selected chart before explicit atomic publication. Cancelled, stale and abandoned
results destroy their temporary without replacing the destination. Replacement is explicit;
project asset destinations are rejected even when replacement was requested.

## Hitsounds and playback

### Choosing sounds for osu! notes

#### Which sound does a note use?

A note stores its own sample settings in `osu_hitsample_t`. It can also inherit settings
from the chart. Volume and sample set each have a timing lane. A change in one lane
continues to apply until the next change in that lane. The sample-context index combines
these values with the custom sample indices retained from the imported file.

Each lane allows one event per row. You can show either column independently. Both start
hidden, even in Timing focus. They use the usual timing preview, selection and clipboard
code.

#### What does the palette change?

With notes selected, `hitsound_values_t` decides how to display a mixture of values and
what toggling or cycling a control should do. `apply_hitsound_edit` changes the selected
notes together in one transaction.

With no selection, the palette sets `editor_interaction_state_t::armed_hitsample`.
The next tap, paint stroke or hold placement picks up that choice. Changing the palette
alone leaves existing notes untouched.

#### What gets saved and exported?

Import and the migration to schema 27 extract volume and sample set from older timing
lines. A deliberately empty saved lane stays empty. Native files also store each note's
own sample settings.

On osu! export, sample changes that coincide with tempo, scroll velocity or effect changes
share a timing line. A sample change on its own gets an inherited line carrying the current
scroll velocity so the change does not alter scrolling. Addition sets stay on individual
hit objects.

#### What can the user hear?

Preview resolves inherited settings once per chart. It can play the normal sample and
additional sounds together. Clicking a single object uses the same code to connect notes
to audio sources, filtered to that object. Generated sounds undergo the usual stem checks.

The saved playback preference controls whether those sounds are audible during playback.
Changing it refreshes buffered audio from the current audible frame and preserves the loop,
rate and pitch mode. Clicking a note has a separate preference. Offline export uses the
authored mix, so muting sounds while editing does not mute them in the exported audio.

### Selecting a range during playback

Latched keyboard range selection is a view-only gesture that permits playback cursor following.
Its captured anchor and stamp stay fixed while the ordinary playhead cursor supplies its tail.
Transport shortcuts preserve this gesture; Escape stops inline playback first and keeps the last
endpoint instead of restoring the transport origin. A stopped Escape or a click on the chart
canvas outside playable lanes cancels through the existing gesture runner. Shift-held ranges and
authoring gestures retain their existing playback exclusion and input-loss safeguards.

### Keeping the playhead in sync with audio

Chart playback publishes audible frame, observation time, effective rate, loop bounds
and the rendered frontier through the existing coherent audio snapshot. The frame
thread projects that evidence once to expected presentation time; following, transport
and BGA read the same cached chart frame. Prediction cannot pass rendered PCM and
holds after 100 ms without a report. Genuine seeks/rate changes reset correction;
ordinary loop wraps retain the unwrapped clock. Frame timing estimates presentation
latency from recent completed work, excluding explicit pacing sleep. This changes
display projection only, without advancing audio or changing paused positions.

The status text owner refreshes playback text at 12 Hz and invalidates immediately
on input or changed status/selection metadata. Overview/playhead geometry keeps the
display cadence; revision-stable inspector/BGM rows retain their existing owners.

## Composing edits

If the user expects one Undo step, decide which function will commit the entire change.
In the [keysound example](#follow-a-keysound-brush-stroke), that function is the brush's
`apply`. Calling the standalone assignment command there would commit the sample too early.
Instead, the brush calls the staging function and saves the commit for the end.

Use `document_command_transaction_t::stage` for each component and publish at the outer
boundary. Chart callbacks receive `chart_document_t&` and `song_document_t&`; document-wide
callbacks receive `song_document_t&`. Return `attempt_t<Effect>` with domain validation,
mutation and effect. A missing value or error rejects the transaction, including all previous
stages. An unchanged effect leaves earlier successful stages available for the outer commit.
Callbacks must preserve the document/chart storage borrowed by enclosing callbacks.

### Choosing what a stage can change

A `chart_edit_operation` declares `storage_support`. An object edit can supply an adapter
for a native collection or explicitly limit itself to older storage with `legacy_only`.
For a composite edit, pass a `chart_edit_mutation_t` to `stage` to describe what the
callback needs to change.

- **Existing objects only.** The callback borrows the transaction's current document.
  The native adapter finds the target without another catalog lookup.
- **Layer settings and objects together.** `read_projection` keeps the exact catalog for
  the chosen owner. The callback may run twice, so the same inputs must produce the same
  changes. Only objects explicitly identified by the operation are written back.

Both paths use one working copy and one outer commit. Edits to other settings or to
measure geometry continue to use their dedicated adapters.

### Applying the result

`document_edit_effect_t` carries a command's changed flag and Undo label;
`finish_execution` applies the command's explicit no-op policy and commits once. Editor edits
retain `editor_edit_effect_t`; their existing finisher publishes selection/cursor effects only
after the outer document commit succeeds. `stage_move_notes_to_bgm`,
`stage_move_bgm_events_to_lane` and `stage_assign_note_lanes` compose through this executor.

Do not create a scratch history, invoke committing commands on it, then adopt its document
into another transaction to combine edits. The [global execution audit](audits/edit-execution.md)
records remaining legacy sites and distinguishes session creation and detached payloads.
`architecture.edit_execution` checks every first-party source/header against an exact per-file
footprint; new files have no allowances, and reductions require lowering the inventory.

## Comparing two charts

Compare/Validate reads complete playback projections rather than the session's selected BMS
authoring Chart. Its pane cache adapts one detached document snapshot to the existing Compose
projection API, with no authoring target or semantic Undo records; it never runs chart edits.
The adapter is rebuilt only when the document/pair cache key changes. Both fields and their
difference rows therefore share playback choices while the user's authoring selection remains
untouched. The right-hand picker offers only difficulties other than the active left pane.

## Lua scripts and generators

### What scripts can access

The optional `wormedit::scripting` target (`WORMEDIT_ENABLE_LUA=ON`) owns the Lua 5.4
sandbox behind an opaque, move-only session. The default memory cap is 8 MiB, with one
million VM instructions, 64 KiB source/result limits and an explicit SplitMix64 seed.
The allocator charges retained capacity and its aligned headers; shrinking cannot fail.
One count hook and a cooperative stop token cover the complete session, including repeated
calls and RNG draws. They are not a wall-clock interrupt for standard-library C functions.

Only base/string/table/math/utf8 libraries are installed. File/module/process/debug access,
host output, GC control and metatable access/installation are absent. Dynamic loading accepts
bounded text strings, never binary chunks or reader functions. `xpcall` runs its error handler
only after an inner protected call restores instruction hooks. User finalizers are excluded
because Lua disables hooks during GC finalization. Callbacks that may raise contain only
trivial automatic values; setup, parsing and execution stay inside `lua_pcall` boundaries.

Globals and closures survive successful calls in one session. Any host evaluation failure
closes the VM; only bounded scalar results and typed errors leave the wrapper. No document
binding or native VM serialization crosses the sandbox boundary.

T-189 adds protected retained
function calls and recursively immutable context userdata; their backing tables never leave the
proxy. Pure calls inspect bounded reachable closure state and reject retained mutation or opaque
mutable userdata. The recipe adapter exposes only owned value snapshots and scalar results.

### What a script can read from the project

The API-v1 `lua_document_snapshot_t` builds owned, bounded `wormedit` snapshots before running
Lua. Measures, timing, lane layouts, selection and existing MIDI fields carry exact IDs and
rationals; no live document pointers enter a VM. The general snapshot exposes modeled MIDI,
while generator execution filters it to declared inputs at the scripting boundary. Extra MIDI
categories and file parsing remain separate work.

Named snapshots use the sandbox's recursive
immutable proxies. Structured script results leave Lua only after bounded raw inspection with a reserved Lua
stack; Lua errors never unwind host-owned result objects. Host construction and extraction
charge the complete evaluation budget.

### Applying generated notes

Note generators return keyed descriptors to `generator_preview_t`, a typed core proposal. The
core owner validates placement, hold spans, layer definitions, target ownership and historical
output witnesses, then uses the ordinary proposal runner and transaction. Worker snapshots rebuild
scoped BMS read owners from immutable prepared data so authoring caches stay private; chart
views are reacquired after proposal validation.

Workers capture one
history identity floor instead of copying Undo/Redo; shared BMS native/layer adapters preserve
explicit history-safe insertion IDs while retaining their existing normalization/publication
checks.

Generated notes are ordinary editable notes. Suppose a script generates a chord and you
move one note by hand. Running the script again could silently erase that correction.
To prevent this, the recipe stores a record of what it last generated, called a **witness**.

The editor checks the current notes against that record before regenerating. An unchanged
output keeps its ID through its stable key. A changed or deleted output blocks regeneration.
Detach releases the recipe's claim on the notes and leaves them in the chart.

### Running a generator and checking its inputs

`generator_runtime_t` handles Run, cancellation and preview delivery through `async_job_t`.
It checks the requested source and inputs before starting Lua and checks again for stale
results before presenting an immutable preview.

#### Finding the files a script uses

A project script can include modules. `lua_project_source_t` discovers those includes in
order, records hashes of named assets and freezes the source into a bundle. It resolves
paths inside the native project directory and rejects symlinks leading outside it.
Include cycles and malformed module results stop the run before publication.

Only discovery can ask the host to read files. The reader retains no raw Lua references.
Later execution reads a table of captured source inside Lua. Asset declarations provide
hashes and, when available, IDs of imported assets. Importing assets and selecting MIDI
inputs still require explicit actions.

#### Confirming changed source

Some bounded discovery code can run before the editor asks you to acknowledge changed
source. Confirmation applies to the exact bytes the editor captured. If someone changes
a module on disk while the prompt is open, that new file cannot silently replace the
version you approved.

#### Verifying and applying output

Discovery, evaluation of the frozen bundle and their independent verification runs share
one instruction budget. The sandbox replays the work to check the typed result. By the
time you click Apply, the UI thread has a prepared proposal and needs no Lua execution.

Since schema 19 the project stores frozen generator metadata and witnesses. Opening or
saving the file never runs the generator.

### Generating whole difficulties

T-187 adds chart descriptors through a trusted sandbox result adapter, preserving user chunk
names and line numbers. `generator_chart_content_t` witnesses generated measures, notes/BGM,
layout/input and declared timing; `generator_chart_binding_t` maps stable declaration keys to
native chart/object IDs. `generator_preview_t` allocates history-safe IDs and stages all owned
difficulties through the same transaction. The shared chart ID visitor serves duplication and
generator remapping; historical declarations reserve ceilings without counting as live objects.

A generator's `timing` lines are the exception to ownership: `write_timing_passages` replaces the
chart's BPMs and bar lines in a time range after the other output is staged, moves everything else
by its audio time, and refreshes the witnesses of recipes that were still intact.

Schema23 stores these optional bindings. The same generator host accepts keyed `sv_points`
and `sv_spans`, decoded to canonical scroll events and built-in SV recipes. Witnesses protect
manual edits and retain identities; BMS materialization shares the native event adapters.

Points set the held authored baseline, while half-open spans compose through the existing
SV recipe owner. Generated difficulties acquire recipe-list ownership only when declaring
spans, preserving independent recipes for older scripts. Additive optional schema23 fields
store these witnesses; no VM state or sampled recipe cloud is persisted.

The inspector summarizes difficulty output instead of
projecting it onto the launch chart. Independent authored positions block resolution changes;
full document validation rejects regeneration that removes their referenced measures.

## Scroll velocity recipes

### Representing short changes in scroll speed

SV recipe impulses are structural normalized-position areas, persisted by schema v18 alongside
their exact millisecond box width. Preparation converts them to right-owned, half-open boxes on
the exact chart grid; unrepresentable widths, warped spans, range overflow and non-instant
SPEEDS transitions reject. Ordinary built-ins keep their analytic continuous values. Processed
and explicit materialized batches keep held values.

Post-processing accounts for impulse area. Composition multiplies continuous factors and
adds impulse contributions, freezing other factors
at each impulse position without forming impulse cross-products. Coincident sources add before
weighting by nonparticipating continuous recipes.

Preview and export consume the same prepared boxes and expose realized area/error without
persisting sampled clouds.

### Where a recipe stops affecting the chart

A recipe's effect can outlast its range: `after_end` keeps its last value until the next enabled
recipe of the output starts or an authored event of that output (`sv_recipe_effect_end`), and the
compiler, bakes, magnets and lane drawing all read that one bound.

Compose draws overlapping recipes
as a `recipe_stack_t`, compiled by the same code as export. While an edge or body is dragged the
frontend only reports the pointer; `recipe_range_drag_t::propose` turns it into a range for both the
live preview and the edit on release, so the two cannot disagree. Schema34 stores `after_end` per
recipe; migration defaults it to the chart's own value.

### Shared and independent copies

SV recipe Copy/Paste retains a project-owned definition with a stable recipe key.
Each placement keeps its own ID, range and enabled flag; the definition owns all
other built-in and Lua configuration, including frozen source and its descriptor.

Existing chart consumers read effective placement snapshots. The shared publication
boundary reconciles configuration edits through the definition and refreshes all
uses after timing-link resolution, before validation and one Undo publication;
conflicting edits reject together.

Deleting a placement retains the definition, and Duplicate explicitly creates an
independent recipe.

Native schema23 stores definitions once and placements as
references, rebuilding effective snapshots on load. The optional definition list
defaults empty for other additive schema23 files. Scoped BMS recipe clipboard
operations currently refuse explicitly until reference edits have a semantic adapter.

The single schema22-to-23 migration initializes both this definition pool and empty
generated-chart bindings; both codecs also accept their absent optional additions
on documents already tagged schema23.

## Native project file versions

The current native document schema is 36. A **schema** describes how a project is stored
on disk. Writers use the current version. A reader that encounters a newer version stops
before replacing the open project. Recovery snapshots and journals use the same project
reader and version limit.

A **migration** explains how to interpret older data when a field did not exist or had
a different meaning. These examples show what happens to existing projects.

| Version introducing the change | What changed | How earlier projects open |
|---|---|---|
| 28 | Each output group can choose audio encoding settings. | Missing settings use Vorbis at quality 0.4. |
| 27 | Volume and sample set have their own timing lanes. | If the lanes are absent, the reader takes their values from older osu! timing lines. |
| 26 | A flat BMS Chart can contain ordered, uninterpreted Text. | Existing nodes keep their IDs. New flat imports can keep comments inside a Chart without splitting it. |
| 25 | Each output group can choose whether to flatten BMS branches. | Missing choices preserve the branches. |
| 24 | Each difficulty can save a bookmark order separately from timeline positions and BMS content. | Bookmarks default to timeline order. The reader keeps custom orders already saved by an earlier build that still wrote version 23. |
