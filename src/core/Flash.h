#pragma once
// Strings that live in flash on the board and in plain memory on the host.
//
// On the ESP8266 a string literal lands in .rodata, which is DRAM: every effect
// name, parameter key, label and option list would be paid for in heap, whether
// that effect is ever shown or not. Wrapped in FSTR() it goes to flash instead,
// and the catalogue costs flash, not heap. See docs/adr/0004-flash-strings.md.
//
// Flash on the ESP8266 can only be read with aligned 32-bit loads; a byte load
// from it is a LoadStoreError exception. A Flash string is therefore a distinct
// type, not a const char*: it cannot be handed to strcmp() or printf() by
// accident, and everything that reads it goes through at()/equals()/compare(),
// which use pgm_read_byte. Network code turns it into the Arduino
// `const __FlashStringHelper*`, which String, ArduinoJson and Settings read
// correctly.
//
// No Arduino here: <sys/pgmspace.h> is newlib's, part of the toolchain. On the
// host (tests, simulator) the whole mechanism degrades to plain pointers.

#include <stddef.h>
#include <stdint.h>

#include <type_traits>

#if defined(ESP8266)
#include <sys/pgmspace.h>
#define CORE_PROGMEM PROGMEM
#define CORE_PSTR(s) PSTR(s)
#define CORE_READ_BYTE(p) pgm_read_byte(p)
#else
#define CORE_PROGMEM
#define CORE_PSTR(s) (s)
#define CORE_READ_BYTE(p) (*reinterpret_cast<const uint8_t*>(p))
#endif

namespace core
{
    class Flash
    {
    public:
        constexpr Flash() = default;
        // Explicit, so a plain literal (which would stay in DRAM) does not
        // convert silently: FSTR("...") is the way in.
        explicit constexpr Flash(const char* p) : p_(p) {}

        // The raw address, for consumers that know it may point into flash:
        // pgm_read_*, __FlashStringHelper, or the host where it is plain memory.
        [[nodiscard]] constexpr const char* ptr() const { return p_; }
        [[nodiscard]] constexpr bool empty() const { return p_ == nullptr; }

        [[nodiscard]] uint8_t at(size_t i) const { return CORE_READ_BYTE(p_ + i); }

        [[nodiscard]] size_t length() const
        {
            size_t n = 0;
            if (p_ != nullptr)
                while (at(n) != 0) ++n;
            return n;
        }

        // Into a RAM buffer, truncated and always terminated: for printf-style
        // consumers, which read their %s arguments with byte loads.
        size_t copyTo(char* out, size_t cap) const
        {
            if (cap == 0) return 0;
            size_t n = 0;
            if (p_ != nullptr)
                for (uint8_t c = at(0); c != 0 && n + 1 < cap; c = at(++n)) out[n] = char(c);
            out[n] = 0;
            return n;
        }

        // Against a string in RAM - a name that came over MQTT, say.
        [[nodiscard]] bool equals(const char* ram) const
        {
            if (p_ == nullptr || ram == nullptr) return false;
            for (size_t i = 0;; ++i)
            {
                const uint8_t c = at(i);
                if (c != uint8_t(ram[i])) return false;
                if (c == 0) return true;
            }
        }

        // strcmp() between two flash strings; byte order, which for UTF-8 is
        // code point order, so Cyrillic names sort alphabetically (bar ё).
        [[nodiscard]] int compare(Flash other) const
        {
            for (size_t i = 0;; ++i)
            {
                const uint8_t a = at(i);
                const uint8_t b = other.at(i);
                if (a != b || a == 0) return int(a) - int(b);
            }
        }

    private:
        const char* p_ = nullptr;
    };

    // A volatile 32-bit load: GCC must not narrow it to a byte or half-word
    // load (it may for a plain one), which would fault on flash.
    template <typename T>
    T flashRead(const T& field)
    {
        // A pointer is 8 bytes on the host; on the board both are 4.
        static_assert(sizeof(T) == sizeof(uint32_t) || sizeof(T) == sizeof(void*),
                      "flash is read in aligned 32-bit words");
        return *static_cast<const volatile T*>(&field);
    }

    // A field of a constant struct that lives in flash: declared as a T, but
    // takes a whole word there and is loaded as one. A number reads as an int,
    // which is what arithmetic makes of a T anyway - as a T, GCC calls a plain
    // `a * font.height` ambiguous.
    template <typename T>
    struct FlashField
    {
        static constexpr bool kPointer = std::is_pointer_v<T>;
        std::conditional_t<kPointer, T, uint32_t> word;

        // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions)
        constexpr operator std::conditional_t<kPointer, T, int>() const
        {
            if (__builtin_is_constant_evaluated()) return T(word); // an array size
            return T(flashRead(word));
        }
    };

    // FNV-1a, 32 bit. The settings database keys effect parameters by
    // hash("<effect>.<param>") and the lamp persists its effect by
    // hash("<effect>"); the hash is streamed, so the effect's id is exactly the
    // prefix state of its parameters' keys and existing keys stay valid.
    constexpr uint32_t kFnvBasis = 2166136261u;
    constexpr uint32_t kFnvPrime = 16777619u;

    constexpr uint32_t fnv1a(const char* s, uint32_t h = kFnvBasis)
    {
        while (*s != 0)
        {
            h ^= uint8_t(*s++);
            h *= kFnvPrime;
        }
        return h;
    }

    inline uint32_t fnv1a(Flash s, uint32_t h = kFnvBasis)
    {
        for (size_t i = 0;; ++i)
        {
            const uint8_t c = s.at(i);
            if (c == 0) return h;
            h ^= c;
            h *= kFnvPrime;
        }
    }
}

// A string literal placed in flash, as a core::Flash. Works anywhere,
// including a default member initializer: PSTR() is a statement expression,
// which GCC refuses outside a function body, so it is wrapped in a lambda.
#define FSTR(s) (::core::Flash([]() -> const char* { return CORE_PSTR(s); }()))
