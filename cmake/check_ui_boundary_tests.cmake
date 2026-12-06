cmake_minimum_required(VERSION 3.20)

set(fixture_root "${CMAKE_CURRENT_BINARY_DIR}/ui-boundary-guard-fixtures")
set(checker "${CMAKE_CURRENT_LIST_DIR}/check_ui_boundary.cmake")

# Extra arguments are (path content) pairs written beside the checked source, so transitive
# cases can route an include through other first-party headers.
function(check_boundary_case name source content rejected diagnostic)
    set(root "${fixture_root}/${name}")
    file(REMOVE_RECURSE "${root}")
    set(files "${source}" "${content}" ${ARGN})
    while(files)
        list(POP_FRONT files path text)
        get_filename_component(directory "${root}/${path}" DIRECTORY)
        file(MAKE_DIRECTORY "${directory}")
        file(WRITE "${root}/${path}" "${text}")
    endwhile()
    # A real target makes the relative escape case independent of include spelling.
    file(MAKE_DIRECTORY "${root}/src/core")
    file(WRITE "${root}/src/core/private_state.h" "// Domain state\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DWORMEDIT_SOURCE_ROOT=${root}" -P "${checker}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(rejected)
        if(status EQUAL 0 OR NOT "${output}${errors}" MATCHES "${diagnostic}")
            message(FATAL_ERROR "${name}: expected rejection (${diagnostic}), got ${status}: ${output}${errors}")
        endif()
    elseif(NOT status EQUAL 0)
        message(FATAL_ERROR "${name}: valid vocabulary rejected: ${output}${errors}")
    endif()
    file(REMOVE_RECURSE "${root}")
endfunction()

foreach(domain IN ITEMS core audio formats persistence)
    check_boundary_case("private-${domain}" "src/${domain}/internal/private.h"
        "#include <nuklear.h>\n" TRUE "UI toolkit types or includes")
endforeach()
foreach(header IN ITEMS document command interaction_types)
    check_boundary_case("frontend-${header}" "src/ui/frontend/private.h"
        "#include <wormedit/core/${header}.h>\n" TRUE "Non-vocabulary imports")
endforeach()
check_boundary_case(frontend-relative src/ui/frontend/private.h
    "#include \"../../core/private_state.h\"\n" TRUE "Non-vocabulary imports")
check_boundary_case(frontend-vocabulary src/ui/frontend/private.h
    "#include <wormedit/core/vocabulary.h>\n#include <wormedit/core/position_types.h>\n#include <vector>\n"
    FALSE "")
check_boundary_case(frontend-umbrella src/ui/frontend.h
    "#include \"frontend/project.h\"\n" TRUE "The frontend umbrella is retired")
check_boundary_case(nuklear-document src/ui/nuklear/private.h
    "#include <wormedit/core/document.h>\n" TRUE "reached core model")
check_boundary_case(nuklear-command src/ui/nuklear/private.h
    "#include \"wormedit/core/command_journal.h\"\n" TRUE "reached core model")
check_boundary_case(nuklear-interaction src/ui/nuklear/private.h
    "#include <wormedit/core/interaction_state.h>\n" TRUE "reached core model")
check_boundary_case(nuklear-relative-history src/ui/nuklear/private.h
    "#include \"../../core/selection_history.h\"\n" TRUE "reached core model")
check_boundary_case(nuklear-persistence src/ui/nuklear/private.h
    "#include <wormedit/persistence/command_journal.h>\n" TRUE "reached core model")
check_boundary_case(nuklear-vocabulary src/ui/nuklear/private.h
    "#include <wormedit/core/vocabulary.h>\n#include <wormedit/core/rational.h>\n#include <vector>\n"
    FALSE "")
check_boundary_case(nuklear-transitive-core src/ui/nuklear/private.h
    "#include <wormedit/core/sound_value.h>\n" TRUE
    "private.h: wormedit/core/document.h <- include/wormedit/core/sound_value.h"
    include/wormedit/core/sound_value.h "#include <wormedit/core/document.h>\n")
check_boundary_case(nuklear-transitive-sys src/ui/nuklear/private.cpp
    "#include \"sys/compose/helper.h\"\n" TRUE
    "interaction_cursor_pose.h <- include/wormedit/core/axis.h <- src/sys/compose/helper.h"
    src/sys/compose/helper.h "#include <wormedit/core/axis.h>\n"
    include/wormedit/core/axis.h "#include <wormedit/core/interaction_cursor_pose.h>\n")
check_boundary_case(frontend-transitive-vocabulary src/ui/frontend/private.h
    "#include <wormedit/core/vocabulary.h>\n" TRUE
    "include/wormedit/core/history.h <- include/wormedit/core/vocabulary.h"
    include/wormedit/core/vocabulary.h "#include \"history.h\"\n"
    include/wormedit/core/history.h "// History\n")
check_boundary_case(nuklear-transitive-clean src/ui/nuklear/private.h
    "#include \"ui/nuklear/a.h\"\n" FALSE ""
    src/ui/nuklear/a.h "#include \"b.h\"\n#include <wormedit/core/rational.h>\n"
    src/ui/nuklear/b.h "#include \"a.h\"\n#include <vector>\n"
    include/wormedit/core/rational.h "#include <cstdint>\n")
message(STATUS "Frontend boundary guard: retired umbrella, private toolkit, domain import, relative escape and vocabulary cases pass; Nuklear direct and transitive model-header cases pass")
