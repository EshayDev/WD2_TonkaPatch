include_guard(GLOBAL)

# Use headers and signed x64 release DLLs from the same pinned SDK.
set(STREAMLINE_TAG "v2.14.16")
set(STREAMLINE_DIR "${CMAKE_BINARY_DIR}/_deps/streamline-${STREAMLINE_TAG}")
set(archive "streamline-sdk-${STREAMLINE_TAG}.zip")
set(zip "${CMAKE_BINARY_DIR}/_deps/${archive}")
file(DOWNLOAD
    "https://github.com/NVIDIA-RTX/Streamline/releases/download/${STREAMLINE_TAG}/${archive}"
    "${zip}" TLS_VERIFY ON
    EXPECTED_HASH SHA256=32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b)

set(STREAMLINE_RUNTIME)
set(files license.txt "include/*.h" bin/x64/reflex.license.txt bin/x64/nvngx_dlss.license.txt)
foreach(name IN ITEMS sl.interposer sl.common sl.pcl sl.reflex sl.dlss_g nvngx_dlssg)
    list(APPEND files "bin/x64/${name}.dll")
    list(APPEND STREAMLINE_RUNTIME "${STREAMLINE_DIR}/bin/x64/${name}.dll")
endforeach()
file(ARCHIVE_EXTRACT INPUT "${zip}" DESTINATION "${STREAMLINE_DIR}" PATTERNS ${files})

# sl_pcl.h aliases std::to_underlying (a function template) as a type under
# C++23, which does not compile; use its own fallback instead. The patched copy
# goes into a separate include directory so the hashed originals stay intact.
set(STREAMLINE_INCLUDE "${STREAMLINE_DIR}/patched")
file(MAKE_DIRECTORY "${STREAMLINE_INCLUDE}")
file(GLOB _sl_headers "${STREAMLINE_DIR}/include/*.h")
foreach(header IN LISTS _sl_headers)
    get_filename_component(name "${header}" NAME)
    if(name STREQUAL "sl_pcl.h")
        file(READ "${header}" text)
        string(REPLACE "#if __cplusplus == 202302L" "#if 0 // TonkaPatch: C++23 alias does not compile"
            text "${text}")
        file(WRITE "${STREAMLINE_DIR}/sl_pcl.patched.h" "${text}")
        set(header "${STREAMLINE_DIR}/sl_pcl.patched.h")
    endif()
    configure_file("${header}" "${STREAMLINE_INCLUDE}/${name}" COPYONLY)
endforeach()

add_library(Streamline::Headers INTERFACE IMPORTED GLOBAL)
set_target_properties(Streamline::Headers PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${STREAMLINE_INCLUDE}"
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${STREAMLINE_INCLUDE}"
)
set(STREAMLINE_LICENSE "${STREAMLINE_DIR}/license.txt" CACHE INTERNAL "")
