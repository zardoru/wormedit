# Project guidelines

## Code style

- Follow [docs/chart-editor-plan/decisions/code-style.md](docs/chart-editor-plan/decisions/code-style.md): one owner per concept, construction and queries on the type (`T::from`), the naming table (`is_`/`has_`/`can_`, `build_<x>_view`, `make_`/`build_`/`create_`), the command transaction, shared result types, one table per fact, and dependencies over hand-rolled parsers. Use its review checklist before finishing a change. When touching `src/ui/` or frontend view/action types, also follow [code-style-frontend.md](docs/chart-editor-plan/decisions/code-style-frontend.md).
- Read [docs/architecture.md](docs/architecture.md) first: the edit pipeline (direct commands and gesture dispatch into one transaction). A chart edit contains only its validation, data change and effect; lifecycle, stamp, transaction and result plumbing belong to the shared runners.
- Before writing a helper, search for an existing one by what it does, not just by name.

## C++ function complexity

- Keep each new C++ function at or below a cognitive complexity score of 25, as measured by clang-tidy's `readability-function-cognitive-complexity` check.
- Check affected files with `clang-tidy -p build <source-file>` (or point `-p` to the directory containing `compile_commands.json`).
- Compare with `scripts/check-complexity.py [--build-dir build] [file.cpp ...]`. With no files it checks changed tracked and untracked first-party `.cpp` files against HEAD; `--base-ref REF` selects another base. Header changes need explicit consuming `.cpp` files or `--all`; the changed-file scan does not infer header dependencies.
- `cmake/complexity_baseline.txt` records the existing per-function limits. The checker rejects new/increased violations and ambiguous attribution, and prints decreases for review. It uses Clang USRs for overloads, Catch macro literals instead of generated counters, and named variable/call contexts for lambdas. File moves and renames require a reviewed baseline change, never a skipped finding.
- Full check: `scripts/check-complexity.py --all --jobs 8`. It needs Python 3.9+, PyYAML, the Python `clang.cindex` bindings, `libclang`, and `clang`/`clang-tidy` 23 or newer (any version above 22.x; the baseline records the one that measured it). Compiler errors and missing compile commands fail the check. `--all --write-baseline /tmp/candidate.txt` writes a candidate for review without accepting increases or overwriting the tracked limits. Do not regenerate allowances to hide an increase.
- When a function exceeds the threshold, extract cohesive helper functions that clarify responsibilities. Do not add `NOLINT` solely to silence a complexity warning.
- Existing violations may be addressed incrementally; avoid increasing their complexity while working nearby.

## Build and verify

- Tests are opt-in (`BUILD_TESTING` is OFF by default). Application build directory: `build`, configured with `-DBUILD_TESTING=ON` (contains `compile_commands.json`, `build/wormedit`, and the frontend tests). Fastest: `cmake --preset dev` configures `build` with Clang, precompiled headers and `-O0` test sources (add `--fresh` to convert an existing GCC or Make `build`); see [Build speed](docs/building.md#build-speed). Headless-only: `cmake --preset headless`.
- **GATE:** `scripts/gate.sh` builds, runs every test, fails if any test binary cannot list its tests, checks changed-C++ complexity and whitespace, and prints one summary. `--complexity-base REF` chooses the comparison base (default HEAD). Cards that say "Verify: GATE" mean this script.
- Job count: always pass one; Make is serial without it and Ninja takes every core. Default to `min(8, nproc / concurrent agents)`; use every core only when the owner says the run may use the whole computer. The gate does this (`--agents N`, `--jobs N`, `--whole-machine`; `--print-jobs` shows its choice).
- Build by hand: `cmake --build build --parallel <jobs>`. Run everything: `ctest --test-dir build -j <jobs> --output-on-failure`. Filter by prefix: `-R '^core\.'`, `'^frontend-state\.'`, `'^audio\.'`, `'^documentation\.'`. A ctest line "Error listing tests" means a test binary never ran; treat it as a failure.
- Build speed: CMake wraps compiles with ccache and links with lld or mold when they are installed (`-DWORMEDIT_USE_CCACHE=OFF`, `-DWORMEDIT_FAST_LINKER=OFF` to disable). Header fan-out ratchet: `tests/scripts/check_header_fanout.py` (ctest `tooling.header-fanout`) fails when including a first-party header pulls in more first-party headers (transitively) than its baseline in `tests/scripts/header_fanout_baseline.txt` (a new header must stay under 60); adding a .cpp or a leaf header never trips it. Prefer forward declarations or splitting a wide header over raising a number; after a drop run it with `--update`; `--top N` lists the heaviest headers.
- Test files over 1500 lines may only shrink: `tests/scripts/check_test_file_size.py` (ctest `tooling.test-file-size`) fails when one grows past its baseline in `tests/scripts/test_file_size_baseline.txt` or a new one passes the limit. Split by topic and run it with `--update` to lower the baseline.
- Visual check of the real window: `scripts/smoke-compose-virtual-x.sh /tmp/out.png compose`, then open the PNG.
- Keep automated visual checks inside isolated Xvfb; do not open test windows on the user's Niri desktop.
- Input-routing and UI workflow checks without a window: use the [frontend event harness](docs/frontend-event-harness.md) (`ctest --preset headless-events -L event-harness`, or `-L event-harness` in the app build), not Xvfb.
- Never report a test as passing without running it and reading its output.

## Delegating from Claude to Codex implementers

These command-line instructions apply only when Claude delegates to Codex.
Codex should use its native sub-agent tools when delegating.

- Launch with `codex exec --skip-git-repo-check -m <model> --config model_reasoning_effort="<effort>" --sandbox workspace-write -C <repo> -o <report.txt> "<prompt>" </dev/null >stdout.txt 2>stderr.txt`, in the background.
- `</dev/null` is required: `codex exec` reads stdin and hangs forever if it stays open. `-o` saves only the final report; nothing appears until it finishes.
- This Codex version rejects `--full-auto`. Do not use `--approve-for-me` or `--dangerously-bypass-*`; plain `workspace-write` is enough.
- The sandbox has no display or network, so `scripts/smoke-compose-virtual-x.sh` fails inside it. Run the visual check yourself afterwards.
- Keep prompts and reports outside the repo. Review the diff and rerun the tests yourself before reporting.

## Working from plan task cards

- Work is planned as cards in `docs/chart-editor-plan/tasks/`; `memory/chart-editor-status/resume.md` says which is next. Follow the rules in `docs/chart-editor-plan/tasks.md`: subagents edit only the card's owned files and escalate supporting-file extensions to their coordinator. Coordinators may approve and record those extensions within the card's intended outcome without user approval, coordinating overlapping ownership before edits. Do steps in order; stop on `STOP` or an unanswered open question, and respect explicit out-of-scope limits.
- The `documentation.chart_editor_state` test enforces card fields and links; run it after editing any plan or status file.
