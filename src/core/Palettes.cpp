#include "Palettes.h"

#include <stddef.h>

namespace core
{
    // In flash, like every other option string (docs/adr/0004-flash-strings.md).
    const char kPaletteOptions[] CORE_PROGMEM =
        "Радуга;Вечеринка;Океан;Лава;Облака;Лес;Огонь;Лёд;Сияние;Закат;Неон;Глубина;Сакура;Тёплый свет";

    namespace
    {
        // Our own palettes are written as gradient stops, which is how one
        // thinks about them, and sampled into 16 entries at compile time -
        // the result is a TProgmemRGBPalette16 like FastLED's built-ins.
        struct Stop
        {
            uint8_t pos;
            uint32_t rgb;
        };

        struct Pal16
        {
            uint32_t e[16];
        };

        constexpr uint32_t channel(uint32_t rgb, uint8_t shift) { return (rgb >> shift) & 0xFF; }

        // A linear palette puts its first stop in entry 0 and its last in entry
        // 15, which PaletteRef reads without wrap. A cyclic one samples at
        // i * 16, so the step from entry 15 back to 0 continues the loop; its
        // last stop must repeat the first.
        template <size_t N>
        constexpr Pal16 gradient(const Stop (&s)[N], bool cyclic)
        {
            Pal16 p{};
            for (uint8_t i = 0; i < 16; ++i)
            {
                const uint16_t pos = uint16_t(cyclic ? i * 16 : i * 17);
                size_t k = 0;
                while (k + 2 < N && s[k + 1].pos < pos) ++k;
                const uint16_t span = uint16_t(s[k + 1].pos - s[k].pos);
                const uint16_t t = span == 0 ? 0 : uint16_t(((pos - s[k].pos) * 256) / span);
                uint32_t rgb = 0;
                for (uint8_t sh = 0; sh <= 16; sh += 8)
                {
                    const int32_t a = int32_t(channel(s[k].rgb, sh));
                    const int32_t b = int32_t(channel(s[k + 1].rgb, sh));
                    const int32_t v = a + (((b - a) * int32_t(t)) + 128) / 256;
                    rgb |= uint32_t(v) << sh;
                }
                p.e[i] = rgb;
            }
            return p;
        }

        alignas(4) const Pal16 kIce FL_PROGMEM = gradient(
            {{0, 0x000000}, {80, 0x001040}, {150, 0x0050FF}, {210, 0x40C0FF}, {255, 0xE0F8FF}}, false);

        // Northern lights: mostly green, sliding through teal into violet.
        alignas(4) const Pal16 kAurora FL_PROGMEM = gradient(
            {{0, 0x00FF40}, {70, 0x00C080}, {120, 0x0040FF}, {170, 0x8000FF}, {210, 0xFF00A0}, {255, 0x00FF40}},
            true);

        alignas(4) const Pal16 kSunset FL_PROGMEM = gradient(
            {{0, 0x100030}, {70, 0x80005A}, {130, 0xFF2010}, {190, 0xFF7000}, {255, 0xFFD040}}, false);

        alignas(4) const Pal16 kNeon FL_PROGMEM = gradient(
            {{0, 0xFF0080}, {64, 0x9000FF}, {128, 0x00E0FF}, {192, 0x20FF60}, {255, 0xFF0080}}, true);

        // Deep water, Pacifica-like: near black to teal to foam.
        alignas(4) const Pal16 kDeep FL_PROGMEM = gradient(
            {{0, 0x000510}, {90, 0x002060}, {160, 0x0070A0}, {220, 0x20D0C0}, {255, 0xC0FFF0}}, false);

        alignas(4) const Pal16 kSakura FL_PROGMEM = gradient(
            {{0, 0xFF5080}, {85, 0xFFC0D0}, {170, 0xC02060}, {255, 0xFF5080}}, true);

        // Candle and incandescent tones, for a lamp that is meant to be lived with.
        alignas(4) const Pal16 kWarm FL_PROGMEM = gradient(
            {{0, 0xFF8020}, {85, 0xFFB060}, {170, 0xFF5010}, {255, 0xFF8020}}, true);
    }

    PaletteRef palette(uint8_t which)
    {
        // A switch rather than a table of pointers: a const pointer table
        // would sit in DRAM on the ESP8266, the code sits in flash.
        switch (which)
        {
        case 1: return {&PartyColors_p, true};
        case 2: return {&OceanColors_p, true};
        case 3: return {&LavaColors_p, true};
        case 4: return {&CloudColors_p, true};
        case 5: return {&ForestColors_p, true};
        case 6: return {&HeatColors_p, false};
        case 7: return {&kIce.e, false};
        case 8: return {&kAurora.e, true};
        case 9: return {&kSunset.e, false};
        case 10: return {&kNeon.e, true};
        case 11: return {&kDeep.e, false};
        case 12: return {&kSakura.e, true};
        case 13: return {&kWarm.e, true};
        default: return {&RainbowColors_p, true};
        }
    }
}
