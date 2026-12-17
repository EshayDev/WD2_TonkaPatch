#pragma once

#include "image.hpp"

namespace win32 {
    // Called during DLL_PROCESS_ATTACH. Inspect the embedded Authenticode
    // directory without running the DLL or loading trust providers under
    // the loader lock. Invalid or untrusted signatures still count as present.
    inline bool unsigned_dbdata(const wchar_t *path) noexcept {
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        HANDLE image = CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE_NO_EXECUTE,
                                          0, 0, nullptr);
        CloseHandle(file);
        if (!image) return false;
        const auto *base = static_cast<const BYTE *>(MapViewOfFile(image, FILE_MAP_READ, 0, 0, 0));
        CloseHandle(image);
        if (!base) return false;

        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
        bool absent = false;
        if (readable(nt, sizeof(*nt)) && nt->Signature == IMAGE_NT_SIGNATURE &&
            nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
            (nt->FileHeader.Characteristics & IMAGE_FILE_DLL) &&
            nt->FileHeader.SizeOfOptionalHeader >= sizeof(IMAGE_OPTIONAL_HEADER64) &&
            nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
            nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_SECURITY) {
            const auto &cert = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
            absent = !cert.VirtualAddress && !cert.Size;
        }
        UnmapViewOfFile(base);
        return absent;
    }
}
