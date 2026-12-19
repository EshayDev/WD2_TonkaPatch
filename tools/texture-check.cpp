#include "hooks/texture_streaming.hpp"

using namespace hooks::texture_streaming;

int main() {
    static_assert(parse(L"1") == 1 && parse(L"5") == 5 && parse(L"2") == 2);
    static_assert(parse(L"0") == 2 && parse(L"6") == 2 && parse(L"3x") == 2 && parse(L"") == 2);
    static_assert(driving(8) && driving(0x43) && !driving(2) && !driving(0x6E));
    constexpr unsigned size = 2 * 1024 * 1024;
    for (unsigned limit = 1; limit <= 5; ++limit) {
        Batch batch;
        for (unsigned i = 0; i < limit; ++i) {
            batch.observe(true, size);
            batch.observe(true, size);
            if (batch.finish(limit, i, 24, true) != (i + 1 == limit)) return 1;
        }
    }
    Batch mixed;
    mixed.observe(false, size);
    mixed.observe(true, size - 1);
    if (mixed.finish(1, 0, 8, true)) return 2;
    mixed.observe(true, size);
    if (mixed.finish(1, 1, 25, true) || mixed.finish(1, 2, 8, true)) return 3;
    mixed.observe(true, size);
    if (mixed.finish(1, 3, 8, false)) return 4;
    mixed.observe(true, size);
    if (mixed.finish(1, 5, 8, true)) return 5;
    return 0;
}
