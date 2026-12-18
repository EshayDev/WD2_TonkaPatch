#pragma once
#include <windows.h>

// Load only the provider named by the pack beside its manifest.
// The host owns the strings for the duration of the call.
namespace tt {
    using ProviderLog = void (*)(const char *);
    using PrepareV1 = bool (*)(const wchar_t *folder, const wchar_t *ini, ProviderLog log);
    using ActivateV1 = bool (*)(HMODULE engine, ProviderLog log);
}
