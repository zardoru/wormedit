# Build-time helpers. The compiler cache and fast linker never change what is built; they are on
# by default when found and can be switched off for debugging the toolchain. The last two options
# are off by default and on in the `dev` preset, so CI's other builds still catch missing includes.
option(WORMEDIT_USE_CCACHE "Wrap compiles with ccache or sccache when installed" ON)
option(WORMEDIT_FAST_LINKER "Link with lld or mold on native Linux builds when installed" ON)

if(WORMEDIT_USE_CCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER AND NOT MSVC)
    find_program(WORMEDIT_CCACHE NAMES ccache sccache)
    if(WORMEDIT_CCACHE)
        set(wormedit_launcher "${WORMEDIT_CCACHE}")
        # Hash paths relative to the checkout, so git worktrees share cached objects, and accept
        # precompiled headers. ccache reads KEY=VALUE arguments; sccache and old ccache do not.
        set(wormedit_ccache_settings
            "base_dir=${CMAKE_SOURCE_DIR}" absolute_paths_in_stderr=true
            sloppiness=pch_defines,time_macros,include_file_mtime,include_file_ctime)
        execute_process(
            COMMAND "${WORMEDIT_CCACHE}" ${wormedit_ccache_settings} "${CMAKE_CXX_COMPILER}" --version
            RESULT_VARIABLE wormedit_ccache_settings_result OUTPUT_QUIET ERROR_QUIET)
        if(wormedit_ccache_settings_result EQUAL 0)
            list(APPEND wormedit_launcher ${wormedit_ccache_settings})
        endif()
        set(CMAKE_C_COMPILER_LAUNCHER "${wormedit_launcher}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${wormedit_launcher}")
        message(STATUS "Compiler cache: ${WORMEDIT_CCACHE}")
    endif()
endif()

# The test executables are hundreds of MB in Debug (GNU ld takes ~20 s per relink, lld ~3 s).
if(WORMEDIT_FAST_LINKER AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING
        AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-fuse-ld=")
    include(CheckLinkerFlag)
    foreach(linker IN ITEMS lld mold)
        check_linker_flag(CXX "-fuse-ld=${linker}" WORMEDIT_LINKER_${linker}_WORKS)
        if(WORMEDIT_LINKER_${linker}_WORKS)
            add_link_options("-fuse-ld=${linker}")
            message(STATUS "Linker: ${linker}")
            break()
        endif()
    endforeach()
endif()

option(WORMEDIT_PRECOMPILE_HEADERS "Precompile the headers most sources share" OFF)
option(WORMEDIT_UNOPTIMIZED_TESTS "Compile test executables' own sources without optimization" OFF)

# The library headers under test are listed only when at least half the target already reaches
# them: editing a listed header recompiles the whole target. Angle brackets keep checkout paths
# out of the generated header, which lets worktrees share it through ccache.
set(wormedit_pch_std
    <algorithm> <array> <atomic> <charconv> <chrono> <cmath> <compare> <cstddef> <cstdint>
    <cstdio> <cstdlib> <cstring> <expected> <filesystem> <format> <fstream> <functional>
    <iterator> <limits> <map> <memory> <mutex> <numeric> <optional> <ranges> <set>
    <source_location> <span> <sstream> <string> <string_view> <thread> <tuple> <type_traits>
    <unordered_map> <unordered_set> <utility> <variant> <vector>)
set(wormedit_pch_core
    <wormedit/core/command.h> <wormedit/core/document.h>)
set(wormedit_pch_audio
    <wormedit/core/document.h> <wormedit/core/timing.h> <wormedit/audio/transport.h>)
set(wormedit_pch_sys ${wormedit_pch_core}
    <wormedit/core/interaction_state.h> <wormedit/core/notifications.h>
    <wormedit/core/timing.h> <wormedit/core/workspace.h> <wormedit/audio/transport.h>
    <wormedit/audio/waveform.h> <ui/frontend/compose.h>)
set(wormedit_pch_frontend <ui/frontend/compose.h>)
set(wormedit_pch_tests
    <catch2/catch_test_macros.hpp> <catch2/generators/catch_generators.hpp>)

# wormedit_precompile_headers(target group...): groups are the wormedit_pch_<group> lists above.
function(wormedit_precompile_headers target)
    if(NOT WORMEDIT_PRECOMPILE_HEADERS)
        return()
    endif()
    set(headers ${wormedit_pch_std})
    foreach(group IN LISTS ARGN)
        list(APPEND headers ${wormedit_pch_${group}})
    endforeach()
    list(REMOVE_DUPLICATES headers)
    list(TRANSFORM headers REPLACE "^(.*)>$" "$<$<COMPILE_LANGUAGE:CXX>:\\1$<ANGLE-R>>")
    target_precompile_headers(${target} PRIVATE ${headers})
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
        # ccache needs a header image that does not change with file times.
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-Xclang -fno-pch-timestamp>")
    endif()
endfunction()
