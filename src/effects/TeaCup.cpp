// A cup of hot tea on the table in the evening, and its steam.
//
// The cup does nothing, and is lit from one side by a lamp out of the picture.
// What one looks at is the steam: a ribbon that leaves the tea, leans on the
// slow air of the room, curls further the higher it gets and thins out before
// the top. It is drawn, not simulated: a line of centres read from a noise
// curve that travels upwards, so a bend rises with the steam instead of
// swinging from side to side.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kTable = 2;     // rows of table
    constexpr uint8_t kRim = 7;       // the row of the tea
    constexpr Q8 kAxis = core::q8(6.7);

    // Cup, its shadow side, the drink, the steam, the wall behind.
    constexpr uint8_t kParts = 5;
    constexpr uint8_t kCups = 3;
    const uint8_t kCupRgb[kCups][kParts][3] CORE_PROGMEM = {
        {{235, 160, 92}, {96, 40, 12}, {200, 44, 0}, {190, 150, 110}, {13, 4, 1}},   // Чай
        {{190, 26, 8}, {60, 5, 2}, {130, 44, 10}, {190, 146, 106}, {13, 5, 1}},     // Какао
        {{96, 130, 44}, {20, 40, 10}, {225, 130, 6}, {170, 156, 110}, {10, 6, 1}},  // Травяной
    };

    CRGB part(uint8_t cup, uint8_t which)
    {
        const uint8_t* p = kCupRgb[cup < kCups ? cup : 0][which];
        return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    // Half the width of the cup from its foot to the rim, Q4 px.
    const uint8_t kHalf[kRim - kTable + 1] CORE_PROGMEM = {20, 32, 38, 41, 43, 43};

    struct TeaCup final : core::Effect
    {
        PARAM(cup, "Напиток", core::Select{FSTR("Чай;Какао;Травяной"), 0});
        PARAM(steam, "Пар", 1, 100, 60);
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            rise_ = uint32_t(random16()) << 8;
            air_.from = air_.to = int16_t(random16(20000, 45000) - 32768);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                rate_ = core::sliderMap(sp, 96, 1150);   // 256: the speeds named below
            }
            const uint32_t moved = uint32_t(rate_) * dtMs + rest_;
            rest_ = uint8_t(moved);
            const auto ms = uint16_t(moved >> 8);

            room(f, ms);
            ribbon(f, ms);
            crockery(f);
        }

    private:
        // A dark warm wall with the light of a lamp somewhere to the left.
        void room(const core::Frame& f, uint16_t ms)
        {
            const CRGB wall = part(uint8_t(cup), 4);
            const CRGB wood = core::rgb(52, 17, 3);
            const uint8_t lamp = core::osc8(lamp_.advance(ms, 23), 200, 255);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint8_t side = scale8(core::osc8(uint16_t(x * 4096 + 6000), 40, 255), lamp);
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    CRGB c = y < kTable ? wood : wall;
                    const uint8_t up = y < kTable ? uint8_t(y == 0 ? 150 : 255) : uint8_t(255 - (y - kTable) * 13);
                    f.at(x, y) = c.nscale8(scale8(side, up));
                }
            }
        }

        void ribbon(const core::Frame& f, uint16_t ms)
        {
            // 1.5 px/s: one bend goes by in about four seconds.
            rise_ += uint32_t(ms) * 1500u;   // 2^-14 of a noise unit
            const auto up = uint16_t(rise_ >> 14);
            // Off the whole counter: three quarters of `up` would jump where it wraps.
            const auto up2 = uint16_t((rise_ >> 14) * 3 / 4);
            const CRGB white = part(uint8_t(cup), 3);
            // It steams harder and weaker over a minute or two.
            const auto hot = uint8_t(150 + (heat_.advance(ms, 25) >> 8) * 105 / 255);
            const auto much = scale8(uint8_t(60 + int16_t(steam) * 195 / 100), hot);
            const int32_t air = int32_t(air_.advance(ms, 120) >> 8) - 128;
            for (uint8_t y = kRim + 1; y < f.height(); ++y)
            {
                const auto h = uint8_t(y - kRim);          // 1..8
                const int32_t bend = int32_t(core::noise8(500, uint16_t(h * 40 - up))) - 128;
                const Q8 cx = kAxis + bend * (h + 3) * 3 / 5 + air * h * h / 28;
                // Puffs: thicker and thinner stretches climb with it.
                const uint8_t puff = core::noise8(4500, uint16_t(h * 30 - up2));
                const uint8_t left = h > 5 ? uint8_t((9 - h) * 62) : 255;
                const uint8_t b = scale8(scale8(qadd8(puff, 70), left), much);
                const Q8 wide = 190 + h * 26;
                const int32_t ix = core::q8Round(cx);
                for (int8_t d = -3; d <= 3; ++d)
                {
                    Q8 off = core::q8(ix + d) - cx;
                    if (off < 0) off = -off;
                    if (off >= wide * 3 / 2) continue;
                    const auto edge = uint8_t(255 - off * 170 / wide);
                    CRGB c = white;
                    core::plot(f, ix + d, y, c.nscale8(scale8(b, scale8(edge, edge))), core::Blend::Add);
                }
            }
        }

        void crockery(const core::Frame& f) const
        {
            const auto k = uint8_t(cup);
            const CRGB lit = part(k, 0);
            const CRGB dim = part(k, 1);
            const CRGB tea = part(k, 2);
            // The handle first, the cup covers where it joins.
            core::leafWu(f, core::q8(10.1), core::q8(5.0), 0, core::q8(1.7), core::q8(1.9), blend(lit, dim, 130), core::LeafTip::Round);
            core::leafWu(f, core::q8(10.2), core::q8(5.0), 0, core::q8(0.7), core::q8(0.8), part(k, 4), core::LeafTip::Round);
            // The saucer.
            for (uint8_t x = 3; x <= 11; ++x)
                core::plot(f, x, kTable - 1, blend(lit, dim, uint8_t(110 + x * 12)), core::Blend::Over, x == 3 || x == 11 ? 90 : 210);
            for (uint8_t i = 0; i <= kRim - kTable; ++i)
            {
                const Q8 half = Q8(CORE_READ_BYTE(&kHalf[i])) * 16;
                for (uint8_t x = 3; x <= 11; ++x)
                {
                    const Q8 off = core::q8(x) - kAxis;
                    const Q8 cover = half + 128 - (off < 0 ? -off : off);
                    if (cover <= 0) continue;
                    // Round: bright a little left of the middle, dark at the right.
                    const Q8 t = off + core::q8(1.6);
                    const int32_t shade = t < 0 ? -t / 5 : t / 3;
                    CRGB c = blend(lit, dim, uint8_t(shade > 255 ? 255 : shade));
                    if (i == kRim - kTable && cover > 200) c = tea;
                    core::plot(f, x, kTable + i, c, core::Blend::Over, uint16_t(cover > 256 ? 256 : cover));
                }
            }
        }

        uint32_t rise_ = 0;
        core::Drift air_;
        core::Drift heat_;
        core::Phase lamp_;
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 256;
        uint8_t rest_ = 0;
    };
}

// store: Чашка горячего чая на вечернем столе, и пар над ней медленно вьётся и тает.
// store-version: 1
REGISTER_EFFECT(TeaCup, "Чашка чая", Scenes)
