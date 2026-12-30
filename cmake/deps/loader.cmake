include_guard(GLOBAL)

set(UAL_DIR "${CMAKE_BINARY_DIR}/_deps/ual-10.1.4-x64")
download_pinned(
    "https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/download/v10.1.4/Ultimate-ASI-Loader-NoPDB_x64.zip"
    "${UAL_DIR}.zip" d16e0fccf13b92c07baf41ef5b3394a085a03027f07186a1fc44085c574ca461)
file(ARCHIVE_EXTRACT INPUT "${UAL_DIR}.zip" DESTINATION "${UAL_DIR}" PATTERNS dinput8.dll)
set(ASI_LOADER "${UAL_DIR}/dinput8.dll")
