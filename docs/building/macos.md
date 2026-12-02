# Building wormedit on macOS

Shared requirements are in [the main building guide](../building.md). Crash-backtrace notes for macOS are in [the Linux page](linux.md#crash-backtraces-on-linux-and-macos).

## macOS owner-verification bundle (unsigned)

Run this on a real Mac, in a native arm64 terminal on Apple Silicon or x86_64
terminal on Intel. This lane stages the build; macOS launch/audio/export remain
unverified until the owner completes the checklist below. CI's macOS job builds
only the headless preset; commit `ba2ce77` fixes native C++ compatibility but does
not establish that the GUI bundle works.

Install current Xcode Command Line Tools with `xcode-select --install` (finish
the installer before continuing), install [Homebrew](https://brew.sh/), then:

```sh
brew install cmake ninja pkgconf asciidoctor python ffmpeg
git submodule update --init --recursive
scripts/macos-package.sh
# Optional output directory and version override (empty suffix for a final release):
# scripts/macos-package.sh build/dist -DWORMEDIT_VERSION_SUFFIX=-rc4
```

CMake must be at least 4.2 (libotoworm's requirement). The script probes the
selected Apple compiler/SDK for C++23 `std::expected`; update Xcode/CLT if it fails.
It uses `xcrun` for C, C++ and Objective-C++, and needs network access for pinned
FetchContent dependencies on the first build. SDL3 is compiled from this project's
pinned source with Metal support, not Homebrew SDL. Lua 5.4.8 and Ogg/Vorbis are
pinned source builds; miniaudio/stb are pinned dependencies. Lua/LuaRocks, SDL3,
and libiconv Homebrew packages are unnecessary: zlib and iconv resolve from the
macOS SDK. FFmpeg is discovered using pkg-config with `brew --prefix ffmpeg` and
`brew --prefix` (both `/opt/homebrew` and `/usr/local` work).

The build lives in `build/macos-release-<arch>`, uses three jobs by default
(`WORMEDIT_BUILD_JOBS` overrides), and enables Lua, audio, images, FFmpeg video
and the offline manual. Installation selects the `Wormedit` and `Manual`
components, excluding dependency SDK headers/libraries and their absolute paths.
The minimum deployment target defaults to the build
Mac's macOS major/minor version. `WORMEDIT_MACOS_DEPLOYMENT_TARGET` can override
it, but an older target requires compatible SDK and Homebrew libraries and needs
separate verification on that OS. This is a single-architecture build, with no
claim of compatibility with older Macs or macOS versions.

Output is `build/dist/Wormedit-<full-version>-macos-<arch>.zip` and a SHA-256
sidecar. The full version is `WORMEDIT_VERSION_FULL` (`1.0.0-rc4`); both plist version fields stay
numeric (`1.0.0`). The archive contains `Wormedit.app`; it has an ad-hoc signature, with no
Developer ID, notarization, hardened runtime or entitlements. The script signs
nested libraries after rewriting paths and verifies the complete signature.
It writes revision, tracked local changes, macOS/compiler details and a complete
`otool -L` listing into `Contents/Resources/BUILD-*.txt` (changes use `.patch`).

The bundle uses `Contents/MacOS/Wormedit`, `Contents/Frameworks` for recursive
non-system dylibs, and `Contents/Resources` for `assets/`, `manual/` and notices.
[SDL_GetBasePath](https://wiki.libsdl.org/SDL3/SDL_GetBasePath) returns Resources
inside an app bundle; the plist explicitly selects that behavior. Fonts and UI
themes in `frontend.cpp`, field themes loaded from that same theme root,
hitsound playback/export in `application.cpp`, and the offline Help menu all
use this base. Project media stays relative to the project; preferences use
SDL's user preference directory. External-player `<apppath>` expansion also uses
SDL's base (Resources in this bundle); configure an external player's executable
with its own absolute path. Nothing depends on the Finder working directory.

[BundleUtilities](https://cmake.org/cmake/help/latest/module/BundleUtilities.html)
copies dependencies recursively and rewrites install names. A separate audit
rejects residual rpaths, unresolved references, absolute non-system dependencies,
escaping symlinks and missing CPU slices before making the ZIP. Do not replace
system `/usr/lib` or `/System/Library` dependencies with Homebrew copies.
The placeholder W icon is generated with the macOS SDK by
`packaging/macos/generate-icon.swift`; replace that one generator with owner art,
then delete `build/macos-release-<arch>/macos-icon` and rebuild to refresh it.

Third-party notices come from the shared `cmake/third-party-notices.cmake`, installed into
`Wormedit.app/Contents/Resources/third-party` under the `Wormedit` component; the package
script refuses to archive without them. zlib is the operating system's `/usr/lib/libz.dylib`, which is not bundled, so it needs no notice. The script sets `WORMEDIT_FFMPEG_LOCAL_ONLY=ON`: Homebrew FFmpeg has no redistribution notices, so the bundle carries `third-party/ffmpeg/FFmpeg-LOCAL-ONLY.txt` instead. Pass `-DWORMEDIT_FFMPEG_LOCAL_ONLY=OFF -DWORMEDIT_FFMPEG_NOTICES_DIR=<dir>` for a redistributable build. Homebrew's [FFmpeg formula](https://formulae.brew.sh/formula/ffmpeg) enables
GPL components. This command produces a local owner-verification build, not an
LGPL-only release artifact. Public redistribution needs the matching notices,
source/compliance materials for its actual recursive dependency set, or a
separately prepared LGPL FFmpeg SDK; the Windows SDK is not a macOS SDK.

### macOS owner checklist and Gatekeeper first open

Record macOS version, CPU, build revision, archive SHA-256, and pass/fail for each
item. Keep `build/macos-release-<arch>/macos-dependencies.txt` with the report.

1. Run the commands above from the integrated RC checkout. Confirm the archive's
   full RC version and numeric plist version, no missing-resource/path audit
   errors, and a successful `codesign --verify --deep --strict` in the log.
2. Extract the ZIP into a fresh folder whose name contains spaces (for example
   `~/Desktop/Wormedit RC Test`). Inspect Contents/Resources for fonts, UI and
   field themes, hitsounds, manual (including Lua API), license notices and build
   records. Recheck the extracted signature:
   `codesign --verify --deep --strict --verbose=2 "$HOME/Desktop/Wormedit RC Test/Wormedit.app"`.
3. Move the extracted app to `/Applications` or another directory outside the
   checkout. Launch it from Finder with no terminal environment. Prefer a Mac
   without Homebrew for this relocation check; do not rename/remove Homebrew on
   your working machine. Verify no missing-dylib or missing-font/theme errors.
4. A local build may have no quarantine attribute. For a downloaded/quarantined
   copy, Gatekeeper can block this ad-hoc signed app. Try right-click **Open**;
   if current macOS requires it, use Apple's
   [System Settings → Privacy & Security → Open Anyway](https://support.apple.com/en-us/102445)
   flow, then confirm Open. For this trusted owner build only, an
   alternative is `xattr -dr com.apple.quarantine "/Applications/Wormedit.app"`.
   Do not disable Gatekeeper globally. Rejection by `spctl` is expected without
   notarization and is not a signature-integrity failure.
5. Open a copied manual fixture project from
   `Wormedit.app/Contents/Resources/manual/fixtures` (copy the whole fixture
   directory to a writable location first). Check Compose, switch UI/field
   themes, and verify readable Latin/Japanese fonts without fallback warnings.
6. Play and pause a chart with audio; check keysounds, bundled default hitsounds
   and the metronome. Import an MP3/Ogg and a small video to exercise FFmpeg;
   record any audio/device/decoder error. Save/reopen a native project copy.
7. Export an osu!mania output group to a writable folder. Reopen the `.osu`
   output and confirm its chart and copied audio resources. Export preview audio
   with default hitsounds and confirm they are audible.
8. Use **Help → User Manual** while offline. Confirm the local HTML opens in the
   browser, screenshots/fixture links work, and the Lua API reference opens.
9. On a Retina display, resize/maximize the window, change UI scale, and move it
   between displays if available. Check sharp text, pointer alignment, scrolling
   and dialogs. Exercise native menu bar File/Edit/View/Playback/Help, Command
   shortcuts, enabled states, window close and Command-Q; check About's version.
   To compare the fallback menu, fully quit and run from a terminal with
   `WORMEDIT_IN_WINDOW_MENU=1 "/Applications/Wormedit.app/Contents/MacOS/Wormedit"`.
10. **STOP:** return the completed checklist and build records to the release
    coordinator. Until these checks pass, label macOS as staged, not verified.
