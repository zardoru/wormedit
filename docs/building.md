# Building wormedit

The headless core and its tests build without a window or GPU; the application is an SDL3 GPU program with a Nuklear frontend. Both use the same CMake project and presets.

## Run from a source ZIP

Install CMake 3.25 or newer and the prerequisites for
[Windows](building/windows.md), [Linux](building/linux.md) or [macOS](building/macos.md).
Linux and macOS also need Python 3.
From the extracted folder run `bash scripts/run-editor`, or `scripts\run-editor.cmd` on Windows.
They check the setup first, then run the `run-editor` workflow preset.
This builds in `build/editor` and launches the app with console output.
The first build downloads verified archives. No Git checkout is needed for this preset.

## Development build vs. build with tests

`BUILD_TESTING` is **OFF by default**: a plain `cmake -S . -B build` builds only the application
and libraries, because the test suite is most of the compile cost.

| Goal | Configure |
| --- | --- |
| Run or develop the app (no tests) | `cmake -S . -B build -G Ninja` |
| Application plus tests | `cmake -S . -B build -G Ninja -DBUILD_TESTING=ON`, then `ctest --test-dir build` |
| Fast local build of the application and tests (needs Clang) | `cmake --preset dev` (writes to `build`; add `--fresh` when `build` used another compiler or generator) |
| Headless core and tests, no window | `cmake --preset headless` |
| Windowless frontend event harness | `cmake --preset headless-events` |

The test presets (`headless`, `headless-events`, `linux-clang`, the `*-cross-headless` presets)
and `scripts/gate.sh` enable `BUILD_TESTING` themselves; `scripts/gate.sh` refuses a build
directory configured without it. Release/package presets and scripts leave tests off.

Test executables share one compile of the `sys/` sources they have in common: the event
harness, frame-timing and frame-projection-arena tests link the static library
`wormedit_sys_shared` (defined in `tests/CMakeLists.txt`) instead of each compiling its own copy.
Add a source there only if its preprocessor inputs are identical in those three targets
(`WORMEDIT_HAS_AUDIO_DECODER` only); sources that read `WORMEDIT_HAS_IMAGE_DECODER`,
`WORMEDIT_HAS_VIDEO_DECODER`, `WORMEDIT_HAS_LUA` or the allocation hook stay in each
executable's own list. Without the audio decoder the library is skipped and each target
compiles its sources as before.

## Build speed

The `dev` preset takes about a third of the time of a plain GCC Release build with tests
(cold, 8 jobs, no ccache: 5m16s against 14m33s). It keeps the libraries and the application at
`-O3` and combines three things:

- **Clang** parses these headers faster than GCC and loads precompiled headers almost for free.
  GCC spends about a second per file loading the same header, so it gains little from them.
- `WORMEDIT_PRECOMPILE_HEADERS` precompiles the headers most sources of a target share. The
  lists are in `cmake/build_speed.cmake`. Add a project header only when at least half the
  target already reaches it, because editing it recompiles the whole target.
- `WORMEDIT_UNOPTIMIZED_TESTS` compiles the sources listed in test executables with `-O0`.
  Turn it off to run the `[.performance]` and `[.benchmark]` cases.

Both options are off elsewhere, so other builds still report an include that a precompiled
header would hide. Keep including what each file uses.

Install `mold` or `lld` as well: relinking the core tests takes about 6 s with GNU ld and
0.2 s with mold, and most small edits are mainly relinking. With ccache, git worktrees share
cached objects, except for tests that compile in their checkout's fixture path.

## Large project checks

With tests and the audio decoder enabled, build `wormedit_performance_tests` in Release.
These cases run only when selected explicitly, outside CTest. The 32-difficulty checks
need several GiB of free memory. The persistence checks can take over ten minutes,
use several GiB of temporary disk space and reached about 9.2 GiB peak RSS locally.
On Linux, prefix a command with `/usr/bin/time -v` to record peak resident memory.

```sh
cmake --build build --parallel 8 --target wormedit_performance_tests
build/tests/wormedit_performance_tests '[large-chart]'
build/tests/wormedit_performance_tests '[.large-project]'
build/tests/wormedit_performance_tests '[.large-history]'
build/tests/wormedit_performance_tests '[.large-roundtrip]'
```

Each difficulty has 2,100 measures at 120 BPM and 80 keysounded taps per measure.
The first check builds the field, player and audio schedule for one difficulty.
The second measures validation, a lane edit, Undo and Redo on 32 difficulties and checks
that an explicitly reduced two-million-node save budget rejects the project. The third fills
the default Undo history and traverses it both ways. The fourth runs native save and reopen,
recovery, and journal replay with default limits. Use `[.large-recovery]` to isolate recovery
publication, scan and restore, or `[.large-journal]` for journal replay. See [recovery design](references/recovery-design.md#large-authored-projects)
for measurements and the limits of the current format.

## Compiler requirements

Wormedit requires a C++23 compiler and standard library providing `std::expected`
and `std::bind_back`. Configure probes the pair before fetching dependencies.
Linux CI selects GCC 14 on Ubuntu 24.04 and Clang 21 with libstdc++ 15 on Ubuntu
26.04 explicitly. Install `g++-14` for the former, or `clang-21 g++-15` for the latter.
Select them with `CC=gcc-14 CXX=g++-14` or `CC=clang-21 CXX=clang++-21` when
configuring a fresh build. The Clang job also selects GCC 15's library installation
with `--gcc-install-dir=/usr/lib/gcc/x86_64-linux-gnu/15`.

Clang 19 with Ubuntu's libstdc++ 14 does not expose `std::bind_back`; Clang 20
with that library fails when invoking it. Both are rejected by the actual probe.
Configure includes the failed compiler output directly in its diagnostic.

GCC 14 also lacks the C++23 range-for temporary lifetime extension
([implemented in GCC 15](https://gcc.gnu.org/projects/cxx-status.html#cxx23)).
Keep a newly returned expected/optional owner in a local variable before iterating
over one of its members; this avoids borrowing from a result that has already expired.

Clang must also support its separate designated-initializer warning, introduced
in [Clang 19](https://releases.llvm.org/19.1.0/tools/clang/docs/ReleaseNotes.html).
This preserves the project policy: omitted designated members use their defaults,
while omitted positional members remain errors. GCC's warning policy and the
separately pinned complexity toolchain remain unchanged.

## Build without decoders in CI

On every push to `main`, the **editor without decoders** job compiles the application, the
tests and the event harness with Lua on and the audio, image, video and FFmpeg options off.
It does not run the tests, and pull requests skip it. To reproduce it without X11 or Wayland
development packages:

```sh
cmake --preset linux-clang -B build/no-decoders -DWORMEDIT_ENABLE_LUA=ON \
  -DWORMEDIT_ENABLE_AUDIO_DECODER=OFF -DWORMEDIT_ENABLE_IMAGE_DECODER=OFF \
  -DWORMEDIT_ENABLE_VIDEO_DECODER=OFF -DWORMEDIT_ENABLE_FFMPEG=OFF \
  -DWORMEDIT_INSTALL_MANUAL=OFF \
  -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_X11=OFF -DSDL_WAYLAND=OFF
cmake --build build/no-decoders --parallel 4
```

`SDL_UNIX_CONSOLE_BUILD=ON` lets SDL configure without a native video driver. The resulting
editor cannot open a window; leave out the three `SDL_` options to get one that can.

## C++ complexity in CI

The **C++ complexity** workflow checks the PR merge commit against the base commit
recorded in the pull request event. It passes that SHA to
`scripts/check-complexity.py --base-ref` so the scan includes the PR's changes across
all commits. The checker compares findings with the reviewed limits in
`cmake/complexity_baseline.txt`.

For a first-party header change, CI passes `--all-on-header-change` to scan every
first-party C++ translation unit in the compilation database, including consumers
that the PR did not edit. The weekly run and the manual **Run workflow** action
always pass `--all`. Coverage follows the Linux `dev` configuration with Lua enabled.
CI generates the compilation database with Clang 23 and libstdc++ 14, then runs
the checker directly. The local gate keeps its changed-`.cpp` default.

## Recovery checksums

Native Linux builds use OpenSSL 3 libcrypto for SHA-256 when CMake finds it.
Other builds and systems without libcrypto use the built-in implementation.
Both produce the same recovery and journal checksums.

## Update check (libcurl)

The native editor's update check ([docs/update-check.md](update-check.md)) links libcurl. Install
`libcurl4-openssl-dev` on Linux (macOS ships it in the SDK). `-DWORMEDIT_UPDATE_CHECK=AUTO` (default)
uses the system libcurl when found and otherwise compiles the check out, `ON` requires it, `OFF`
disables it. `-DWORMEDIT_BUNDLED_CURL=ON` builds a static libcurl from source instead (static OpenSSL
on Linux, Schannel on Windows); the AppImage and Windows packages do this.

## Release versions

The numeric CMake `PROJECT_VERSION` is `1.0.0`. `WORMEDIT_VERSION_SUFFIX` defaults
to `-rc7`; the normal CMake variable `WORMEDIT_VERSION_FULL` joins them as
`1.0.0-rc7`. The configured `config.h` exposes that full `WORMEDIT_VERSION` and
separate numeric `WORMEDIT_VERSION_MAJOR`, `MINOR` and `PATCH` macros. About and
Windows archive names use the full version. Suffix characters are limited to
`[-.0-9A-Za-z]`. The suffix is a cache variable, so an existing build directory keeps
the suffix it was first configured with after the default changes; pass
`-DWORMEDIT_VERSION_SUFFIX=<suffix>` again when reusing one for a new release.

For a final release, configure with `cmake -S . -B build -DWORMEDIT_VERSION_SUFFIX=`.
For the Windows package, pass `CMAKE_ARGS=-DWORMEDIT_VERSION_SUFFIX=` to the
package script. This produces `wormedit-1.0.0-windows-x64.zip`; RC2 produces
`wormedit-1.0.0-rc7-windows-x64.zip`.

## Platform guides

Each platform has its own page; this page holds what applies everywhere.

| Platform | Page | Covers |
| --- | --- | --- |
| Linux | [building/linux.md](building/linux.md) | crash backtraces, headless cross-build, AppImage release |
| Windows | [building/windows.md](building/windows.md) | MinGW-w64 cross-builds from Linux (headless and application), Windows package |
| macOS | [building/macos.md](building/macos.md) | unsigned bundle and the owner checklist |
| Browser (WebAssembly) | [building/wasm.md](building/wasm.md) | Emscripten `wasm` preset, packages, files and saves, browser limits, verification |

## Native headless build

nlohmann/json, Catch2, and Lua accept local source directories for offline/reproducible builds:

```sh
cmake --preset headless \
  -DWORMEDIT_NLOHMANN_JSON_SOURCE_DIR=/path/to/nlohmann-json-3.12.0 \
  -DWORMEDIT_CATCH2_SOURCE_DIR=/path/to/Catch2 \
  -DWORMEDIT_LUA_SOURCE_DIR=/path/to/lua-5.4.8
cmake --build --preset headless
ctest --preset headless
```

Omit the source-directory options when network-backed FetchContent is acceptable. The application also takes `-DWORMEDIT_MINIZ_SOURCE_DIR=/path/to/miniz-3.1.2`; miniz (MIT) is pinned to the 3.1.2 release archive and SHA-256. nlohmann/json is pinned to the v3.12.0 release archive and SHA-256, uses its MIT license, and is built with diagnostic byte positions enabled. Catch2 is pinned to commit `2b60af89e23d28eefc081bc930831ee9d45ea58b` (v3.8.1 source), and Lua is pinned to `6e22fedb74cf0c9b6656e9fce8b7331db847c605` (Lua 5.4.8 source).

## UI frontend selection

Application builds select exactly one frontend with
`-DWORMEDIT_UI_BACKEND=nuklear|imgui|clay`. The initial Nuklear adapter is the
only implemented choice, so application configuration rejects `imgui` and
`clay` with a clear diagnostic until those adapters exist. Headless builds may
select any declared value without fetching or linking a UI dependency. An
unknown value always fails configuration. The executable links the selected
adapter through the private `wormedit::ui_frontend` target; `wormedit_core`
remains UI-library-free.

## Frontend event harness

See [the frontend event harness guide](frontend-event-harness.md) for windowless
input-to-action tests, owning snapshots, explicit modifier steps, and the
`headless-events` preset used by the existing Linux/GCC CI lane.

## Offline Lua API reference

The application manual includes an LDoc API reference under `manual/lua-api/`.
Build it with `cmake --build build --target lua-api --parallel 2`, or build `manual`
for both books. The `Manual` install component packages the reference, styles,
examples and license notices; `WORMEDIT_INSTALL_MANUAL=OFF` disables both books.
Generation uses pinned LDoc v1.5.0, Penlight 1.14.0, LuaFileSystem 1.8.0 and Lua
5.4.8. The native build-time runner is independent of the target toolchain, so
Windows cross-packages do not need Wine to generate documentation. Lua remains
an optional application feature; no system Lua or LuaRocks is needed for docs.

For disconnected builds, provide checkouts at the revisions in
`cmake/dependencies/ldoc.cmake` using
`FETCHCONTENT_SOURCE_DIR_WORMEDIT_LDOC`,
`FETCHCONTENT_SOURCE_DIR_WORMEDIT_PENLIGHT`, and
`FETCHCONTENT_SOURCE_DIR_WORMEDIT_LFS`, plus `WORMEDIT_LUA_SOURCE_DIR` as above.
Cross-builds may select a native C compiler with `WORMEDIT_HOST_C_COMPILER`.

## Compiled frontend reuse

`wormedit_ui_frontend_common` and its lower-level static libraries compile frontend
implementations once for the application and frontend tests. Add panel implementations to
`WORMEDIT_UI_FRONTEND_COMMON_SOURCES`; link the compiled target from consumers
instead of expanding that source list again. Narrow tests link the lower-level
mesh, renderer, state or other support target directly, keeping their required
build closure bounded. `wormedit::ui_frontend` remains the
header/configuration seam.

Keep consumer-specific implementations on their executables: `components.cpp`
records event-harness icon widgets, `frontend.cpp` has platform menu branches,
and application `frame_timing.cpp` owns the Debug allocation hook. Decoder,
audio-output and scripting variants stay on their existing targets. A platform
port's compiler/link usage requirements must also reach the compiled frontend
targets; executable-only options do not propagate backwards into libraries.

Measure exact redundant Linux compile commands with
`python3 cmake/measure_compile_reuse.py build/compile_commands.json` (or pass
`--root /path/to/checkout` for another checkout's database). Only `-o` and its
output are normalized; feature definitions and include order remain significant.
See [the T-779 measurements](audits/build-target-reuse-2026-10-29.md) for the
baseline, bounded source-edit fanout and verification limits.
