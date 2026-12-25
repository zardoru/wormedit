cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED WORMEDIT_SOURCE_ROOT)
    message(FATAL_ERROR "WORMEDIT_SOURCE_ROOT is required")
endif()

set(retired_frontend_umbrella "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend.h")
if(EXISTS "${retired_frontend_umbrella}" OR IS_SYMLINK "${retired_frontend_umbrella}")
    message(FATAL_ERROR "The frontend umbrella is retired. Include the specific frontend contract headers.")
endif()

file(GLOB_RECURSE protected_sources
    "${WORMEDIT_SOURCE_ROOT}/include/wormedit/core/*.h"
    "${WORMEDIT_SOURCE_ROOT}/include/wormedit/audio/*.h"
    "${WORMEDIT_SOURCE_ROOT}/include/wormedit/formats/*.h"
    "${WORMEDIT_SOURCE_ROOT}/include/wormedit/persistence/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/core/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/core/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/audio/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/audio/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/formats/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/formats/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/persistence/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/persistence/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/application/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/application/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/editor/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/editor/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/field/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/field/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/sys/app/main.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend/*.cpp"
)

set(violations "")
foreach(source IN LISTS protected_sources)
    file(STRINGS "${source}" lines)
    foreach(line IN LISTS lines)
        string(TOLOWER "${line}" lower_line)
        if(lower_line MATCHES "^[ \t]*#[ \t]*include.*(nuklear|imgui|clay)" OR
           line MATCHES "(^|[^A-Za-z0-9_])(nk_context|nk_[a-z0-9_]+|ImGui::|Clay_[A-Za-z0-9_]+)([^A-Za-z0-9_]|$)")
            list(APPEND violations "${source}")
            break()
        endif()
    endforeach()
endforeach()

if(violations)
    list(JOIN violations "\n  " formatted)
    message(FATAL_ERROR
        "UI toolkit types or includes crossed the frontend boundary:\n  ${formatted}"
    )
endif()

# The frontend contract may import shared value vocabulary, never model/history,
# application services or backend implementation headers. New shared contracts
# require an explicit seam review here; a new name is not implicitly vocabulary.
set(shared_frontend_headers
    wormedit/core/export_audio.h
    wormedit/core/generator_types.h
    wormedit/core/geometry.h
    wormedit/core/id.h
    wormedit/core/indirect.h # Boxed-slice value wrapper.
    wormedit/core/lane_order.h # Pure key-position queries, no layout or document dependencies.
    wormedit/core/metadata_inheritance_types.h
    wormedit/core/metadata_limits.h
    wormedit/core/midi_division_types.h # Which notes of a MIDI file to record, without the file or its notes.
    wormedit/core/osu_hitsample.h
    wormedit/core/position_types.h
    wormedit/core/preview_mix.h
    wormedit/core/resource_vocabulary.h
    wormedit/core/shortcut_vocabulary.h
    wormedit/core/timing_edit_policy.h
    wormedit/core/timing_links_types.h
    wormedit/core/ui_layout_preferences.h
    wormedit/core/visual_layout.h
    wormedit/core/vocabulary.h
)
file(GLOB_RECURSE frontend_sources
    "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend/*.cpp")
set(violations "")
foreach(source IN LISTS frontend_sources)
    get_filename_component(source_dir "${source}" DIRECTORY)
    file(STRINGS "${source}" includes REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]")
    foreach(line IN LISTS includes)
        string(REGEX MATCH "include[ \t]*[<\"]([^>\"]+)[>\"]" matched "${line}")
        set(header "${CMAKE_MATCH_1}")
        if(header IN_LIST shared_frontend_headers)
            continue()
        endif()
        if(header MATCHES "^wormedit/")
            list(APPEND violations "${source}: ${header}")
            continue()
        endif()
        # Resolve first-party quoted/project paths as well as canonical includes,
        # so ../core and src/sys escape paths cannot bypass the direct seam.
        foreach(candidate IN ITEMS "${source_dir}/${header}"
                "${WORMEDIT_SOURCE_ROOT}/src/${header}"
                "${WORMEDIT_SOURCE_ROOT}/include/${header}")
            if(EXISTS "${candidate}")
                file(REAL_PATH "${candidate}" resolved)
                file(RELATIVE_PATH local "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend" "${resolved}")
                if(local MATCHES "^\\.\\./" OR IS_ABSOLUTE "${local}")
                    list(APPEND violations "${source}: ${header}")
                endif()
                break()
            endif()
        endforeach()
    endforeach()
endforeach()
if(violations)
    list(JOIN violations "\n  " formatted)
    message(FATAL_ERROR "Non-vocabulary imports crossed the frontend boundary:\n  ${formatted}")
endif()

# The Nuklear renderer and the frontend contract consume view/action types and shared vocabulary.
# They may not reach the model, command, history or interaction headers, either directly or
# through any first-party header they include (a core value header or a sys helper that pulls
# document.h in counts the same as including document.h).
set(model_header_pattern
    "^(document|document_[a-z_]+|command|command_[a-z_]+|interaction|interaction_[a-z_]+|history|history_[a-z_]+|selection_history)\\.h$")

function(is_model_header header out_var)
    set(model FALSE)
    # Matches wormedit/core/..., core/... and relative escapes such as ../../core/....
    # Persistence (journal, autosave, recovery, native storage) is model-side too.
    if(header MATCHES "(^|/)persistence/")
        set(model TRUE)
    elseif(header MATCHES "(^|/)core/")
        get_filename_component(leaf "${header}" NAME)
        if(leaf MATCHES "${model_header_pattern}")
            set(model TRUE)
        endif()
    endif()
    set(${out_var} ${model} PARENT_SCOPE)
endfunction()

# Sets out_var to the include chain from `source` to the first model header it reaches, or to
# "" when it reaches none. Results are memoized per file; a file met again while its own
# includes are being walked (an include cycle) counts as clean for that walk.
function(find_model_include source out_var)
    get_property(known GLOBAL PROPERTY "wormedit_model_path:${source}" SET)
    if(known)
        get_property(found GLOBAL PROPERTY "wormedit_model_path:${source}")
        set(${out_var} "${found}" PARENT_SCOPE)
        return()
    endif()
    set_property(GLOBAL PROPERTY "wormedit_model_path:${source}" "")
    get_filename_component(source_dir "${source}" DIRECTORY)
    file(STRINGS "${source}" includes REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]")
    set(found "")
    foreach(line IN LISTS includes)
        string(REGEX MATCH "include[ \t]*[<\"]([^>\"]+)[>\"]" matched "${line}")
        set(header "${CMAKE_MATCH_1}")
        is_model_header("${header}" model)
        if(model)
            set(found "${header}")
            break()
        endif()
        foreach(candidate IN ITEMS "${source_dir}/${header}"
                "${WORMEDIT_SOURCE_ROOT}/src/${header}"
                "${WORMEDIT_SOURCE_ROOT}/include/${header}")
            if(EXISTS "${candidate}" AND NOT IS_DIRECTORY "${candidate}")
                file(REAL_PATH "${candidate}" resolved)
                file(RELATIVE_PATH local "${WORMEDIT_SOURCE_ROOT}" "${resolved}")
                # A quoted sibling include inside core ("history.h") is judged by where it lands.
                is_model_header("${local}" model)
                if(model)
                    set(found "${local}")
                else()
                    find_model_include("${resolved}" nested)
                    if(nested)
                        set(found "${nested} <- ${local}")
                    endif()
                endif()
                break()
            endif()
        endforeach()
        if(found)
            break()
        endif()
    endforeach()
    set_property(GLOBAL PROPERTY "wormedit_model_path:${source}" "${found}")
    set(${out_var} "${found}" PARENT_SCOPE)
endfunction()

file(GLOB_RECURSE presentation_sources
    "${WORMEDIT_SOURCE_ROOT}/src/ui/nuklear/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/nuklear/*.h"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend/*.cpp"
    "${WORMEDIT_SOURCE_ROOT}/src/ui/frontend/*.h")
set(violations "")
foreach(source IN LISTS presentation_sources)
    file(REAL_PATH "${source}" resolved)
    find_model_include("${resolved}" chain)
    if(chain)
        file(RELATIVE_PATH local "${WORMEDIT_SOURCE_ROOT}" "${resolved}")
        list(APPEND violations "${local}: ${chain}")
    endif()
endforeach()
if(violations)
    list(JOIN violations "\n  " formatted)
    message(FATAL_ERROR
        "Nuklear or the frontend contract reached core model, command, history or interaction headers:\n  ${formatted}")
endif()
