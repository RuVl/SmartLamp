// Glowing surf: a night beach, dark sand below and a black sea above, the
// shoreline running round the lamp (the lamp is a cylinder, so the beach
// closes on itself: a diagonal shore would break at the joint). Every few seconds a wave line rolls in; where it
// breaks the plankton ignite electric blue, and the glow lingers on the wet
// sand as the backwash slides away. Sparse sparkles in the open water; now
// and then a fish jumps and leaves a glowing ring.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    // Shore coordinate s = 2y (Q8), plus a wobble along the beach: 0 at the
    // bottom row, 30 at the top. The dry beach is below kShore, the sea
    // above.
    constexpr int32_t kShore = 11 * 256;
    constexpr int32_t kFar = 32 * 256;     // where a new wave appears, past the corner
    constexpr int32_t kRunUp = 7 * 256;    // how far up the sand a wave reaches
    constexpr uint16_t kFadeStepMs = 30;

    struct GlowingSurf final : core::Effect
    {
        PARAM(waves, "Волны", 1, 100, 50);
        PARAM(sparkle, "Мерцание", 1, 100, 40);
        // Deep electric blue, the colour of real bioluminescence; teal would
        // read as the Океан next to it in the list.
        PARAM(hue, "Оттенок", core::Hue{152});

        void begin(core::Frame& f) override
        {
            for (auto& g : glow_) g = 0;
            wave_.set(0);
            untilRing_ = 20000;
            (void)f;
        }

        // A glowing ring spreading from (x, y): a fish jumping. The «Камушек»
        // button will call this at a random spot in the water.
        void pebble(uint8_t x, uint8_t y)
        {
            ringX_ = x;
            ringY_ = y;
            ringR_ = 0;
        }

        // Stirs the plankton at (x, y), Q8: the «Рука» joystick will call this
        // every frame while it is held, leaving a glowing wake.
        void hand(core::Q8 x, core::Q8 y)
        {
            const int32_t px = core::q8Round(x), py = core::q8Round(y);
            for (int32_t dy = -1; dy <= 1; ++dy)
                for (int32_t dx = -1; dx <= 1; ++dx)
                    ignite(px + dx, py + dy, uint8_t(dx == 0 && dy == 0 ? 230 : 150));
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // One wave per period; 12 s apart at 1, 3.5 s at 100, ~6.5 s at
            // the default. A wave rolls in over 64 % of it, glowing all the
            // way, so one is nearly always on its way to the beach.
            const float period = core::sliderMapF(waves, 12.0f, 3.5f);
            const uint16_t p = wave_.advance(dtMs, int32_t(1000.0f / period));
            const int32_t front = waveFront(p);
            const int32_t edge = waterEdge(p, front);
            noise_ += uint32_t(dtMs) * 20;
            shimmer_ += uint32_t(dtMs) * 3;

            fade(dtMs);
            breakWave(p, front);
            sparkles(dtMs);
            ring(dtMs);
            draw(f, edge, front, p);
        }

    private:
        // Approach: the line rolls in from far out, slowing as it shoals, and
        // runs up the sand. Then the backwash slides back to the waterline.
        // Returns the front's shore coordinate, Q8.
        static int32_t waveFront(uint16_t p)
        {
            constexpr uint16_t kIn = 42000; // ~64 % of the cycle rolling in
            if (p < kIn)
            {
                // Ease out: fast far out, slow at the beach.
                const uint32_t t = uint32_t(p) * 256 / kIn; // 0..255
                const uint32_t e = 256 - (((256 - t) * (256 - t)) >> 8);
                return kFar - int32_t(((kFar - kRunUp) * e) >> 8);
            }
            const uint32_t t = uint32_t(p - kIn) * 256 / (65536 - kIn);
            const uint32_t e = (t * t) >> 8; // backwash starts slowly, then drains
            return kRunUp + int32_t(((kShore + 256 - kRunUp) * e) >> 8);
        }

        // Where the water ends: the waterline, or further up while the wave
        // has run up the beach.
        static int32_t waterEdge(uint16_t p, int32_t front)
        {
            (void)p;
            return front < kShore ? front : kShore;
        }

        // Shore coordinate of a pixel, with a gentle wobble along the beach
        // so the shoreline is not a ruler-straight line. Whole periods
        // round the lamp (x * 16, x * 48), so it closes at the joint.
        static int32_t shoreOf(uint8_t x, uint8_t y)
        {
            return int32_t(y) * 512 + (int32_t(core::isin8(uint8_t(x * 16 + 40))) - 128) * 2 +
                   (int32_t(core::isin8(uint8_t(x * 48 + 150))) - 128);
        }

        void ignite(int32_t x, int32_t y, uint8_t v)
        {
            if (y < 0 || y >= kH) return;
            x = core::wrapX(x);
            uint8_t& g = glow_[(y * kW) + x];
            if (v > g) g = v;
        }

        void fade(uint16_t dtMs)
        {
            fadeAcc_ += dtMs;
            while (fadeAcc_ >= kFadeStepMs)
            {
                fadeAcc_ -= kFadeStepMs;
                // ~1 s to fade: a streak on the wet sand, not a lit field.
                for (auto& g : glow_) g = uint8_t(g - (g >> 5) - (g > 0 && g < 64 ? 1 : 0));
            }
        }

        // The plankton flash where the wave breaks: along the front, only in
        // the breaking zone near the beach, patchy along the crest.
        void breakWave(uint16_t p, int32_t front)
        {
            if (p >= 42000) return;
            const int32_t zone = kShore + 7 * 256; // starts breaking here
            if (front > zone) return;
            // Weak as it starts to break, strongest on the sand.
            const int32_t power = front < kShore ? 255 : 255 - ((front - kShore) * 150) / (zone - kShore);
            const auto t = uint16_t(noise_ >> 4);
            // Noise along the crest, closed into a ring round the lamp.
            core::CylNoise ring;
            ring.setup(60);
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const int32_t d = abs(shoreOf(x, y) - front);
                    if (d >= 256) continue;
                    // Squared noise: bright knots and dark gaps along the
                    // crest, so it sparkles instead of glowing as one band.
                    const uint8_t patch = inoise8(ring.u(x), ring.v(x), uint16_t(t + y * 40));
                    const int32_t knot = (int32_t(patch) * patch) >> 8;
                    const int32_t v = (power * (256 - d) >> 8) * (30 + knot) / 285;
                    ignite(x, y, uint8_t(v > 255 ? 255 : v));
                    // Single glints where the plankton flash hardest.
                    if (d < 160 && random8() < 6) ignite(x, y, 255);
                }
        }

        void sparkles(uint16_t dtMs)
        {
            // 0 at 1 up to 20 a second at 100.
            const uint32_t perSec = uint32_t(int(sparkle) - 1) * 20 * 256 / 99;
            sparkAcc_ += perSec * dtMs;
            while (sparkAcc_ >= 256000)
            {
                sparkAcc_ -= 256000;
                const uint8_t x = random8(kW), y = random8(kH);
                if (shoreOf(x, y) > kShore + 512) ignite(x, y, random8(90, 200));
            }
        }

        void ring(uint16_t dtMs)
        {
            if (untilRing_ > dtMs) untilRing_ = uint16_t(untilRing_ - dtMs);
            else
            {
                // Somewhere in open water.
                uint8_t x = 0, y = 0;
                do
                {
                    x = random8(kW);
                    y = random8(4, kH);
                } while (shoreOf(x, y) < kShore + 6 * 256);
                pebble(x, y);
                untilRing_ = uint16_t(30000 + random16(35000));
            }
            if (ringR_ < 0) return;
            ringR_ += int16_t(dtMs * 3); // ~3 px/s, Q8
            if (ringR_ > 6 * 256)
            {
                ringR_ = -1;
                return;
            }
            const uint8_t v = uint8_t(220 - ringR_ / 8);
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const int32_t r = int32_t(core::hypot32(core::dxWrap(int32_t(x) - ringX_) * 256, (int32_t(y) - ringY_) * 256));
                    const int32_t d = abs(r - ringR_);
                    if (d < 200) ignite(x, y, uint8_t(v * (200 - d) / 200));
                }
        }

        void draw(core::Frame& f, int32_t edge, int32_t front, uint16_t p) const
        {
            // The brightest flashes go pale at the core, like real
            // bioluminescence; the faint afterglow stays fully saturated.
            const CRGB glowColor = CHSV(uint8_t(hue), 255, 255);
            const CRGB hotColor = CHSV(uint8_t(hue - 8), 110, 255);
            // The open water is never black: plankton everywhere glow faintly
            // and shimmer, two slow sine ripples crossing (whole periods
            // round the lamp, so the joint is invisible).
            const auto t1 = uint8_t(shimmer_ >> 4), t2 = uint8_t(shimmer_ >> 5);
            // The rolling crest glows the plankton colour, faint far out and
            // brighter as it shoals.
            int32_t crest = 0;
            if (p < 42000)
            {
                crest = 150 - ((front - kShore) * 90) / (kFar - kShore);
                if (crest > 150) crest = 150;
                if (crest < 60) crest = 60;
            }
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const int32_t s = shoreOf(x, y);
                    CRGB c;
                    if (s < edge - 128)
                    {
                        // Sand: wet below the run-up line is darker than dry.
                        // Dark, so the plankton are the only real colour.
                        c = s > kRunUp - 256 ? CRGB(8, 5, 2) : CRGB(22, 14, 6);
                    }
                    else
                    {
                        // Black sea, a touch of navy further out; the edge of
                        // the water is soft over half a pixel.
                        const int32_t depth = s - kShore > 0 ? (s - kShore) >> 8 : 0;
                        c = CRGB(0, 1, uint8_t(4 + (depth > 16 ? 8 : depth / 2)));
                        const uint16_t wave = uint16_t(core::isin8(uint8_t(x * 16 + y * 37 + t1)) +
                                                       core::isin8(uint8_t(x * 48 - y * 23 - t2)));
                        CRGB amb = glowColor;
                        amb.nscale8_video(uint8_t(16 + (wave >> 4)));
                        c += amb;
                        if (s < edge + 128) c = blend(CRGB(8, 5, 2), c, uint8_t((s - edge + 128)));
                        if (crest > 0)
                        {
                            const int32_t d = abs(s - front);
                            if (d < 384)
                            {
                                CRGB l = glowColor;
                                l.nscale8_video(uint8_t(crest * (384 - d) / 384));
                                c += l;
                            }
                        }
                    }
                    const uint8_t g = glow_[(y * kW) + x];
                    if (g > 0)
                    {
                        CRGB l = g > 160 ? blend(glowColor, hotColor, uint8_t((g - 160) * 8 / 3)) : glowColor;
                        l.nscale8_video(g);
                        c += l;
                    }
                    f.at(x, y) = c;
                }
        }

        uint8_t glow_[kW * kH] = {};
        core::Phase wave_;
        uint32_t noise_ = 0;
        uint32_t shimmer_ = 0;
        uint32_t sparkAcc_ = 0;
        uint16_t fadeAcc_ = 0;
        uint16_t untilRing_ = 0;
        int16_t ringR_ = -1;
        uint8_t ringX_ = 0, ringY_ = 0;
    };
}

REGISTER_EFFECT(GlowingSurf, "Светящийся прибой", Water)
