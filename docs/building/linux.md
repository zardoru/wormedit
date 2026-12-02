# Building wormedit on Linux

Platform notes for Linux. Shared requirements (compiler pairs, versions, headless build, offline dependency sources) are in [the main building guide](../building.md).

## Crash backtraces on Linux and macOS

The application installs fatal-signal and C++ termination handlers before SDL
initialization. Run a Debug build from a terminal to retain file and line
information in the executable and see the backtrace on standard error after
`SIGABRT`, `SIGSEGV`, `SIGILL`, `SIGFPE`, or `SIGBUS`. An unhandled C++ exception
also prints its message. The handler restores the signal's default termination
behavior, so the operating system's core-dump policy still applies. Stack
unwinding after severe memory corruption is best effort.

On Linux, an executable `+0x...` offset in the output can be resolved with
`addr2line -C -f -e build/wormedit 0x...`. On macOS, keep the matching
executable and dSYM to symbolize a crash with `atos` or `lldb`.

## Cross-compiling the headless core for Linux

The generic toolchain does not assume GCC versus Clang or a particular SDK. Set at least the two compiler paths:

```sh
export WORMEDIT_LINUX_C_COMPILER=/path/to/linux-cc
export WORMEDIT_LINUX_CXX_COMPILER=/path/to/linux-c++
export WORMEDIT_LINUX_SYSROOT=/path/to/linux-sysroot
export WORMEDIT_LINUX_TARGET=x86_64-unknown-linux-gnu

cmake --preset linux-cross-headless \
  -DWORMEDIT_NLOHMANN_JSON_SOURCE_DIR=/path/to/nlohmann-json-3.12.0 \
  -DWORMEDIT_CATCH2_SOURCE_DIR=/path/to/Catch2 \
  -DWORMEDIT_LUA_SOURCE_DIR=/path/to/lua-5.4.8
cmake --build --preset linux-cross-headless
```

`WORMEDIT_LINUX_SYSROOT` and `WORMEDIT_LINUX_TARGET` are optional when the compiler already encodes them. To execute discovered tests on the build host, set `WORMEDIT_CROSS_EMULATOR` to a compatible emulator before configuration. Otherwise copy the build tree/test executables to the Linux target and run CTest there; compilation remains a useful cross-build gate but is not reported as a runtime pass.

The full application cross-build will receive a separate preset after SDL3 GPU, audio decoder, and packaging dependencies have target-side discovery rules. This avoids accidentally linking host libraries into a Linux artifact.

## Linux AppImage release

On an x86_64 Linux host with Docker (no host linuxdeploy/appimagetool required):

```sh
git submodule update --init
scripts/linux-appimage.sh [output-dir]     # default: build/dist; at most 3 jobs
```

The script builds a Release application, Lua, both offline manuals and an LGPL
FFmpeg inside the digest-pinned Ubuntu 22.04 container in
`packaging/linux/Dockerfile`. Runtime requirements are **x86_64, glibc 2.35 or
newer**, an X11 or Wayland session, and a working Vulkan driver (the same GPU
requirements as the native application). Graphics drivers and glibc stay on the
host; linuxdeploy's excludelist plus explicit GL/Vulkan exclusions keep them out
of the image. GCC 14 provides the application’s C++23 library features; its C++ runtime is bundled.
The container enables `WORMEDIT_WARNINGS_AS_ERRORS=ON` with the shared policy in
`cmake/warnings.cmake`: GCC's optimizer-dependent `maybe-uninitialized` and
`array-bounds` diagnostics remain visible and non-fatal. Targets using this policy
treat other enabled warnings as errors (see `packaging/linux/README.md`). Test
older distributions separately; building against this floor does not prove every
desktop/driver combination.

CMake, linuxdeploy, appimagetool, the AppImage runtime and FFmpeg use fixed release
URLs with recorded SHA-256 checks. The runtime is supplied to appimagetool so it
cannot silently fetch a moving release. Ubuntu/PPA security updates remain
allowed; this is not a bit-reproducible package lock. All builds, including
FFmpeg and SquashFS compression, use at most three jobs. Set
`WORMEDIT_BUILD_JOBS=1|2|3` to reduce the application/compression count; the cached
FFmpeg SDK build uses three. The reusable build directory is
`build/linux-appimage`; delete it for a fresh application build.

The filename uses `WORMEDIT_VERSION` from the container's configured `config.h`,
including a pre-release suffix when configured. The output includes a SHA-256
sidecar, installed file inventory and an `ldd` dependency report. Unresolved
libraries or GPL/nonfree FFmpeg settings abort packaging. Assets, fonts,
`manual/index.html`, Lua reference and `third-party/` notices stay beside the
executable under `usr/bin/` inside the image. FFmpeg's source archive, license and
build configuration are included; keep them when redistributing. For a custom
native FFmpeg SDK install, set `WORMEDIT_FFMPEG_NOTICES_DIR` to that same notice
layout; system zlib can use `WORMEDIT_ZLIB_NOTICE_FILE`.

```sh
chmod +x wormedit-*-x86_64.AppImage
./wormedit-<version>-x86_64.AppImage
./wormedit-<version>-x86_64.AppImage --appimage-extract-and-run
```

The second launch supports systems without usable FUSE. For inspection,
`--appimage-extract` writes `squashfs-root/` in the current directory. Run release
smokes only inside isolated Xvfb: open a copied manual fixture, play it, export a
chart and open Help → User manual; inspect captures before claiming success.
`packaging/linux/wormedit.png` is the single replaceable placeholder for owner art.
