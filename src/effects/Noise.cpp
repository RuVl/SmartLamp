// Slow colour clouds: Perlin noise through a palette, one mood at a time.
//
// The old version offered a speed, a scale and nine stock palettes, and the
// owner's verdict was fair: hard to tune, not every palette is good, and the
// middle of the slider is still too fast. So the choice is a mood now -
// colours, size of the clouds, how much of the lamp stays dark and which way
// they drift, tuned together - and the default walks through all of them, a
// few minutes each.
//
// The lamp is a cylinder, so the field is sampled on a ring (core::CylNoise):
// turning the ring is the sideways drift, sliding its centre is the morph, and
// the third noise axis is the height.
//
// The clouds are slow, so half of the rows are computed each frame and every
// cell eases towards its new value: half the cost, and no step to be seen.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMoods = 8;
    constexpr uint8_t kStops = 6;
    constexpr uint32_t kStayMs = 210000; // a mood's turn, the change included
    constexpr uint32_t kChangeMs = 20000;

    // One entry a stop, dark to light: the field's valleys take the first
    // colours, its peaks the last. The strip is linear, so these look darker
    // on paper than on the lamp. Neighbouring stops stay in one family or
    // pass through the dark: a straight mix of far hues is mud.
    const uint32_t kColours[kMoods][kStops] CORE_PROGMEM = {
        {0x060000, 0x140100, 0x480600, 0xB02000, 0xFF5A06, 0xFFA038}, // Камин
        {0x040108, 0x140212, 0x500814, 0xC02010, 0xFF5A0C, 0xFFA840}, // Закат
        {0x000206, 0x000812, 0x001C28, 0x043C40, 0x1C7C60, 0x90B060}, // Море
        {0x030108, 0x0A0318, 0x280A3C, 0x642060, 0xC84C60, 0xFF9468}, // Сирень
        {0x010300, 0x040A00, 0x142804, 0x445808, 0xB88414, 0xFFB440}, // Мох
        {0x000104, 0x00030E, 0x020A28, 0x0A2458, 0x3C5C98, 0xC0A890}, // Полночь
        {0x000806, 0x000A08, 0x080402, 0x401000, 0xC84408, 0xFF9838}, // Медь
        {0x000304, 0x000C08, 0x003818, 0x188840, 0x305C70, 0x6C3488}, // Сияние
    };

    // Cloud size (noise units a pixel; a cell is 256), how much is cut off the
    // bottom of the field (more = darker), drift round the lamp and up it.
    enum Trait : uint8_t { Size, Cut, Turn, Rise, kTraits };
    const uint8_t kTraitsOf[kMoods][kTraits] CORE_PROGMEM = {
        {44, 86, 60, 200},  // heat climbs
        {30, 70, 90, 20},   // broad bands lying down
        {40, 74, 150, 30},  // a current round the lamp
        {34, 76, 70, 60},
        {42, 80, 40, 70},
        {36, 92, 80, 20},   // mostly night
        {38, 70, 60, 50},
        {46, 88, 110, 110},
    };

    uint8_t traitOf(uint8_t mood, uint8_t t) { return CORE_READ_BYTE(&kTraitsOf[mood % kMoods][t]); }

    CRGB colourOf(uint8_t mood, uint8_t entry)
    {
        // 16 palette entries over 6 stops: entry * 5 / 15.
        const uint8_t k = entry / 3;
        const CRGB a{uint32_t(kColours[mood % kMoods][k])};
        if (k + 1 >= kStops) return a;
        return blend(a, CRGB(uint32_t(kColours[mood % kMoods][k + 1])), uint8_t((entry % 3) * 85));
    }

    struct Noise final : core::Effect
    {
        // Not the old «palette» key: a stored index would name another mood.
        PARAM(mood, "Настроение", core::Select{
            FSTR("По очереди;Камин;Закат;Море;Сирень;Мох;Полночь;Медь;Сияние"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(size, "Размер", 1, 100, 50);

        void begin(core::Frame&) override
        {
            turn_ = uint32_t(random16()) << 12;
            y_ = uint32_t(random16()) << 12;
            cu_ = uint32_t(random16()) << 12;
            cv_ = uint32_t(random16()) << 12;
            from_ = to_ = mood == 0 ? 0 : uint8_t(mood - 1);
            walk_ = kChangeMs;
            primed_ = false;
            paint(255);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            choose(dtMs);
            sample(f, dtMs);
            draw(f);
        }

    private:
        // Which mood shows, and how far the change into it has come. A mood
        // picked by hand comes in two seconds, the walk takes its time.
        void choose(uint16_t dtMs)
        {
            const uint8_t pick = uint8_t(mood);
            if (pick != 0 && uint8_t(pick - 1) != to_)
            {
                settle();
                to_ = uint8_t(pick - 1);
                walk_ = 0;
                quick_ = true;
            }
            else if (pick == 0 && walk_ >= kStayMs)
            {
                from_ = to_;
                to_ = uint8_t((to_ + 1) % kMoods);
                walk_ = 0;
                quick_ = false;
            }
            const uint32_t span = quick_ ? 2000 : kChangeMs;
            const bool changing = walk_ < span;
            walk_ += dtMs;
            if (pick != 0 && walk_ > kStayMs) walk_ = kStayMs; // no overflow while one mood stays
            if (!changing && done_) return;
            done_ = walk_ >= span;
            mix_ = done_ ? 255 : ease8InOutCubic(uint8_t(walk_ * 255 / span));
            paint(mix_);
        }

        // A change interrupted half-way starts from whichever mood is nearer.
        void settle()
        {
            if (mix_ >= 128) from_ = to_;
        }

        void paint(uint8_t amount)
        {
            for (uint8_t i = 0; i < 16; ++i) pal_[i] = blend(colourOf(from_, i), colourOf(to_, i), amount);
            for (uint8_t t = 0; t < kTraits; ++t) trait_[t] = lerp8by8(traitOf(from_, t), traitOf(to_, t), amount);
        }

        void sample(const core::Frame& f, uint16_t dtMs)
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                // Noise units / 4096 a millisecond. At 50 a cloud takes ~8 s
                // to become another one, at 1 a minute, at 100 a second.
                rate_ = core::sliderMap(speedSeen_, 18, 900);
            }
            // The slider scales the mood's own size: x1.6 finer .. x1.6 coarser.
            if (int16_t(size) != sizeSeen_)
            {
                sizeSeen_ = size;
                zoom_ = core::sliderMap(sizeSeen_, 205, 80); // Q7
            }
            const auto step = uint16_t((uint32_t(trait_[Size]) * zoom_) >> 7);

            const uint32_t d = uint32_t(rate_) * dtMs;
            // The centre's path bends slowly: along a straight one two sides
            // of the lamp would drift sideways for ever, and an even bend is
            // a circle, the same clouds again every lap. So it wanders, as
            // fast as the clouds do: a new direction every five cells or so.
            const uint16_t heading = heading_.advance(dtMs, rate_ / 5u);
            cu_ += uint32_t(int32_t(d >> 6) * (core::icos16(heading) >> 9));
            cv_ += uint32_t(int32_t(d >> 6) * (core::isin16(heading) >> 9));
            // The ring's turn: 65536 is once round; as noise units it is
            // 16 columns of `step`.
            turn_ += (d >> 7) * trait_[Turn] * (4096u / (step < 16 ? 16 : step)) / 2;
            y_ -= (d >> 7) * trait_[Rise];

            core::CylNoise ring;
            ring.setup(step, uint16_t(turn_ >> 12), uint16_t(cu_ >> 12), uint16_t(cv_ >> 12));
            const auto y0 = uint16_t(y_ >> 12);
            const uint8_t cut = trait_[Cut];
            // Two frames' worth of easing: a row is visited every other one.
            const auto pull = uint8_t(primed_ ? core::dtFade(uint16_t(dtMs * 2), 60) : 255);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                if (primed_ && ((y ^ odd_) & 1)) continue;
                const auto ny = uint16_t(y0 + y * step);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // Perlin noise keeps to the middle, ~50..205: stretched so
                    // the valleys reach the dark and the peaks the light.
                    int32_t n = (int32_t(core::noise8(ring.u(x), ring.v(x), ny)) - cut) * 2;
                    n = n < 0 ? 0 : n > 255 ? 255 : n;
                    uint16_t& cell = field_[y][x];
                    cell = uint16_t(cell + (((n << 8) - int32_t(cell)) * pull >> 8));
                }
            }
            odd_ ^= 1;
            primed_ = true;
        }

        void draw(const core::Frame& f) const
        {
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                    f.at(x, y) = shade(field_[y][x]);
        }

        // Between palette entries by 8 bits, not ColorFromPalette's 4: at this
        // pace a colour spends seconds between two entries, and a step shows.
        [[nodiscard]] CRGB shade(uint16_t v) const
        {
            const uint32_t at = uint32_t(v) * 15; // 0..15 in Q16
            const uint8_t i = uint8_t(at >> 16);
            const auto t = uint8_t(at >> 8);
            const CRGB& a = pal_[i];
            const CRGB& b = pal_[i < 15 ? i + 1 : 15];
            return CRGB(lerp8by8(a.r, b.r, t), lerp8by8(a.g, b.g, t), lerp8by8(a.b, b.b, t));
        }

        uint16_t field_[MATRIX_HEIGHT][MATRIX_WIDTH] = {}; // Q8
        CRGB pal_[16];
        uint32_t turn_ = 0, y_ = 0, cu_ = 0, cv_ = 0; // Q12
        uint32_t walk_ = 0;                           // ms since the last change began
        core::Drift heading_;
        uint16_t rate_ = 0, zoom_ = 128;
        int16_t speedSeen_ = -1, sizeSeen_ = -1;
        uint8_t trait_[kTraits] = {};
        uint8_t from_ = 0, to_ = 0, mix_ = 255;
        uint8_t odd_ = 0;
        bool quick_ = false, done_ = false, primed_ = false;
    };
}

// store: Медленные цветные облака плывут вокруг лампы, и каждые несколько минут настроение меняется: камин, закат, море, мох, полночь.
REGISTER_EFFECT(Noise, "Шум 3D", Blends)
