# Exits 0 when the build directory's cache enables tests, judged by CMake's own `if()` rules
# (ON, TRUE, YES, Y, any non-zero number...). Usage: cmake -DWORMEDIT_BUILD_DIR=<dir> -P <this file>
if(NOT WORMEDIT_BUILD_DIR)
    message(FATAL_ERROR "pass -DWORMEDIT_BUILD_DIR=<build directory>")
endif()
load_cache("${WORMEDIT_BUILD_DIR}" READ_WITH_PREFIX cached_ BUILD_TESTING)
if(NOT cached_BUILD_TESTING)
    message(FATAL_ERROR "BUILD_TESTING is not enabled")
endif()
