include_guard(GLOBAL)

# Use the Windows trust store even with MinGW CMake. Verify each download
# before replacing the cached file.
function(download_pinned url dest sha256)
    if(EXISTS "${dest}")
        file(SHA256 "${dest}" have)
        if(have STREQUAL sha256)
            return()
        endif()
    endif()
    message(STATUS "Downloading ${url}")
    execute_process(COMMAND "$ENV{SystemRoot}/System32/curl.exe" -fsSL --retry 3 --create-dirs
        --output "${dest}.tmp" "${url}" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${dest}.tmp" have)
    if(NOT have STREQUAL sha256)
        message(FATAL_ERROR "Unexpected SHA256 for ${url}: ${have}")
    endif()
    file(RENAME "${dest}.tmp" "${dest}")
endfunction()

function(download_sdk url dir)
    foreach(entry IN LISTS ARGN)
        string(REPLACE "|" ";" parts "${entry}")
        list(GET parts 0 path)
        list(GET parts 1 sha256)
        download_pinned("${url}/${path}" "${dir}/${path}" "${sha256}")
    endforeach()
endfunction()
