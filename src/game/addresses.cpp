#include "game/addresses.hpp"
#include "win32/image.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstring>
#include <emmintrin.h>
#include <vector>

namespace {
    struct Pattern {
        struct Literal {
            size_t index;
            BYTE   value;
        };
        std::vector<Literal> literals;
        size_t               length {};

        bool parse(std::string_view bytes) {
            while (!bytes.empty()) {
                const auto end   = bytes.find(' ');
                const auto token = bytes.substr(0, end);
                if (token != "?") {
                    BYTE value {};
                    auto last   = token.data() + token.size();
                    auto result = std::from_chars(token.data(), last, value, 16);
                    if (token.size() != 2 || result.ec != std::errc {} || result.ptr != last)
                        return false;
                    literals.push_back({length, value});
                }
                ++length;
                if (end == bytes.npos)
                    break;
                bytes.remove_prefix(end + 1);
            }
            return literals.size() >= 2;
        }

        bool matches(const BYTE *p) const {
            for (auto [index, value] : literals)
                if (p[index] != value)
                    return false;
            return true;
        }

        // Filter 16 possible starts at once. The final load stays within the readable span.
        bool scan(BYTE *begin, BYTE *end, BYTE *&hit) const {
            if (static_cast<size_t>(end - begin) < length)
                return true;
            auto      *limit  = end - length + 1;
            const auto filter = [](const BYTE *p, Literal byte) {
                auto data = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + byte.index));
                return _mm_cmpeq_epi8(data, _mm_set1_epi8(static_cast<char>(byte.value)));
            };
            const auto accept = [&](BYTE *p) {
                if (!matches(p))
                    return true;
                if (hit)
                    return false;
                hit = p;
                return true;
            };
            while (limit - begin >= 16) {
                const auto mask =
                    _mm_and_si128(filter(begin, literals.front()), filter(begin, literals.back()));
                auto bits = static_cast<unsigned>(_mm_movemask_epi8(mask));
                for (; bits; bits &= bits - 1)
                    if (!accept(begin + std::countr_zero(bits)))
                        return false;
                begin += 16;
            }
            for (; begin < limit; ++begin)
                if (!accept(begin))
                    return false;
            return true;
        }
    };
} // namespace

BYTE *game::find(HMODULE engine, Site site) {
    Pattern pattern;
    if (!engine || !pattern.parse(site.bytes) || site.offset >= pattern.length)
        return nullptr;
    auto *base = reinterpret_cast<BYTE *>(engine);
    auto *dos  = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    auto *nt   = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    // Disrupt splits code across sections with different names and permissions
    // on each storefront. Count matches across the entire executable image.
    BYTE *hit = nullptr;
    auto *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const auto start = section->VirtualAddress;
        const auto size  = section->Misc.VirtualSize;
        if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
            continue;
        if (start >= nt->OptionalHeader.SizeOfImage ||
            size > nt->OptionalHeader.SizeOfImage - start)
            return nullptr;
        auto *begin = base + start;
        auto *end   = begin + size;
        for (auto *p = begin; p < end;) {
            MEMORY_BASIC_INFORMATION region {};
            if (!VirtualQuery(p, &region, sizeof region))
                return nullptr;
            auto *next =
                (std::min)(end, static_cast<BYTE *>(region.BaseAddress) + region.RegionSize);
            constexpr DWORD readableCode = PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                           PAGE_EXECUTE_WRITECOPY;
            if (region.State != MEM_COMMIT || !(region.Protect & readableCode) ||
                (region.Protect & PAGE_GUARD)) {
                if (!pattern.scan(begin, p, hit))
                    return nullptr;
                begin = next;
            }
            p = next;
        }
        if (!pattern.scan(begin, end, hit))
            return nullptr;
    }
    return hit ? hit + site.offset : nullptr;
}

void **game::import_slot(HMODULE engine, Site site) {
    // Follow E8 rel32 -> FF 25 [rip+disp32]. Check both destinations before
    // touching them; never follow a replacement thunk out of Disrupt.
    auto *call = find(engine, site);
    if (!call) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(engine);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(engine);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    const auto inside = [&](const BYTE *p, size_t length) {
        const auto size = nt->OptionalHeader.SizeOfImage;
        return length <= size && reinterpret_cast<uintptr_t>(p) - base <= size - length &&
               win32::readable(p, length);
    };
    const auto relative = [](const BYTE *end) {
        int32_t disp;
        std::memcpy(&disp, end - sizeof(disp), sizeof(disp));
        return reinterpret_cast<BYTE *>(reinterpret_cast<uintptr_t>(end) + disp);
    };
    if (!inside(call, 5) || *call != 0xe8) return nullptr;
    auto *thunk = relative(call + 5);
    if (!inside(thunk, 6) || thunk[0] != 0xff || thunk[1] != 0x25) return nullptr;
    auto *slot = relative(thunk + 6);
    if (!inside(slot, sizeof(void *)) || reinterpret_cast<uintptr_t>(slot) % alignof(void *)) return nullptr;
    return reinterpret_cast<void **>(slot);
}
