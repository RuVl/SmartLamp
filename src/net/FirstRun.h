#pragma once
// Whose password the lamp uses, and how a new one is made. No Arduino here, so
// the rule that matters most - an update never changes the password of a lamp
// that is already in use - is checked by host tests (test/test_first_run).

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "core/Flash.h"

namespace net::firstrun
{
    // Lower case, so a phone needs no Shift; and only characters that stay
    // apart in the 6x10 font on 16 LEDs (at least eight pixels between any
    // two) and in the head of whoever types them: no 0/o, 1/l/i, 5/s, 6/b,
    // 8/3, 9/g, r/p, u/v, c/o, e/a, z/2.
    inline const char kLetters[] CORE_PROGMEM = "adfhkmptwxy2347";
    constexpr uint8_t kLetterCount = sizeof(kLetters) - 1;
    // 47 bits. WPA2 takes eight characters, but 31 bits are guessed in minutes
    // from a recorded handshake, and the panel behind this password holds the
    // home WiFi's.
    constexpr uint8_t kPasswordLength = 12;
    constexpr uint8_t kGroup = 4;

    // `random` gives 32 random bits a call. out[kPasswordLength + 1].
    template <typename Random>
    void makePassword(char* out, Random&& random)
    {
        // Values past the last whole multiple are thrown away: a plain
        // remainder would favour the first letters.
        constexpr uint8_t limit = uint8_t(256 / kLetterCount * kLetterCount);
        uint8_t n = 0;
        while (n < kPasswordLength)
        {
            uint32_t bits = random();
            for (uint8_t i = 0; i < 4 && n < kPasswordLength; ++i, bits >>= 8)
                if (uint8_t(bits) < limit) out[n++] = char(CORE_READ_BYTE(&kLetters[uint8_t(bits) % kLetterCount]));
        }
        out[n] = 0;
    }

    // For reading off the matrix: "k7mt ax3w hdfk". Only what the lamp made up;
    // a gap in the owner's own password would be read as a space of theirs.
    // out[64 + kPasswordLength / kGroup].
    inline void grouped(char* out, const char* pass)
    {
        const size_t n = strlen(pass);
        bool made = n == kPasswordLength;
        for (size_t i = 0; i < n && made; ++i)
        {
            made = false;
            for (uint8_t k = 0; k < kLetterCount; ++k)
                if (char(CORE_READ_BYTE(&kLetters[k])) == pass[i]) made = true;
        }
        for (size_t i = 0; i < n && i < 63; ++i)
        {
            if (made && i != 0 && i % kGroup == 0) *out++ = ' ';
            *out++ = pass[i];
        }
        *out = 0;
    }

    // For some milliseconds, on a clock that wraps. May be asked with a time from
    // before it was set: everything in one round of loop() uses the time the
    // round began. To be cleared when it is over, or it is on again 25 days later.
    struct Until
    {
        uint32_t from = 0, length = 0;

        void set(uint32_t now, uint32_t ms) { from = now, length = ms; }
        [[nodiscard]] bool active(uint32_t now) const { return length != 0 && int32_t(now - from) < int32_t(length); }
    };

    enum class Lamp : uint8_t
    {
        Known, // its access point password is in the database
        Used, // set up by firmware that did not store one: keep what it used
        New, // nothing was ever saved: make a password and show it
    };

    // `nothingSaved`: the database was empty when it was opened, before
    // anything wrote a default into it. Any key at all means somebody has run
    // this lamp, and then it is not ours to change its password.
    constexpr Lamp judge(bool nothingSaved, bool hasPassword)
    {
        return hasPassword ? Lamp::Known : nothingSaved ? Lamp::New : Lamp::Used;
    }

    // WPA2: 8 to 63 characters; an open network has none.
    inline bool validPassword(const char* p)
    {
        const size_t n = strlen(p);
        return n == 0 || (n >= 8 && n <= 63);
    }

    // The access point password of a used lamp: what its previous firmware
    // gave the SDK, which keeps it in flash - that firmware may have been built
    // with a secrets.ini this one has not - else the one compiled in.
    inline const char* keptPassword(const char* fromSdk, const char* compiled)
    {
        return fromSdk != nullptr && fromSdk[0] != 0 && validPassword(fromSdk) ? fromSdk : compiled;
    }

    // The password of a build without secrets.ini is in the public repository.
    // (A literal and not an array: the build's own copies are the same string.)
    inline const char* publicPassword() { return "smartlamp"; }

    // Then it protects nothing, and a new lamp makes its own. Whoever builds with
    // a password of their own gets that one, on new lamps too.
    inline bool isPublic(const char* compiled) { return strcmp(compiled, publicPassword()) == 0; }

    // What ArduinoOTA asks for: the builder's own password, else the lamp's.
    // nullptr: neither is a secret, so it must not listen at all; the panel's
    // firmware upload remains.
    inline const char* otaPassword(const char* compiled, const char* lamp)
    {
        if (compiled[0] != 0 && !isPublic(compiled)) return compiled;
        if (lamp[0] != 0 && !isPublic(lamp)) return lamp;
        return nullptr;
    }
}
