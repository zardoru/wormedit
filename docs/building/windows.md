# Building wormedit for Windows

Windows is built from Linux with MinGW-w64 (headless core and the full application); CI also builds the MSVC headless preset. Shared requirements are in [the main building guide](../building.md).

## Run on Windows

Install Visual Studio Build Tools with **Desktop development with C++** and
a Windows SDK. Install CMake 3.25 or newer on PATH. Restart VS Code,
open the extracted folder and choose **Terminal → Run Task → Build and run wormedit**.
The same task runs from a terminal with `scripts\run-editor.cmd`, which finds the compiler
outside a developer prompt.

## Cross-compiling the headless core for Windows from Linux

The Windows toolchain is likewise compiler-agnostic and works with a MinGW-w64 GCC toolchain or a suitably configured Clang toolchain:

```sh
export WORMEDIT_WINDOWS_C_COMPILER=/path/to/x86_64-w64-mingw32-gcc
export WORMEDIT_WINDOWS_CXX_COMPILER=/path/to/x86_64-w64-mingw32-g++
export WORMEDIT_WINDOWS_RC_COMPILER=/path/to/x86_64-w64-mingw32-windres
export WORMEDIT_WINDOWS_TARGET=x86_64-w64-windows-gnu

cmake --preset windows-cross-headless \
  -DWORMEDIT_NLOHMANN_JSON_SOURCE_DIR=/path/to/nlohmann-json-3.12.0 \
  -DWORMEDIT_CATCH2_SOURCE_DIR=/path/to/Catch2 \
  -DWORMEDIT_LUA_SOURCE_DIR=/path/to/lua-5.4.8
cmake --build --preset windows-cross-headless
```

`WORMEDIT_WINDOWS_RC_COMPILER`, `WORMEDIT_WINDOWS_SYSROOT`, and `WORMEDIT_WINDOWS_TARGET` are optional when the compiler prefix already supplies them. Set `WORMEDIT_CROSS_EMULATOR` to a Wine executable if the build host can run the generated test programs; otherwise execute CTest on Windows and treat the Linux job as a compile gate.

As with Linux cross-builds, enable the full application only after its Windows-target SDL3 GPU, decoder, and packaging dependencies are supplied as target packages/source builds. Host package discovery must never satisfy a Windows dependency.

## Cross-compiling the Windows application from Linux

The `windows-cross` preset builds the real SDL3 GPU application (`wormedit.exe`, Release, GUI subsystem) with
MinGW-w64. The SDL3 source is reused from `build/_deps` when present, zlib is built from source for the
Windows target (`cmake/dependencies/zlib.cmake`). This development preset disables FFmpeg;
the release preset below uses the pinned Windows SDK. Pass `-DWORMEDIT_WINDOWS_CONSOLE=ON`
to keep a console attached for debugging.

```sh
scripts/windows-install.sh <dir> [--run]             # install into a folder, optionally launch under Wine
```

The scripts source `scripts/env-mingw.sh`, which finds `x86_64-w64-mingw32-*` on `PATH` (override with
`MINGW_PREFIX`). The executable links its C++ runtime statically. FFmpeg can also require
`libwinpthread-1.dll`; the SDK script copies that DLL and its notices into the SDK.

For distribution, build the pinned Windows FFmpeg SDK and package the
`windows-cross-release` preset, which enables Lua scripting and requires video playback
and audio metadata support.
For a clean release build, start with no existing `build/windows-cross-release` directory
(move an earlier build aside if needed), then run these commands from the repository root:

```sh
WORMEDIT_BUILD_JOBS=3 scripts/windows-ffmpeg.sh
WORMEDIT_BUILD_JOBS=3 scripts/windows-cross-package.sh
```

The SDK is installed into `build/windows-ffmpeg/prefix`. The package script configures
and builds `build/windows-cross-release`, stages into `build/windows-cross-stage`,
and writes `build/dist/wormedit-1.0.0-rc6-windows-x64.zip` and its SHA-256 sidecar.
Pass an output directory as the package script's first argument to change `build/dist`.
The explicit three-job limit is suitable when sharing the machine with other release lanes.
The package command reconfigures an existing build too; confirm
`WORMEDIT_ENABLE_LUA:BOOL=ON` in `build/windows-cross-release/CMakeCache.txt` before
accepting a release. In a writable copy of the packaged tutorial, follow the manual's
Lua Run/Apply/Undo examples and the `scripts/sv/wobble.lua` recipe with Grid `1/16`;
repeat under a `曲` path so script and module loading are exercised there too.

The SDK script needs curl, tar, make, pkg-config and MinGW-w64. It verifies the source
archive's pinned SHA-256 and builds LGPL shared libraries without external codecs,
network protocols, encoders or command-line programs. Set `WORMEDIT_BUILD_JOBS` to
override the shared-machine default of at most eight jobs. To use another SDK built
with the same source/license layout, set `WORMEDIT_FFMPEG_ROOT` to its prefix.
Only that SDK's pkg-config directory is searched, preventing host FFmpeg discovery.
Before configuring the application, packaging requires the SDK's corresponding source,
license and build-configuration files, verifies `CONFIG_GPL=0` and `CONFIG_NONFREE=0`,
and requires the winpthreads notice when its DLL is present. A failed preflight exits
without building or writing a ZIP.

The package install includes `wormedit.exe`, required runtime DLLs, `assets/`, the offline
manual, license notices and a launch note. Its filename uses `WORMEDIT_VERSION_FULL`;
`BUILD-REVISION.txt` and `BUILD-CHANGES.patch` record the revision and tracked local changes.
Only the `Wormedit` and `Manual` install components are selected: dependency SDK
headers, static libraries and absolute install paths stay out of the release.
The shared notice installer supplies the complete `third-party/` tree, including
the embedded SDL/miniaudio/libotoworm dependencies and static MinGW/GCC runtimes.
FFmpeg's corresponding source archive, license and build configuration are included under
`third-party/ffmpeg`; keep these when redistributing.
Installation resolves DLL imports recursively and fails for missing third-party
dependencies. Before writing a ZIP, packaging rejects host/shared libraries,
static SDK libraries, debug DLLs/PDBs and executables/DLLs that are not x64 PE.
The `.zip.files.txt` sidecar records the installed file inventory.
Extract the entire ZIP before launching; assets and DLLs belong next to the executable.

Release verification is recorded on [T-762](../chart-editor-plan/tasks/release-1-0.md#t-762-build-and-check-the-windows-release-zip-under-wine).
Check the archive's DLLs and notices, then use a fresh temporary Wine prefix inside isolated
Xvfb for the packaged tutorial project, audio, osu!mania export and offline-manual checks.
Inspect the screenshots before recording a pass; Wine windows must stay off the desktop.
For a manual runtime session (requires Wine, Xvfb and xauth), extract outside the
build tree and launch with a disposable prefix; this command keeps the app and
Wine's helper windows on the isolated display:

```sh
wine_work=$(mktemp -d /tmp/wormedit-wine-release.XXXXXX)
unzip -q build/dist/wormedit-1.0.0-rc6-windows-x64.zip -d "$wine_work"
package="$wine_work/wormedit-1.0.0-rc6-windows-x64"
cp -R "$package/manual/fixtures/tutorial" "$wine_work/ascii"
cp -R "$wine_work/ascii" "$wine_work/曲"
xvfb-run -a -s '-screen 0 1440x1000x24 -nolisten tcp' \
  env WINEPREFIX="$wine_work/prefix" WINEARCH=win64 WINEDEBUG=-all \
  bash -c 'wine "$1" "$(winepath -w "$2")"' _ \
    "$package/wormedit.exe" "$wine_work/ascii/tutorial.wormedit"
# After the isolated session and screenshot inspection:
WINEPREFIX="$wine_work/prefix" wineserver -k
rm -rf "$wine_work"
```

Generate the Windows project path inside the same temporary prefix if using
custom drive mappings. Check open, Save As/reopen and export in the `曲` folder
as well as an ASCII path. Playback must produce real nonzero audio; recording
Wine's output from a null-sink monitor verifies PCM without playing it on the
desktop. Test the tutorial's osu!mania output group explicitly and
record any application rejection with its full message. Use Help → User manual
to open the packaged local HTML, keeping its browser on the isolated display.
For the tutorial, create an osu!mania export target in Project and enable
**Flatten BMS branches to the active outcome** before saving the target. This
choice is saved per output group in native schema 25. Export from Compose, then
reimport the resulting `.osu` and check its 16 notes, eight columns and all four
keysounds. Confirm that the output's `assets/` directory contains `keysound-c4.ogg`,
`keysound-e4.ogg`, `keysound-g4.ogg` and `chord.ogg`, and that the `.osu` references
those paths. Repeat under ASCII and `曲` paths; reimport must load all four
keysounds without audio errors and playback must produce finite nonzero PCM.
Round-4 Wine verification passes at `6c3d91f`, resolving the missing exported
audio found in round 3. T-762 records the archive and runtime evidence.
Unicode startup arguments and all four Export footer buttons pass too;
include a direct command-line launch and an Explorer-style wide-character shell
launch with a `曲` path when repeating the release smoke.
For the Help check, set `HKCU\Software\Wine\WineBrowser`'s `Browsers` value in
the temporary prefix to a browser wrapper that uses its own temporary profile
on the same Xvfb display. This avoids the desktop browser's profile/IPC routing.
At a 1000×700 client size, also select **200%** UI scale in Options → Appearance
and click **Apply all**. The dialog must fit, with its footer accessible, and
show **Using 125% to fit this window**. Close and reopen Options to check the
saved preference and the fitted scale together. For scripted Wine resizing,
resize the Win32 client (for example with `SetWindowPos`); changing only its
outer X window can leave Wine's client at its old size.
