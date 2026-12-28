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

// The calm ones. The first catalogue ran from near-black to near-white
        // (ice, deep, fire) or round the fully saturated wheel, and on the lamp
        // that hits the eye: neighbouring cells jump between a hole and a
        // flash. These keep every colour within about one stop of the others, so
        // what changes from cell to cell is the hue, not the light.
        //
        // The numbered ones are sets from Sanzo Wada's "A Dictionary of Color
        // Combinations" (1933), after the data of github.com/mattdesl/
        // dictionary-of-colour-combinations (MIT). A page is not a lamp: the
        // colours are taken to linear light, part of their white is dropped (the
        // shade adds its own) and they are evened out in brightness.

        // Радуга: six hues of one lightness.
        alignas(4) const Pal16 kRainbow FL_PROGMEM = gradient(
            {{0, 0xE02C18}, {43, 0xC86A08}, {85, 0x489018}, {128, 0x088878}, {170, 0x2C48D0}, {213, 0x9028A8}, {255, 0xE02C18}},
            true);

        // Лава, Огонь: the book has no hot set without a dark or a cold member,
        // so these two are ours. Lava cools to a plum crust, fire stays gold.
        alignas(4) const Pal16 kLava FL_PROGMEM = gradient(
            {{0, 0xF02804}, {70, 0xC00414}, {140, 0x801444}, {200, 0xD01020}, {255, 0xF02804}}, true);

        alignas(4) const Pal16 kFire FL_PROGMEM = gradient(
            {{0, 0xE01C02}, {85, 0xF06404}, {170, 0xD89014}, {255, 0xE01C02}}, true);

        // Океан: 281 - Pale Lemon Yellow, Benzol Green, Cobalt Green, Antwarp Blue.
        alignas(4) const Pal16 kOcean FL_PROGMEM = gradient(
            {{0, 0xA08324}, {64, 0x005D50}, {128, 0x2CA951}, {192, 0x004A7E}, {255, 0xA08324}}, true);

        // Облака: 176 - Hermosa Pink, Seashell Pink, Calamine BLue.
        alignas(4) const Pal16 kClouds FL_PROGMEM = gradient(
            {{0, 0xF65374}, {85, 0xCF6C3E}, {170, 0x17A1A8}, {255, 0xF65374}}, true);

        // Лес: 278 - Cream Yellow, Olive Ocher, Cossack Green, Dusky Green.
        alignas(4) const Pal16 kForest FL_PROGMEM = gradient(
            {{0, 0xDF6E0D}, {64, 0xBC7E05}, {128, 0x0C590B}, {192, 0x005541}, {255, 0xDF6E0D}}, true);

        // Лёд: 330 - Olive Buff, Nile Blue, Salvia Blue, Green Blue.
        alignas(4) const Pal16 kIce FL_PROGMEM = gradient(
            {{0, 0x858C2B}, {64, 0x3E9597}, {128, 0x437DD9}, {192, 0x00555D}, {255, 0x858C2B}}, true);

        // Сияние: 347 - Sea Green, Helvetia Blue, Lilac, Olive Yellow.
        alignas(4) const Pal16 kAurora FL_PROGMEM = gradient(
            {{0, 0x008862}, {64, 0x0041AC}, {128, 0xBA309C}, {192, 0x756C0D}, {255, 0x008862}}, true);

        // Закат: 315 - Grenadine Pink, Sulpher Yellow, Golden Yellow, Eupatorium Purple.
        alignas(4) const Pal16 kSunset FL_PROGMEM = gradient(
            {{0, 0xFF2A10}, {64, 0x968436}, {128, 0xFF5E0B}, {192, 0xBB0F5D}, {255, 0xFF2A10}}, true);

        // Неон: 128 - Corinthian Pink, Venice Green, Light Mauve.
        alignas(4) const Pal16 kNeon FL_PROGMEM = gradient(
            {{0, 0xFF4751}, {85, 0x10A798}, {170, 0x7622A1}, {255, 0xFF4751}}, true);

        // Глубина: 187 - Helvetia Blue, Grayish Lavender - B, Aconite Violet.
        alignas(4) const Pal16 kDeep FL_PROGMEM = gradient(
            {{0, 0x0041AC}, {85, 0xBC668A}, {170, 0x891B8E}, {255, 0x0041AC}}, true);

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
        case 2: return {&kOcean.e, true};
        case 3: return {&kLava.e, true};
        case 4: return {&kClouds.e, true};
        case 5: return {&kForest.e, true};
        case 6: return {&kFire.e, true};
        case 7: return {&kIce.e, true};
        case 8: return {&kAurora.e, true};
        case 9: return {&kSunset.e, true};
        case 10: return {&kNeon.e, true};
        case 11: return {&kDeep.e, true};
        case 12: return {&kSakura.e, true};
        case 13: return {&kWarm.e, true};
        default: return {&kRainbow.e, true};
        }
    }
}
