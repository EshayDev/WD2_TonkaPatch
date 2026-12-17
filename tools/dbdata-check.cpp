#include "win32/dbdata.hpp"

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) return 1;
    if (!win32::unsigned_dbdata(argv[1])) return 2;
    if (win32::unsigned_dbdata(argv[2])) return 3;
    if (win32::unsigned_dbdata(argv[0])) return 4; // An unsigned EXE is not a DLL.
    if (win32::unsigned_dbdata(L"")) return 5;
    if (win32::unsigned_dbdata(L".")) return 6;
    return 0;
}
