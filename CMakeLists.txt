cmake_minimum_required(VERSION 3.28)
project(WD2_TonkaPatch VERSION 0.2.2 LANGUAGES CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "WD2_TonkaPatch requires Windows x64")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
# NVIDIA supplies only the /MT loader. Use its CRT and STL ABI throughout,
# including linked dependencies, while keeping Debug symbols and assertions.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
add_compile_definitions($<$<CONFIG:Debug>:_ITERATOR_DEBUG_LEVEL=0>)
option(TONKAPATCH_WERROR "Treat warnings as errors" OFF)

include(cmake/deps/safetyhook.cmake)
include(cmake/deps/Hooking.Patterns.cmake)
include(cmake/deps/spdlog.cmake)
include(cmake/deps/ngx.cmake)
include(cmake/deps/streamline.cmake)

set(PLUGIN_NAME "${PROJECT_NAME}")
configure_file(src/resources/version.rc.in generated/version.rc @ONLY)
add_library(${PROJECT_NAME} SHARED src/dllmain.cpp src/logger.cpp src/hooks/intro_skip.cpp
    src/dlc/merge.cpp src/dlc/profile.cpp
    src/hooks/flickering.cpp
    src/hooks/background_play.cpp
    src/hooks/cpu_limit.cpp
    src/hooks/impulse_triggers.cpp
    src/hooks/movement.cpp
    src/hooks/hacking.cpp
    src/hooks/steering.cpp
    src/hooks/driving_fov.cpp
    src/hooks/texture_streaming.cpp
    src/hooks/ultrawide.cpp
    src/hooks/anisotropic_filtering.cpp
    src/hooks/flip_model.cpp
    src/hooks/proxy_present.cpp
    src/hooks/streamline_fg.cpp
    src/hooks/dlss_backend.cpp
    src/hooks/dlss_camera.cpp
    src/hooks/dlss.cpp
    src/hooks/collectibles.cpp
    "${CMAKE_BINARY_DIR}/generated/version.rc")
set_target_properties(${PROJECT_NAME} PROPERTIES PREFIX "" SUFFIX ".asi")
target_include_directories(${PROJECT_NAME} PRIVATE src)
target_compile_definitions(${PROJECT_NAME} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
    SPDLOG_WCHAR_FILENAMES PATCH_VERSION="${PROJECT_VERSION}")
target_compile_options(${PROJECT_NAME} PRIVATE /W4 $<$<BOOL:${TONKAPATCH_WERROR}>:/WX>
    $<$<CONFIG:Release>:/Z7>)
target_link_options(${PROJECT_NAME} PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)
target_link_libraries(${PROJECT_NAME} PRIVATE safetyhook HookingPatterns spdlog::spdlog_header_only NGX::SDK d3dcompiler)
target_link_libraries(${PROJECT_NAME} PRIVATE Streamline::Headers dxgi runtimeobject)

add_custom_target(stage_ini ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${PROJECT_NAME}>/streamline"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${STREAMLINE_RUNTIME}
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/streamline"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${DLSS_RUNTIME_DLL}"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/nvngx_dlss.dll"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/${PROJECT_NAME}.ini"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.ini"
    DEPENDS ${PROJECT_NAME} VERBATIM)

set(WD2_ENGINE "" CACHE FILEPATH "Optional Disrupt_64.dll for offline startup tests")
set(WD2_SKY_DIR "" CACHE PATH "Optional directory with stock h2a.dxbc and h3f.dxbc")
if(WD2_SKY_DIR)
    enable_testing()
    add_executable(sky-check tools/sky-check.cpp)
    target_include_directories(sky-check PRIVATE src)
    target_link_libraries(sky-check PRIVATE d3d11)
    set_target_properties(sky-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    foreach(variant IN ITEMS h2a h3f)
        add_test(NAME sky-${variant} COMMAND sky-check "${WD2_SKY_DIR}/${variant}.dxbc")
    endforeach()
endif()
if(WD2_ENGINE)
    enable_testing()
    add_executable(af-check tools/af-check.cpp)
    add_executable(dlc-check tools/dlc-check.cpp src/dlc/merge.cpp src/dlc/profile.cpp)
    target_link_libraries(dlc-check PRIVATE runtimeobject)
    target_include_directories(dlc-check PRIVATE src)
    target_compile_definitions(dlc-check PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    set_target_properties(dlc-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    add_test(NAME dlc-merge COMMAND dlc-check)
    add_executable(movement-check tools/movement-check.cpp)
    target_include_directories(movement-check PRIVATE src)
    set_target_properties(movement-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    add_test(NAME movement-policy COMMAND movement-check)
    add_executable(driving-fov-check tools/driving-fov-check.cpp)
    target_include_directories(driving-fov-check PRIVATE src)
    set_target_properties(driving-fov-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    add_test(NAME driving-fov-policy COMMAND driving-fov-check)
    add_executable(texture-check tools/texture-check.cpp)
    target_include_directories(texture-check PRIVATE src)
    set_target_properties(texture-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    add_test(NAME texture-policy COMMAND texture-check)
    add_executable(triggers-check tools/triggers-check.cpp)
    target_include_directories(triggers-check PRIVATE src)
    set_target_properties(triggers-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    add_test(NAME triggers-policy COMMAND triggers-check)
    target_include_directories(af-check PRIVATE src)
    target_link_libraries(af-check PRIVATE d3d11)
    set_target_properties(af-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    add_test(NAME af-policy COMMAND af-check)
    add_executable(startup-check tools/startup-check.cpp)
    set_target_properties(startup-check PROPERTIES OUTPUT_NAME WatchDogs2
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/checks")
    foreach(mode IN ITEMS protected protected-late)
        add_test(NAME intro-${mode} COMMAND startup-check
            "$<TARGET_FILE:${PROJECT_NAME}>" "${WD2_ENGINE}" ${mode})
    endforeach()
    set(local_bin "$<TARGET_FILE_DIR:startup-check>/startup-bin")
    add_test(NAME intro-launcher-present COMMAND "${local_bin}/WatchDogs2.exe"
        "$<TARGET_FILE:${PROJECT_NAME}>" "${WD2_ENGINE}" early -eac_launcher)
    add_custom_target(startup-fixtures ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${local_bin}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:startup-check>" "${local_bin}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${DLSS_RUNTIME_DLL}" "${local_bin}/nvngx_dlss.dll"
        DEPENDS startup-check ${PROJECT_NAME} VERBATIM)
    foreach(mode IN ITEMS early loaded disabled mismatch silent)
        add_test(NAME intro-${mode} COMMAND "${local_bin}/WatchDogs2.exe"
            "$<TARGET_FILE:${PROJECT_NAME}>" "${WD2_ENGINE}" ${mode})
    endforeach()
    foreach(mode IN ITEMS movement-only movement-mismatch
                          hacking-only hacking-mismatch
                          walking-only walking-mismatch walking-invalid
                          camera-only camera-invalid camera-mismatch
                          driving-fov-only driving-fov-mismatch
                          center-only center-mismatch
                          pacing-only pacing-mismatch pacing-invalid
                          steering-only steering-mismatch steering-invalid
                          ultrawide-only ultrawide-mismatch
                          dlc-only
                          background-only background-mismatch
                          cpu-only cpu-delay cpu-invalid cpu-sparse cpu-small
                          triggers-only triggers-mismatch triggers-zero
                          af-only af-mismatch flip-only flip-mismatch collectibles-only gnomes-only
                          dlss-only dlss-mismatch fg fg-mismatch fg-no-flip fg-no-dlss)
        add_test(NAME ${mode} COMMAND "${local_bin}/WatchDogs2.exe"
            "$<TARGET_FILE:${PROJECT_NAME}>" "${WD2_ENGINE}" ${mode})
    endforeach()
endif()
