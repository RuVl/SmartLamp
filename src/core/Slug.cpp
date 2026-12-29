#include "Slug.h"

#include <stdint.h>

#include "Flash.h"

namespace core
{
    namespace
    {
        // а..я, U+0430..U+044F. The hard and the soft sign say nothing.
        constexpr char kLatin[32][5] CORE_PROGMEM = {
            "a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p",
            "r", "s", "t", "u", "f", "h", "ts", "ch", "sh", "sch", "", "y", "", "e", "yu", "ya"
        };

        constexpr bool plain(char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        }

        bool fits(const char* s, size_t cap)
        {
            size_t n = 0;
            for (; s[n] != 0; ++n)
                if (n == kAddressMax || (!plain(s[n]) && s[n] != '-')) return false;
            return n != 0 && n < cap;
        }

        // The code point at s, which is moved past it; 0 for a broken sequence.
        // Only two-byte ones matter here, the rest is a separator anyway.
        uint16_t next(const char*& s)
        {
            const uint8_t lead = uint8_t(*s++);
            if (lead < 0x80) return lead;
            uint8_t tail = 0;
            uint16_t point = lead & 0x1F;
            for (; (uint8_t(*s) & 0xC0) == 0x80; ++s, ++tail) point = uint16_t(point << 6 | (uint8_t(*s) & 0x3F));
            return tail == 1 && lead >= 0xC2 && lead < 0xE0 ? point : 0;
        }
    }

    size_t slug(char* dst, size_t cap, const char* name)
    {
        if (cap == 0) return 0;
        size_t n = 0;
        if (name == nullptr) name = "";
        if (fits(name, cap))
        {
            for (; name[n] != 0; ++n) dst[n] = name[n];
            dst[n] = 0;
            return n;
        }

        const size_t room = cap - 1 < kSlugMax ? cap - 1 : kSlugMax;
        bool gap = false;
        while (*name != 0)
        {
            uint16_t c = next(name);
            char part[5] = {};
            uint8_t len = 0;
            if (c < 0x80 && plain(char(c)))
            {
                part[len++] = char(c);
            }
            else
            {
                if (c == 0x0401 || c == 0x0451) c -= c == 0x0401 ? 0x0401 - 0x0415 : 0x0451 - 0x0435; // Ё, ё
                const bool capital = c >= 0x0410 && c < 0x0430;
                if (capital) c += 0x20;
                if (c < 0x0430 || c > 0x044F)
                {
                    gap = true;
                    continue;
                }
                len = uint8_t(Flash(kLatin[c - 0x0430]).copyTo(part, sizeof(part)));
                if (capital && len != 0) part[0] = char(part[0] - 'a' + 'A');
            }
            if (len == 0) continue;
            // Whole letters only, and no '-' at either end.
            const bool dash = gap && n != 0;
            if (n + dash + len > room) break;
            if (dash) dst[n++] = '-';
            gap = false;
            for (uint8_t i = 0; i < len; ++i) dst[n++] = part[i];
        }
        dst[n] = 0;
        return n;
    }
}
