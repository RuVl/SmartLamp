// The Matrix: digital rain. Each column has its own drop with its own pace: a
// pale head gliding down between pixels, a green trail fading behind it, and
// now and then a glyph in the trail flickering bright.
//
// The trail is a per-pixel intensity that decays linearly and is shown
// through a square curve: a long tail that gets dim quickly and then lingers,
// which is what the eye expects of the film's rain.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Registry.h"

namespace
{
    struct Matrix final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(density, "Плотность", 1, 100, 28);

        void begin(core::Frame& f) override
        {
            // Already raining: as many columns have a drop on the way down as
            // the density would have at steady state (a drop's run over its
            // run plus the gap), the rest wait a random stretch.
            configure();
            const uint32_t run = uint32_t(f.height()) << 8;
            const auto share = uint8_t(run * 255 / (run + gap_));
            for (Column& c : cols_)
            {
                start(c, f.height());
                if (random8() < share) c.y = int16_t(random16(uint16_t(f.height() << 8)));
                else idle(c);
            }
            for (uint8_t& v : trail_) v = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            configure();

            const uint8_t w = f.width() < MATRIX_WIDTH ? f.width() : MATRIX_WIDTH;
            const uint8_t h = f.height() < MATRIX_HEIGHT ? f.height() : MATRIX_HEIGHT;
            for (uint8_t x = 0; x < w; ++x) column(x, h, dtMs);
            glitch(w, h, dtMs);
            draw(f, w, h);
        }

    private:
        static constexpr int16_t kIdle = INT16_MIN;

        void configure()
        {
            const int16_t sp = speed;
            const int16_t de = density;
            if (sp == speedSeen_ && de == densitySeen_) return;
            speedSeen_ = sp;
            densitySeen_ = de;
            // Average drop speed, Q8 px/s: 1.5 px/s at 1, 30 at 100.
            fall_ = uint16_t(core::sliderMapF(sp, 1.5f, 30.0f) * 256.0f);
            // Mean gap between drops in a column, as distance the drop would
            // have fallen: 60 px at 1 (about three drops on the lamp; at 160
            // it went black for seconds), 16 at the default, half a pixel at
            // 100 (unbroken rain). In pixels rather than time, so a faster
            // rain is not a sparser one.
            gap_ = uint32_t(core::sliderMapF(de, 60.0f, 0.5f) * 256.0f);
        }

        struct Column
        {
            int16_t y; // head, Q8 px; kIdle between drops
            uint32_t wait; // Q8 px the column stays dark for: the gap to the next drop
            uint8_t pace; // this drop's speed, 0.6x..1.4x of the average
            uint8_t len; // this drop's trail, px
        };

        static uint8_t& at(uint8_t* t, uint8_t x, uint8_t y) { return t[y * MATRIX_WIDTH + x]; }

        // Distance at `perSecond` over dtMs, dithered so slow rates still add up.
        static uint32_t move(uint32_t perSecond, uint16_t dtMs)
        {
            return (perSecond * dtMs + random16(1000)) / 1000;
        }

        void column(uint8_t x, uint8_t h, uint16_t dtMs)
        {
            Column& c = cols_[x];
            const uint32_t v = (uint32_t(fall_) * (154 + (c.pace * 205 >> 8))) >> 8; // Q8 px/s

            // The trail fades so that it lasts `len` pixels of this drop's travel.
            const uint32_t decay = (v * 255) / (uint32_t(c.len ? c.len : 8) * 256);
            const uint32_t fade = move(decay, dtMs);
            const auto dec = uint8_t(fade > 255 ? 255 : fade);
            for (uint8_t y = 0; y < h; ++y)
            {
                uint8_t& t = at(trail_, x, y);
                t = qsub8(t, dec);
            }

            if (c.y == kIdle)
            {
                const uint32_t d = move(v, dtMs);
                if (c.wait > d) c.wait -= d;
                else start(c, h);
                return;
            }

            const int16_t before = c.y;
            c.y = int16_t(c.y - int16_t(move(v, dtMs)));
            // Every pixel centre the head crossed this frame lights fully:
            // the trail is continuous whatever the speed.
            for (int16_t y = int16_t(before >> 8); y > (c.y >> 8) && y >= 0; --y)
                if (y < h) at(trail_, x, uint8_t(y)) = 255;
            // The trail lives in trail_ and fades on its own: the column is
            // free for the next drop as soon as the head is off the bottom.
            if (c.y < -256) idle(c);
        }

        void start(Column& c, uint8_t h) const
        {
            c.y = int16_t((h << 8) + 127);
            c.pace = random8();
            c.len = random8(5, 13);
        }

        void idle(Column& c) const
        {
            c.y = kIdle;
            c.wait = random16(uint16_t(gap_ >> 1)) * 4u; // 0..2x the mean gap
        }

        // A few times a second a glyph somewhere in a trail flares up and
        // settles back: the code changing under the rain.
        void glitch(uint8_t w, uint8_t h, uint16_t dtMs)
        {
            glitchMs_ = uint16_t(glitchMs_ + dtMs);
            if (glitchMs_ < 120) return;
            glitchMs_ = 0;
            const uint8_t x = random8(w);
            const uint8_t y = random8(h);
            uint8_t& t = at(trail_, x, y);
            if (t > 40 && t < 200) t = qadd8(t, 70);
        }

        void draw(core::Frame& f, uint8_t w, uint8_t h)
        {
            for (uint8_t x = 0; x < w; ++x)
                for (uint8_t y = 0; y < h; ++y)
                {
                    const uint8_t i = at(trail_, x, y);
                    const uint8_t g = scale8(i, i);
                    const uint8_t pale = g > 200 ? uint8_t((g - 200) * 2) : 0; // a whiter green just behind the head
                    f.at(x, y) = CRGB(pale, g, pale);
                }
            // Heads on top, pale green, split between the two pixels they straddle.
            for (uint8_t x = 0; x < w; ++x)
            {
                const Column& c = cols_[x];
                if (c.y == kIdle) continue;
                const int16_t row = int16_t(c.y >> 8);
                const uint8_t frac = uint8_t(c.y & 0xFF);
                plotMax(f, x, row, h, CRGB(180, 255, 180).nscale8_video(uint8_t(255 - frac)));
                plotMax(f, x, int16_t(row + 1), h, CRGB(180, 255, 180).nscale8_video(frac));
            }
        }

        static void plotMax(core::Frame& f, uint8_t x, int16_t y, uint8_t h, CRGB c)
        {
            if (y < 0 || y >= h) return;
            f.at(x, uint8_t(y)) |= c;
        }

        Column cols_[MATRIX_WIDTH] = {};
        uint8_t trail_[MATRIX_WIDTH * MATRIX_HEIGHT] = {};
        uint16_t fall_ = 0;
        uint32_t gap_ = 20 * 256;
        uint16_t glitchMs_ = 0;
        int16_t speedSeen_ = -1;
        int16_t densitySeen_ = -1;
    };
}

REGISTER_EFFECT(Matrix, "Матрица", Patterns)
