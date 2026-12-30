# miniz 3.1.2, MIT. Writes the .osz archives that Open in osu! hands over.
set(WORMEDIT_MINIZ_SOURCE_DIR "" CACHE PATH "Path to the miniz 3.1.2 release sources")

if(TARGET wormedit::miniz)
    return()
endif()

if(WORMEDIT_MINIZ_SOURCE_DIR)
    if(NOT EXISTS "${WORMEDIT_MINIZ_SOURCE_DIR}/miniz.c" OR
       NOT EXISTS "${WORMEDIT_MINIZ_SOURCE_DIR}/LICENSE")
        message(FATAL_ERROR "WORMEDIT_MINIZ_SOURCE_DIR must contain miniz.c, miniz.h and LICENSE")
    endif()
    set(wormedit_miniz_source_dir "${WORMEDIT_MINIZ_SOURCE_DIR}")
else()
    FetchContent_Declare(
        wormedit_miniz_source
        URL https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip
        URL_HASH SHA256=f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a
        SOURCE_SUBDIR __wormedit_dependency_source_only
    )
    FetchContent_MakeAvailable(wormedit_miniz_source)
    set(wormedit_miniz_source_dir "${wormedit_miniz_source_SOURCE_DIR}")
endif()

add_library(wormedit_miniz STATIC "${wormedit_miniz_source_dir}/miniz.c")
add_library(wormedit::miniz ALIAS wormedit_miniz)
target_include_directories(wormedit_miniz SYSTEM PUBLIC "${wormedit_miniz_source_dir}")
# FFmpeg and curl may bring the real zlib.
target_compile_definitions(wormedit_miniz PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
# miniz's large-file path calls ftello/fseeko, which glibc hides under strict -std=c17.
set_target_properties(wormedit_miniz PROPERTIES C_EXTENSIONS ON)
