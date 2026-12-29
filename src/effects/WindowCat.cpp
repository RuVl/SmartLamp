// A cat on a windowsill at night, facing the room, its tail hanging over the
// edge.
//
// It does very little, and that is the point: it breathes, the tail swings
// when it feels like it, an ear flicks, the eyes blink slowly. Now and then a
// big snowflake drifts past outside and the cat's gaze goes down with it.
// Left alone it nods off and wakes again; after midnight, by the lamp's
// clock, it mostly sleeps.
//
// The front of the lamp shows six sharp columns, and the night has to be seen
// on both sides of the cat, or it is not on a window. So the head is four
// columns with cheeks of half a column, over a waist of two; the ears stand at
// its corners and the eyes two pixels apart. The head is a sprite sampled
// between pixels: it turns and nods by fractions, which is what makes it look
// alive and not redrawn.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kSill = 3;       // the row of the sill; the wall is below
    constexpr uint8_t kHeadX = 5;
    constexpr uint8_t kHeadY = 9;
    constexpr uint8_t kHeadW = 6;
    constexpr uint8_t kHeadH = 5;
    constexpr uint8_t kFlakes = 12;    // number 0 is the one worth watching
    constexpr uint8_t kStars = 9;

    // The head from the chin up: how much of each cell it covers, 255 is all
    // of it. The eyes are drawn apart.
    const uint8_t kHead[kHeadH][kHeadW] CORE_PROGMEM = {
        {60, 255, 255, 255, 255, 60},
        {130, 255, 255, 255, 255, 130},
        {130, 255, 255, 255, 255, 130},
        {120, 255, 0, 0, 255, 120},
        {0, 235, 0, 0, 235, 0},
    };

    // Coat, bib, eyes, then the sky behind: a dark cat needs a lighter window.
    constexpr uint8_t kCats = 3;
    const uint8_t kCatRgb[kCats][4][3] CORE_PROGMEM = {
        {{96, 31, 3}, {132, 78, 30}, {120, 210, 26}, {4, 9, 38}},     // Рыжий
        {{0, 0, 0}, {76, 62, 52}, {255, 160, 16}, {13, 25, 60}},      // Чёрный
        {{50, 42, 40}, {104, 88, 76}, {255, 130, 8}, {2, 6, 30}},    // Серый
    };

    CRGB catRgb(uint8_t cat, uint8_t part)
    {
        const uint8_t* p = kCatRgb[cat < kCats ? cat : 0][part];
        return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    uint8_t hash8(uint16_t v)
    {
        v ^= v << 7;
        v ^= v >> 9;
        v *= 0x2F5B;
        return uint8_t(v ^ (v >> 8));
    }

    // A countdown that does not run below zero; true when it is over.
    bool elapse(uint16_t& ms, uint16_t dtMs)
    {
        ms = ms > dtMs ? uint16_t(ms - dtMs) : 0;
        return ms == 0;
    }

    // Half a sine over a countdown: 0 at both ends, 255 in the middle.
    uint8_t arch(uint16_t left, uint16_t whole)
    {
        return uint8_t(core::isin16(uint16_t(uint32_t(left) * 32767u / whole)) >> 7);
    }

    struct WindowCat final : core::Effect
    {
        PARAM(cat, "Кот", core::Select{FSTR("Рыжий;Чёрный;Серый"), 0});
        PARAM(outside, "За окном", core::Select{FSTR("Снег;Ясная ночь"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kFlakes; ++i)
            {
                launch(i);
                flakes_[i].y = int16_t(random16(16 * 256));
            }
            flakes_[0].y = -1;
            if (uint8_t(outside) != 0)
                for (Flake& k : flakes_) k.y = -1;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                rate_ = core::sliderMap(sp, 60, 700);   // 256: the speeds named below
            }
            const uint32_t moved = uint32_t(rate_) * dtMs;   // Q8 ms
            clock_ += moved;
            const auto k = uint8_t(cat);
            coat_ = catRgb(k, 0);
            bib_ = catRgb(k, 1);

            window(f, catRgb(k, 3));
            fall(f, moved);
            room(f);
            behave(uint16_t(moved >> 8));
            const uint8_t breath = core::wave8(turn(5));
            body(f, breath);
            tail(f, uint16_t(moved >> 8));
            head(f, breath, catRgb(k, 2));
        }

    private:
        struct Flake
        {
            int16_t x, y;    // Q8
            uint8_t sub;     // the part of y below 1/256 px
            uint8_t depth;
        };

        // The phase of a cycle of so many seconds.
        [[nodiscard]] uint16_t turn(uint8_t seconds, uint16_t start = 0) const
        {
            return uint16_t((clock_ >> 4) * (1049u / seconds) >> 8) + start;
        }

        void window(const core::Frame& f, CRGB night) const
        {
            for (uint8_t y = kSill; y < f.height(); ++y)
            {
                // A little lighter towards the snow outside.
                const CRGB c = CRGB(night).nscale8_video(uint8_t(255 - (y - kSill) * 9));
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = c;
            }
            if (uint8_t(outside) == 0) return;
            for (uint8_t i = 0; i < kStars; ++i)
            {
                const uint8_t h = hash8(uint16_t(i * 53 + 5));
                const uint8_t b = uint8_t(30 + scale8(core::wave8(turn(uint8_t(7 + (h & 7)), uint16_t(h << 8))), 90));
                f.at(uint8_t((i * 5 + 3) & 15), uint8_t(kSill + 4 + h % 9)) += CRGB(b, b, scale8(b, 210));
            }
            core::discWu(f, core::q8(1.5), core::q8(11.5), core::q8(1.9), CRGB(170, 170, 150), core::Blend::Max);
        }

        void launch(uint8_t i)
        {
            Flake& k = flakes_[i];
            k.y = int16_t(core::q8(16));
            k.x = int16_t(random16(16 * 256));
            k.depth = random8();
        }

        void fall(const core::Frame& f, uint32_t moved)
        {
            const bool snowing = uint8_t(outside) == 0;
            for (uint8_t i = 0; i < kFlakes; ++i)
            {
                Flake& k = flakes_[i];
                if (k.y < 0)
                {
                    // The big one waits its turn; behave() sends it.
                    // The rest come one by one when the snow is switched on.
                    if (i == 0 || !snowing || random8(80) != 0) continue;
                    launch(i);
                }
                // 0.7..1.4 px/s, the big one slowly.
                const uint32_t step = k.sub + moved * (180u + (i == 0 ? 60u : k.depth * 3u / 4)) / 1000u;
                k.sub = uint8_t(step);
                const int32_t y = k.y - int32_t(step >> 8);
                k.y = int16_t(y < core::q8(kSill) ? -1 : y);
                const Q8 x = k.x + core::q8Sin(turn(6, uint16_t(i * 9000)), 130);
                if (i == 0) core::discWu(f, x, k.y, core::q8(0.9), CRGB(200, 205, 215), core::Blend::Max);
                else core::pointWu(f, x, k.y, CRGB(130, 140, 165).nscale8_video(uint8_t(130 + k.depth / 2)), core::Blend::Max);
            }
        }

        // The sill, and the wall under it in the light of a fire somewhere
        // in the room.
        void room(const core::Frame& f) const
        {
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint8_t n = core::noise8(uint16_t(clock_ >> 10), uint16_t(core::isin8(uint8_t(x * 16)) * 2));
                f.at(x, kSill) = CRGB(66, 26, 6).nscale8_video(uint8_t(190 + n / 4));
                for (uint8_t y = 0; y < kSill; ++y)
                    f.at(x, y) = CRGB(20, 6, 1).nscale8_video(uint8_t(120 + n / 2));
            }
        }

        // What the cat is up to: awake or dozing, where it looks, the blinks
        // and the ear. Everything here sets targets; the head follows them
        // without a jerk.
        void behave(uint16_t ms)
        {
            const core::Clock& c = core::env().clock;
            const bool late = c.valid && c.hour < 7;
            if (elapse(moodMs_, ms))
            {
                dozing_ = !dozing_;
                const bool longer = dozing_ == late;   // a sleeper by night, a watcher by day
                moodMs_ = longer ? random16(38000, 65000) : random16(12000, 22000);
            }

            if (!dozing_ && flakes_[0].y < 0 && elapse(flakeMs_, ms) && uint8_t(outside) == 0)
            {
                launch(0);
                flakes_[0].x = int16_t(random8(2) ? core::q8(4) : core::q8(11));   // beside the cat, where both see it
                flakeMs_ = random16(20000, 45000);
            }
            const Flake& big = flakes_[0];
            if (dozing_)
            {
                lookX_ = 0;
                lookY_ = 0;
            }
            else if (big.y > 0)
            {
                lookX_ = big.x < core::q8(8) ? -256 : 256;
                lookY_ = int16_t((big.y - core::q8(10)) / 6);
            }
            else if (elapse(glanceMs_, ms))
            {
                glanceMs_ = random16(5000, 14000);
                // Mostly at us. Whole pixels: an eye at rest is one point.
                const uint8_t side = random8(4);
                lookX_ = side == 0 ? -256 : (side == 1 ? 256 : 0);
                lookY_ = 0;
            }
            // First order, 0.4 s; kept with 8 more bits, or the last
            // fraction of the way is never finished.
            follow(gazeX_, lookX_, ms, 400);
            follow(gazeY_, lookY_, ms, 400);
            follow(lids_, dozing_ ? 0 : 255, ms, dozing_ ? 1500 : 500);
            follow(nod_, dozing_ ? 110 : 0, ms, dozing_ ? 2200 : 700);

            if (elapse(blinkMs_, ms)) blinkMs_ = uint16_t(random16(4000, 13000) + kBlinkMs);
            if (elapse(earMs_, ms))
            {
                earMs_ = uint16_t(random16(7000, 24000) + kEarMs);
                earLeft_ = random8(2) != 0;
            }
        }

        static void follow(int32_t& v, int32_t target, uint16_t ms, uint16_t tau)
        {
            v += int32_t(int64_t(target * 256 - v) * ms / (ms + tau));
        }

        void body(const core::Frame& f, uint8_t breath) const
        {
            const CRGB c = CRGB(coat_).nscale8_video(210);
            for (uint8_t y = 4; y < 8; ++y)
                for (uint8_t x = y < 6 ? 5 : 6; x <= (y < 6 ? 10 : 9); ++x)
                    f.at(x, y) = (y < 7 && x > 6 && x < 9) ? bib_ : c;
            // The shadow under the chin keeps the face and the bib apart.
            for (uint8_t x = 7; x <= 8; ++x) f.at(x, 8) = CRGB(coat_).nscale8_video(150);
            // Breathing in fills the flanks out, the chest most of all.
            for (uint8_t x = 4; x <= 11; x += 7) core::plot(f, x, 4, c, core::Blend::Over, uint16_t(breath * 3 / 8));
            for (uint8_t x = 5; x <= 10; x += 5)
            {
                core::plot(f, x, 6, c, core::Blend::Over, uint16_t(90 + breath * 5 / 8));
                core::plot(f, x, 7, c, core::Blend::Over, uint16_t(breath / 2));
            }
        }

        // Over the edge of the sill and down, swinging from the root; the tip
        // comes last, as a tail does. How hard it swings wanders.
        void tail(const core::Frame& f, uint16_t ms)
        {
            const int32_t mood = temper_.advance(ms, 90) >> 8;                    // 0..255
            const int32_t reach = dozing_ ? 60 : 90 + mood * 3 / 2;
            follow(swing_, reach, ms, 1500);
            const CRGB c = uint8_t(cat) == 1 ? CRGB(16, 15, 20) : coat_;          // a black tail is lost on a dark wall
            for (uint8_t i = 0; i <= 12; ++i)
            {
                const uint16_t a = turn(5, uint16_t(0u - i * 1100u));
                const Q8 off = core::q8Sin(a, (swing_ >> 8) * (i * i + 8) / 150);
                const CRGB hair = i > 9 ? bib_ : c;
                dab(f, core::q8(9.2) + off, core::q8(3.9) - Q8(i) * 80, hair);
            }
        }

        // A soft stroke of the brush, about a pixel and a half wide.
        static void dab(const core::Frame& f, Q8 x, Q8 y, CRGB c)
        {
            const int32_t px = core::q8Round(x);
            const int32_t py = core::q8Round(y);
            for (int8_t dy = -1; dy <= 1; ++dy)
                for (int8_t dx = -1; dx <= 1; ++dx)
                {
                    const int32_t ex = core::q8(px + dx) - x;
                    const int32_t ey = core::q8(py + dy) - y;
                    const int32_t d2 = (ex * ex + ey * ey) >> 8;
                    if (d2 < 256) core::plot(f, px + dx, py + dy, c, core::Blend::Over, uint16_t(256 - d2));
                }
        }

        // How much of its own cell (i, j) the head covers. The tip of a
        // flicking ear is taken off here, in the sprite: the head breathes
        // across rows, and a row of pixels would cut into the ear below.
        [[nodiscard]] uint8_t fur(int8_t i, int8_t j, uint8_t flick) const
        {
            if (i < 0 || j < 0 || i >= kHeadW || j >= kHeadH) return 0;
            const uint8_t c = CORE_READ_BYTE(&kHead[j][i]);
            return flick != 0 && j == kHeadH - 1 && (i < kHeadW / 2) == earLeft_ ? uint8_t(c * (256 - flick) >> 8) : c;
        }

        void head(const core::Frame& f, uint8_t breath, CRGB eye) const
        {
            const Q8 dx = (gazeX_ >> 8) * 5 / 8;
            const Q8 dy = Q8(breath * 3 / 8) - (nod_ >> 8) + (gazeY_ >> 8) / 4;
            const auto wx = int8_t(core::q8Floor(dx));
            const auto wy = int8_t(core::q8Floor(dy));
            const uint16_t fx = core::q8Frac(dx);
            const uint16_t fy = core::q8Frac(dy);

            const uint8_t flick = earMs_ < kEarMs ? arch(earMs_, kEarMs) : 0;
            for (int8_t y = -1; y <= kHeadH; ++y)
                for (int8_t x = -1; x <= kHeadW; ++x)
                {
                    // The four cells of the sprite this pixel looks at.
                    const auto i = int8_t(x - wx);
                    const auto j = int8_t(y - wy);
                    uint32_t cover = fur(i, j, flick) * (256 - fx) * (256 - fy) + fur(int8_t(i - 1), j, flick) * fx * (256 - fy) +
                                     fur(i, int8_t(j - 1), flick) * (256 - fx) * fy + fur(int8_t(i - 1), int8_t(j - 1), flick) * fx * fy;
                    cover >>= 16;
                    cover += cover >> 7;   // 255 is all of the pixel
                    core::plot(f, kHeadX + x, kHeadY + y, coat_, core::Blend::Over, uint16_t(cover));
                }
            // The flicked ear goes out sideways while its tip folds.
            if (flick != 0)
                core::plot(f, earLeft_ ? kHeadX - 1 : kHeadX + kHeadW, kHeadY + kHeadH - 2, coat_, core::Blend::Over, flick);

            // A nose, just enough to hold the eyes together.
            core::pointWu(f, core::q8(7.5) + dx + (gazeX_ >> 8) / 4, core::q8(kHeadY), blend(coat_, CRGB(200, 70, 50), 80),
                          core::Blend::Over);

            // A dozing cat keeps its eyes as slits: dimmer, and drawn out
            // sideways. Shut they vanish in the fur, and so does the cat. A
            // blink does shut them, for a moment. The breath is left out of
            // their height: an eye astride two rows is a blur.
            const auto open = uint8_t(lids_ >> 8);
            const uint8_t blink = blinkMs_ < kBlinkMs ? arch(blinkMs_, kBlinkMs) : 0;
            const CRGB c = blend(CRGB(eye).nscale8_video(uint8_t(120 + scale8(open, 135))), CRGB(coat_).nscale8_video(90), blink);
            const Q8 ey = core::q8(kHeadY + 1) + (gazeY_ >> 8) / 4;
            const Q8 look = dx + (gazeX_ >> 8) * 3 / 8;
            for (uint8_t e = 1; e <= 4; e += 3)
            {
                core::pointWu(f, core::q8(kHeadX + e) + look, ey, c, core::Blend::Over);
                const int32_t corner = kHeadX + (e == 1 ? 0 : 5);
                core::plot(f, corner, kHeadY + 1, c, core::Blend::Over, uint16_t((255 - open) * 3 / 4));
            }
        }

        static constexpr uint16_t kBlinkMs = 700;
        static constexpr uint16_t kEarMs = 420;

        uint32_t clock_ = 0;      // Q8 ms at the chosen speed
        Flake flakes_[kFlakes] = {};
        core::Drift temper_;
        CRGB coat_, bib_;
        int32_t gazeX_ = 0;       // Q16 px from here on
        int32_t gazeY_ = 0;
        int32_t lids_ = 255 * 256;
        int32_t nod_ = 0;
        int32_t swing_ = 120 * 256;
        int16_t lookX_ = 0;       // Q8 px
        int16_t lookY_ = 0;
        uint16_t rate_ = 256;
        uint16_t moodMs_ = 50000;
        uint16_t flakeMs_ = 9000;
        uint16_t glanceMs_ = 6000;
        uint16_t blinkMs_ = 5000;
        uint16_t earMs_ = 8000;
        int16_t speedSeen_ = -1;
        bool dozing_ = false;
        bool earLeft_ = false;
    };
}

// store: Кот сидит на ночном подоконнике: дышит, покачивает хвостом, провожает взглядом снежинки и понемногу засыпает.
// store-version: 1
REGISTER_EFFECT(WindowCat, "Кот на окне", Scenes)
