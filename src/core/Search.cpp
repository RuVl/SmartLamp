#include "Search.h"

#include "Font.h"

namespace core
{
    namespace
    {
        // Effect names are short; a longer query cannot match any of them.
        constexpr uint8_t kMaxChars = 40;

        // 16 bits: names and queries are Cyrillic and Latin, and the arrays
        // below live on the panel callback's 5 KB stack.
        uint16_t fold(uint32_t c)
        {
            if (c > 0xFFFF) return 0xFFFD;
            if (c >= 'A' && c <= 'Z') return uint16_t(c + 32);
            if (c >= 0x410 && c <= 0x42F) c += 32; // А..Я -> а..я
            if (c == 0x401 || c == 0x451) return 0x435; // Ё, ё -> е
            return uint16_t(c);
        }

        // Folded code points of s, at most kMaxChars; returns the count, or
        // kMaxChars + 1 when s is longer.
        uint8_t decode(const char* s, uint16_t* out)
        {
            uint8_t n = 0;
            for (uint32_t c = utf8Next(s); c != 0; c = utf8Next(s))
            {
                if (n == kMaxChars) return kMaxChars + 1;
                out[n++] = fold(c);
            }
            return n;
        }
    }

    bool nameContains(const char* name, const char* query)
    {
        if (name == nullptr || query == nullptr) return false;
        uint16_t q[kMaxChars];
        uint8_t qn = decode(query, q);
        if (qn > kMaxChars) return false;
        uint8_t first = 0;
        while (first < qn && q[first] == ' ') ++first;
        // A query cut to its buffer may end in half a letter.
        while (qn > first && (q[qn - 1] == ' ' || q[qn - 1] == 0xFFFD)) --qn;
        if (qn == first) return false;

        uint16_t s[kMaxChars];
        const uint8_t sn = decode(name, s);
        const uint8_t len = uint8_t(qn - first);
        if (sn > kMaxChars || len > sn) return false;
        for (uint8_t i = 0; i + len <= sn; ++i)
        {
            uint8_t k = 0;
            while (k < len && s[i + k] == q[first + k]) ++k;
            if (k == len) return true;
        }
        return false;
    }

    const EffectInfo* findEffect(const char* query, const EffectInfo* after)
    {
        const uint16_t n = Registry::count();
        const EffectInfo* e = after;
        for (uint16_t i = 0; i < n; ++i)
        {
            e = Registry::next(e);
            char name[kMaxChars * 2 + 1];
            e->name().copyTo(name, sizeof(name));
            if (nameContains(name, query)) return e;
        }
        return nullptr;
    }
}
