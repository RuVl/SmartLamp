// The window of a night train. The front of the lamp is the glass: a still
// moon, far hills, a nearer wood and a pale field sliding by. The rest of the
// tube is the compartment: a sill, curtains, a wall in the half dark - and when
// a platform lamp goes past outside, its light walks round that wall the other
// way, which is the thing one remembers of a night on a train.
//
// What makes the ride is one large thing at a time going past, with a rest
// after it: a village, a tree, a river, a bridge, a station, a crossing. They
// are drawn from a bag, so each comes once before any comes twice and the order
// is never the same.
//
// The land is straight noise, not a ring: the wall hides the joint, so the
// view can scroll for ever and never has to come back to where it started.
//
// Own idea and implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    // The columns of the glass: what the front of the lamp shows.
    constexpr uint8_t kLeft = 4;
    constexpr uint8_t kRight = 11;
    constexpr uint8_t kSill = 2;
    // Things outside come and go behind the curtains, and from far enough that
    // their light on the wall starts from nothing.
    constexpr Q8 kEnter = core::q8(16);
    constexpr Q8 kLeave = core::q8(2);
    constexpr Q8 kMoonX = core::q8(9);
    constexpr Q8 kMoonY = core::q8(11);

    enum : uint8_t { kLow, kHigh, kHills, kWood, kField, kRiver, kLooks };
    constexpr uint8_t kMoods = 3;
    const uint8_t kLook[kMoods][kLooks][3] CORE_PROGMEM = {
        {{20, 32, 50}, {0, 1, 7}, {6, 11, 22}, {0, 1, 2}, {36, 43, 54}, {3, 9, 22}},  // Зима
        {{17, 29, 40}, {0, 1, 7}, {4, 9, 15}, {0, 2, 1}, {9, 20, 6}, {3, 9, 22}},    // Лето
        {{100, 30, 3}, {5, 3, 18}, {38, 9, 9}, {3, 1, 2}, {24, 10, 9}, {44, 13, 6}},  // Сумерки
    };

    // What goes past, how many pixels long it is, and how fast it goes as a
    // share of what stands next to the track.
    enum Sight : uint8_t { kVillage, kLamp, kLamps, kTree, kWater, kBridge, kStation, kCrossing, kOncoming, kSights };
    const uint8_t kSight[kSights][2] CORE_PROGMEM = {
        {9, 130}, {1, 255}, {17, 255}, {14, 160}, {11, 150}, {30, 255}, {15, 230}, {5, 230}, {27, 255}};
    constexpr uint8_t kOften = uint8_t((1u << kOncoming) - 1); // the oncoming train is in every third bag only

    // How much of the outer and the next column of the glass the curtains
    // cover, from the sill up: tied back half way, meeting the pelmet on top.
    const uint8_t kDrape[2][MATRIX_HEIGHT] CORE_PROGMEM = {
        {0, 0, 120, 90, 60, 40, 20, 0, 0, 20, 50, 90, 140, 200, 255, 255},
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 20, 60, 130, 230},
    };

    struct NightTrain final : core::Effect
    {
        PARAM(mood, "Настроение", core::Select{FSTR("Зима;Лето;Сумерки"), 0});
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(cabin, "Свет в купе", 0, 100, 45);

        void begin(core::Frame& f) override
        {
            f.clear();
            way_ = uint32_t(random16()) << 12;
            rest_ = 4000;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                // What stands next to the track, px a second; the wood goes at
                // a quarter of it, the hills at a sixteenth.
                pace_ = uint16_t(core::sliderMapF(s, 0.6f, 8.0f) * 65.536f + 0.5f);
            }
            const uint32_t step = uint32_t(pace_) * dtMs; // Q16 px
            way_ += step;
            rock_ += dtMs;
            travel(step, dtMs);
            land(f);
            glow_ = 0;
            glowAt_ = core::q8(7.5);
            if (rest_ == 0) sight(f);
            compartment(f);
        }

    private:
        CRGB look(uint8_t which) const
        {
            uint8_t m = uint8_t(int(mood));
            if (m >= kMoods) m = 0;
            const uint8_t* p = kLook[m][which];
            return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        // A ridge's height at screen column x: noise read along the way.
        static int16_t ridge(uint32_t way, uint8_t x, uint8_t grain, uint16_t lane)
        {
            const uint32_t at = (way >> 8) + uint32_t(x) * 256;   // Q8 px
            return int16_t(int16_t(core::noise8(uint16_t((at * grain) >> 8), lane)) - 128);
        }

        static CRGB cover(CRGB under, CRGB c, Q8 top, uint8_t y)
        {
            const Q8 a = top - core::q8(int(y)) + 128;
            if (a <= 0) return under;
            return a >= 256 ? c : blend(under, c, uint8_t(a));
        }

        // The tree line over the wood at a place: firs three pixels apart, each
        // of its own height, on a long wave of forest and clearing.
        static Q8 firs(uint64_t way, uint8_t x)
        {
            const uint64_t at = (way >> 8) + uint32_t(x) * 256;
            const auto n = uint32_t(at / kFir);
            const Q8 off = abs(Q8(at - uint64_t(n) * kFir) - kFir / 2);
            uint16_t h = uint16_t(n * 40503u);
            h = uint16_t((h ^ (h >> 7)) * 2053u);
            return core::q8(6.6) + ridge(uint32_t(way), x, 10, 40000) * 9 + Q8(h >> 7) - off * 3 / 2;
        }

        void land(core::Frame& f) const
        {
            const CRGB low = look(kLow), high = look(kHigh), river = look(kRiver);
            const CRGB hills = look(kHills), wood = look(kWood), field = look(kField);
            // The carriage rocks: a fifth of a pixel, on two beats that never meet.
            const Q8 rock = (int32_t(core::isin16(uint16_t(rock_ * 21))) + core::isin16(uint16_t(rock_ * 13))) >> 10;
            CRGB sky[MATRIX_HEIGHT];
            for (uint8_t y = 0; y < f.height(); ++y)
                sky[y] = blend(low, high, y > 6 ? ease8InOutQuad(qmul8(uint8_t(y - 6), 30)) : 0);
            for (uint8_t x = kLeft; x <= kRight; ++x)
                for (uint8_t y = kSill; y < f.height(); ++y) f.at(x, y) = sky[y];
            core::discWu(f, kMoonX, kMoonY, core::q8(2.2), CRGB(5, 6, 8), core::Blend::Add);
            core::discWu(f, kMoonX, kMoonY, core::q8(1.25), CRGB(140, 144, 150), core::Blend::Max);

            for (uint8_t x = kLeft; x <= kRight; ++x)
            {
                const uint8_t wet = now_ == kTree ? 0 : open(x);
                const Q8 hillTop = core::q8(8.4) + ridge(uint32_t(way_ / 16), x, 50, 1000) * 7;
                // The wood stops at the river, where only the far bank is left
                // of it, and stands back from a lone tree.
                const Q8 woodTop = rock + core::q8Lerp(firs(way_ / 4, x), core::q8(5.2), open(x));
                const Q8 fieldTop = rock + core::q8(3.5) + ridge(uint32_t(way_ * 5 / 8), x, 30, 20000) * 3;
                for (uint8_t y = kSill; y < 13; ++y)
                {
                    CRGB& px = f.at(x, y);
                    px = cover(px, hills, hillTop, y);
                    px = cover(px, wood, woodTop, y);
                    if (wet < 255) px = cover(px, field, fieldTop, y);
                    if (wet == 0 || y > 4) continue;
                    // The moon stands still, so does its road on the water.
                    CRGB c = river;
                    const Q8 off = abs(core::q8(int(x)) - kMoonX);
                    if (off < core::q8(2))
                    {
                        const uint8_t wave = core::isin8(uint8_t(rock_ / 11 + y * 97 + x * 40));
                        c += CRGB(120, 126, 134).nscale8(scale8(uint8_t(255 - off / 2 + (off == 512)), uint8_t(60 + scale8(wave, 195))));
                    }
                    px = blend(px, c, wet);
                }
            }
        }

        // Lets the next thing come once the last has gone and the eye has
        // rested; coming out from behind the curtain takes it a few seconds
        // more. The rest is in milliseconds, not pixels: a slow train must
        // not leave the window empty for minutes.
        void travel(uint32_t step, uint16_t dtMs)
        {
            if (rest_ > dtMs)
            {
                rest_ = uint16_t(rest_ - dtMs);
                return;
            }
            if (rest_ != 0)
            {
                rest_ = 0;
                gone_ = 0;
                pick();
            }
            const uint8_t share = CORE_READ_BYTE(&kSight[now_][1]);
            // An oncoming train adds its own speed, but never into a strobe.
            uint32_t add = (step >> 8) * share;
            if (now_ == kOncoming) add = add < 420u * dtMs ? add + add / 2 : add;
            gone_ += add;
            const Q8 length = core::q8(int(CORE_READ_BYTE(&kSight[now_][0])));
            if (Q8(gone_ >> 8) > kEnter - kLeave + length + core::q8(3)) rest_ = uint16_t(1000 + random16(4500));
        }

        void pick()
        {
            if (bag_ == 0)
            {
                bag_ = kOften;
                if (random8(3) == 0) bag_ |= 1u << kOncoming;
                bag_ &= uint16_t(~(1u << now_)); // not the same one twice running
            }
            uint8_t k = random8(kSights);
            while (((bag_ >> k) & 1) == 0) k = uint8_t(k + 1 < kSights ? k + 1 : 0);
            bag_ &= uint16_t(~(1u << k));
            now_ = k;
            seed_ = random8();
            lit_ = windowsLit(); // decided out of sight, so none snaps off in view
        }

        // A village sleeps at night: one window is left on.
        static uint8_t windowsLit()
        {
            const core::Clock& c = core::env().clock;
            return !c.valid || (c.hour >= 6 && c.hour < 23) ? 3 : 1;
        }

        // Where the near end of what goes past is now.
        Q8 front() const { return kEnter - Q8(gone_ >> 8); }

        // 0..256: how much a strip `half` wide covers a pixel `d` off its middle.
        static uint16_t strip(Q8 d, Q8 half)
        {
            const Q8 a = half + 128 - abs(d);
            return uint16_t(a <= 0 ? 0 : (a > 256 ? 256 : a));
        }

        // How far the land opens at column x, 0..255: a river, or the clearing
        // a lone tree stands in.
        uint8_t open(uint8_t x) const
        {
            if (rest_ != 0 || (now_ != kWater && now_ != kBridge && now_ != kTree)) return 0;
            const Q8 in = core::q8(int(x)) - front();
            const Q8 out = core::q8(int(CORE_READ_BYTE(&kSight[now_][0]))) - in;
            const Q8 a = (in < out ? in : out) / (now_ == kTree ? 5 : 2) + 128; // how soft its sides are
            return uint8_t(a <= 0 ? 0 : (a > 255 ? 255 : a));
        }

        static bool inGlass(Q8 x) { return x > core::q8(1) && x < core::q8(14); }

        void window(core::Frame& f, Q8 x, Q8 y, Q8 half, CRGB c) const
        {
            if (inGlass(x)) core::discWu(f, x, y, half, c, core::Blend::Over);
        }

        void sight(core::Frame& f)
        {
            const Q8 x = front();
            // kWater draws nothing here: the river is part of the land.
            if (now_ == kVillage) village(f, x);
            else if (now_ == kLamp || now_ == kLamps)
            {
                post(f, x);
                if (now_ == kLamps) post(f, x + core::q8(17)); // far enough for one light at a time on the wall
            }
            else if (now_ == kTree) tree(f, x + core::q8(7));
            else if (now_ == kBridge) truss(f, x);
            else if (now_ == kStation) station(f, x);
            else if (now_ == kCrossing) crossing(f, x);
            else if (now_ == kOncoming) oncoming(f, x);
        }

        void village(core::Frame& f, Q8 from) const
        {
            for (uint8_t i = 0; i < lit_; ++i)
            {
                const uint8_t r = uint8_t(seed_ * (i * 2 + 1) + i * 83);
                window(f, from + i * core::q8(3.7) + (r & 63), core::q8(4) + (r >> 6) * 90, core::q8(0.8),
                       CRGB(255, 112, 14));
            }
        }

        // Light through the window for the wall behind to catch.
        void shed(Q8 x, uint8_t strength)
        {
            const Q8 off = abs(x - core::q8(7.5));
            if (off >= core::q8(8)) return;
            const uint8_t v = scale8(ease8InOutQuad(uint8_t(255 - off / 8)), strength);
            if (v <= glow_) return;
            glow_ = v;
            glowAt_ = x;
        }

        // The same from something long: its nearest part counts.
        void shedLong(Q8 from, Q8 length, uint8_t strength)
        {
            const Q8 middle = core::q8(7.5);
            shed(middle < from ? from : (middle > from + length ? from + length : middle), strength);
        }

        void post(core::Frame& f, Q8 x)
        {
            if (inGlass(x))
            {
                for (uint8_t y = kSill; y < 9; ++y) core::pointWu(f, x, core::q8(int(y)), CRGB(22, 9, 2), core::Blend::Over);
                core::discWu(f, x, core::q8(9.6), core::q8(1.4), CRGB(255, 140, 34), core::Blend::Over);
            }
            shed(x, 255);
        }

        // One old fir close to the line, black against the sky.
        void tree(core::Frame& f, Q8 cx) const
        {
            const CRGB dark = look(kWood);
            const Q8 top = core::q8(12) + (seed_ & 127);
            for (uint8_t y = kSill; y < 14; ++y)
            {
                const Q8 down = top - core::q8(int(y));
                if (down < 0) break;
                const Q8 half = y < 4 ? core::q8(0.5) : (down * 6) / 16;
                for (uint8_t x = kLeft; x <= kRight; ++x)
                    core::plot(f, x, y, dark, core::Blend::Over, strip(core::q8(int(x)) - cx, half));
            }
        }

        // The bridge's girders: a zigzag between two chords, ten pixels a bay,
        // wide enough open for the river and the moon to stay in sight.
        void truss(core::Frame& f, Q8 from) const
        {
            const CRGB iron = core::rgb(5, 3, 3);
            const Q8 length = core::q8(int(CORE_READ_BYTE(&kSight[kBridge][0])));
            for (uint8_t x = kLeft; x <= kRight; ++x)
            {
                const Q8 at = core::q8(int(x)) - from;
                const uint16_t on = strip(at - length / 2, length / 2);
                if (on == 0) continue;
                const Q8 bay = at < 0 ? 0 : at % core::q8(10);
                const Q8 slant = core::q8(3) + (bay < core::q8(5) ? bay : core::q8(10) - bay) * 2;
                for (uint8_t y = kSill; y < 15; ++y)
                {
                    const Q8 h = core::q8(int(y));
                    uint16_t a = strip(h - slant, core::q8(1.4));
                    const uint16_t chord = strip(h - core::q8(13.5), core::q8(0.7));
                    if (chord > a) a = chord;
                    core::plot(f, x, y, iron, core::Blend::Over, uint16_t(uint32_t(a) * on >> 8));
                }
            }
        }

        // A small station: a dark roof, a warm wall, tall lit windows.
        void station(core::Frame& f, Q8 from)
        {
            const Q8 length = core::q8(int(CORE_READ_BYTE(&kSight[kStation][0])));
            for (uint8_t x = kLeft; x <= kRight; ++x)
            {
                const Q8 at = core::q8(int(x)) - from;
                const uint16_t wall = strip(at - length / 2, length / 2);
                if (wall == 0) continue;
                const uint16_t pane = strip((at < 0 ? 0 : at % core::q8(5)) - core::q8(2.5), core::q8(1));
                for (uint8_t y = kSill; y < 11; ++y)
                {
                    CRGB c = core::rgb(34, 13, 5);
                    if (y >= 9) c = CRGB(6, 3, 3);
                    else if (y >= 4 && y <= 7) c = blend(c, CRGB(255, 132, 30), uint8_t(pane > 255 ? 255 : pane));
                    core::plot(f, x, y, c, core::Blend::Over, wall);
                }
            }
            shedLong(from, length, 170);
        }

        // A level crossing: a red lamp breathing on its post, and the
        // headlights of whoever waits behind it.
        void crossing(core::Frame& f, Q8 x)
        {
            const uint8_t v = uint8_t(70 + scale8(core::isin8(uint8_t(rock_ / 6)), 185));
            if (inGlass(x))
                for (uint8_t y = kSill; y < 8; ++y) core::pointWu(f, x, core::q8(int(y)), CRGB(20, 6, 4), core::Blend::Over);
            window(f, x, core::q8(8.5), core::q8(1.3), CRGB(255, 14, 0).nscale8(v));
            window(f, x + core::q8(3.4), core::q8(3.6), core::q8(0.8), CRGB(255, 170, 84));
            window(f, x + core::q8(5.6), core::q8(3.6), core::q8(0.8), CRGB(255, 170, 84));
        }

        // Another night train the other way: a dark side and a row of windows.
        void oncoming(core::Frame& f, Q8 from)
        {
            const Q8 length = core::q8(int(CORE_READ_BYTE(&kSight[kOncoming][0])));
            for (uint8_t x = kLeft; x <= kRight; ++x)
            {
                const Q8 at = core::q8(int(x)) - from;
                const uint16_t side = strip(at - length / 2, length / 2);
                if (side == 0) continue;
                const uint16_t pane = strip((at < 0 ? 0 : at % core::q8(5)) - core::q8(2.5), core::q8(1.2));
                for (uint8_t y = kSill; y < 10; ++y)
                {
                    CRGB c = core::rgb(5, 6, 9);
                    if (y >= 5 && y <= 7) c = blend(c, CRGB(255, 128, 28), uint8_t(pane > 255 ? 255 : pane));
                    core::plot(f, x, y, c, core::Blend::Over, side);
                }
            }
            shedLong(from, length, 120);
        }

        void compartment(core::Frame& f) const
        {
            const auto level = uint8_t(20 + (int(cabin) * 235) / 100);
            // The light on the wall goes round the other way, and is
            // strongest when its source is right before the window.
            const Q8 patch = core::q8(15.5) - ((glowAt_ - core::q8(7.5)) * 3) / 4;
            const uint8_t bright = glow_;
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                uint8_t shine = 0;
                const Q8 d = abs(core::dxWrapQ8(core::q8(int(x)) - patch));
                if (bright != 0 && d < core::q8(5))
                    shine = scale8(bright, ease8InOutQuad(uint8_t(255 - (d * 51) / 256)));
                // Columns from the edge of the glass; 0 and 1 are its own.
                const uint8_t in = x < kLeft || x > kRight ? 255 : uint8_t(x < 8 ? x - kLeft : kRight - x);
                const auto wall = uint8_t(abs(core::dxWrapQ8(core::q8(int(x)) - core::q8(15.5))) >> 6); // 1/4 px
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    uint8_t cover = 255;
                    if (y >= kSill && in != 255)
                    {
                        if (in > 1) continue;
                        cover = CORE_READ_BYTE(&kDrape[in][y]);
                        if (cover == 0) continue;
                    }
                    CRGB c;
                    if (y < kSill) c = CRGB(104, 40, 6);                                       // sill
                    else if (x >= 2 && x <= 13) c = (x & 1) ? CRGB(86, 9, 1) : CRGB(52, 5, 1); // curtain, in folds
                    else
                    {
                        // The wall, round its own small lamp.
                        const auto r = uint8_t(wall * 6 + abs(int(y) - 10) * 22);
                        c = CRGB(150, 62, 12).nscale8(uint8_t(255 - r));
                    }
                    c.nscale8(level);
                    if (shine != 0) c += CRGB(150, 74, 18).nscale8(scale8(shine, uint8_t(255 - abs(int(y) - 9) * 20)));
                    CRGB& px = f.at(x, y);
                    px = cover == 255 ? c : blend(px, c, cover);
                }
            }
        }

        static constexpr int32_t kFir = 3 * 256;

        // Q16 px of the track side. 64 bits: every layer takes its own share of
        // it, and a wrap in 32 would swap the whole landscape at once.
        uint64_t way_ = 0;
        uint32_t rock_ = 0;   // ms
        uint32_t gone_ = 0;   // Q16 px what goes past has gone
        int32_t glowAt_ = 0;  // Q8 x of the light outside
        uint16_t bag_ = 0;    // sights still to come, a bit each
        uint16_t rest_ = 0;   // ms; 0 while something goes past
        uint16_t pace_ = 100;
        int16_t speedSeen_ = -1;
        uint8_t now_ = kSights; // none yet
        uint8_t seed_ = 0;
        uint8_t lit_ = 3;
        uint8_t glow_ = 0;
    };
}

// store: Окно ночного поезда: луна стоит на месте, мимо плывут холмы, деревни и станции, а свет фонарей проходит по стене купе.
// store-version: 1
REGISTER_EFFECT(NightTrain, "Ночной поезд", Scenes)
