// Effects that take the lamp down, for tools/guard_emu.py (env d1_mini_crash).
// Only ever for the emulator: a real lamp with this in it restarts for good,
// except when its crash guard works - which is what is being tried here.
//
// How to crash is a word in flash that the script changes in the finished
// image, so that one build serves all the scenarios.

#include <Arduino.h>
#include <FastLED.h>

#include "app/Keys.h"
#include "core/Registry.h"
#include "hal/Storage.h"

namespace
{
    enum Mode : uint32_t { Quiet, Render, Constructor, Begin, Abort, Stack, NoMemory, Hang, Restart };

    // "PROBE!!!", then the mode.
    const uint32_t kProbe[] PROGMEM = {0x424F5250, 0x21212145, Quiet};
    uint32_t mode() { return *const_cast<const volatile uint32_t*>(&kProbe[2]); }

    void illegal() { __asm__ __volatile__("ill"); }

    __attribute__((noinline)) uint32_t deeper(uint32_t n)
    {
        volatile uint8_t frame[256];
        for (uint32_t i = 0; i < sizeof(frame); ++i) frame[i] = uint8_t(n + i);
        return n == 0 ? 0 : deeper(n - 1) + frame[n];
    }

    // What the owner chose: it is saved, and crashes.
    class Culprit final : public core::Effect
    {
    public:
        Culprit() { if (mode() == Constructor) illegal(); }

        void begin(core::Frame&) override { if (mode() == Begin) illegal(); }

        void render(core::Frame& f, uint16_t) override
        {
            f.fill(CRGB(0, 0, 40));
            switch (mode())
            {
            case Render: illegal(); break;
            case Abort: abort();
            case Stack: sum_ += deeper(20); break; // 4 KB is all loop() has
            case NoMemory: sum_ += *new uint8_t[60000]; break;
            case Hang: while (true) {}
            case Restart: ESP.restart(); break;
            default: break;
            }
        }

    private:
        volatile uint32_t sum_ = 0;
    };

    // First in the catalogue, so a lamp with empty settings starts with it: it
    // makes the choice and restarts, the way a person and the panel would.
    class Chooser final : public core::Effect
    {
    public:
        void render(core::Frame&, uint16_t) override
        {
            hal::storage().setInt(app::keys::kEffect, int32_t(core::fnv1a("Виновник")));
            hal::storage().flush();
            ESP.restart();
        }
    };
}

REGISTER_EFFECT(Chooser, "А выбор", Light)
REGISTER_EFFECT(Culprit, "Виновник", Light)
