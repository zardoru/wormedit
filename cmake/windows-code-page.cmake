# Our text is UTF-8, file names included. MSVC's std::filesystem turns a path into a std::string in
# the code page of the system, and throws for a name such as 曲.wav that this has no character for.
# The manifest makes UTF-8 the code page of the program (Windows 10 1903 and newer). MinGW's
# library always uses UTF-8 there.
function(wormedit_use_utf8_code_page target)
    if(MSVC)
        target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/packaging/windows/utf8-code-page.manifest")
    endif()
endfunction()
