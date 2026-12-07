// Flight over mountains: a voxel-space landscape (the Comanche technique)
// streaming towards the viewer - green valleys, rocky slopes, snowy peaks
// fading into the haze, sky above. Or a retrowave night with a magenta grid
// and a striped sun.
//
// Idea: s-macke/VoxelSpace (MIT). Own implementation: for each screen column
// march a ray over a noise height map front to back, project each sample's
// height to a screen row and fill only what the nearer terrain left visible.
//
// The lamp is a cylinder, so the view is a full 360-degree panorama from the
// cockpit: column x looks along heading + view(x), which goes once round the
// lamp. A plain 22.5 degrees a column would squeeze the mountains into
// spikes, so the panorama is a fish-eye: the front columns look ~11 degrees
// apart, and the step widens smoothly to ~34 degrees at the back, where the
// flight recedes. The angle is theta - k sin(theta), which is periodic, so
// the joint is continuous. At the back neighbouring columns still look at
// unrelated terrain, and a lone peak there flashed as a one-column streak
// right on the joint, so the rear half is blurred along the rows, the more
// the further back (smoothBack).
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxZ = 28;          // distance, in world units, to the far haze
    constexpr int32_t kUnit = 40;          // noise units per world unit: a mountain is ~6 units
    constexpr int32_t kHorizon = 10 * 256; // horizon row, Q8 from the bottom
    constexpr int32_t kFocal = 8;          // rows per height unit at distance 1
    // k of the fish-eye, times 65536 / 2pi: 0.5 gives 1 - k = 1/2 of the
    // even 22.5-degree step at the front and 1 + k = 3/2 of it at the back.
    // 0.8 made the front a sharper window but put ~40 degrees between the
    // back columns: a peak there became a flashing vertical streak.
    constexpr int32_t kSquash = 5215;

    // Direction column x looks in, relative to the heading. Column 7.5 is
    // straight ahead; the joint, between 15 and 0, straight behind.
    uint16_t viewAngle(uint8_t x)
    {
        const auto th = uint16_t((int32_t(x) * 2 - 15) * (32768 / MATRIX_WIDTH));
        return uint16_t(th - ((kSquash * core::isin16(th)) >> 15));
    }

    enum Look : uint8_t { Earth, Desert, Snow, Retro };

    struct Mountains final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 55);
        PARAM(alt, "Высота полёта", 1, 100, 50);
        PARAM(relief, "Рельеф", 1, 100, 60);
        PARAM(palette, "Палитра", core::Select{FSTR("Земля;Пустыня;Снег;Ретровейв"), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Forward motion, in noise units (Q8) so slow flight still moves.
            const float unitsPerSec = core::sliderMapF(speed, 1.0f, 14.0f);
            const auto step = int32_t(unitsPerSec * float(kUnit) * float(dtMs) * 0.256f); // Q8 noise units
            // The heading wanders: a slow random turn rate, never a spin.
            const int32_t turn = (int32_t(steer_.advance(dtMs, 60)) - 32768) / 3; // milli-turns/s
            heading_ = uint16_t(heading_ + ((turn * dtMs) >> 10));
            // The position wraps modulo 2^32 on purpose (a flight lasts for
            // days); only its low bits reach the noise, where the wrap is
            // seamless. The product needs 64 bits at a long step.
            camX_ += uint32_t(int32_t((int64_t(core::icos16(heading_)) * step) >> 15));
            camY_ += uint32_t(int32_t((int64_t(core::isin16(heading_)) * step) >> 15));

            const int32_t rel = 16 + ((int(relief) - 1) * 40) / 99; // peak height, units: 16..56
            const int32_t clear = 1 + ((int(alt) - 1) * 14) / 99;   // units above the ground: 1..15
            // Altitude follows the average ground under and ahead of the
            // camera, low-passed: the camera flies through the valleys and
            // the ridges rise above eye level, instead of always skimming
            // the highest point, which flattened every peak below the horizon.
            const auto cx = uint16_t(camX_ >> 8), cy = uint16_t(camY_ >> 8);
            const int32_t c16 = core::icos16(heading_), s16 = core::isin16(heading_);
            // Never below the ground just ahead, though: terrain at distance
            // 1-2 above the eye fills the whole screen.
            int32_t ground = 0, nearest = 0;
            for (int32_t k = 0; k < 4; ++k)
            {
                const auto ax = uint16_t(cx + ((c16 * kUnit * k * 8 / 3) >> 15));
                const auto ay = uint16_t(cy + ((s16 * kUnit * k * 8 / 3) >> 15));
                const int32_t g = height(ax, ay, rel);
                ground += g;
                if (k < 2 && g > nearest) nearest = g;
            }
            int32_t target = ((ground / 4) << 8) + (clear << 7);
            const int32_t floor = (nearest << 8) + 256 + (clear << 6);
            if (target < floor) target = floor;
            const int32_t follow = dtMs > 900 ? 900 : dtMs;
            camH_ += ((target - camH_) * follow) / 900;

            const auto look = uint8_t(palette);
            if (look == Retro) sunX_ = sunColumn();
            for (uint8_t x = 0; x < f.width(); ++x) column(f, x, look, rel);
            smoothBack(f);
        }

    private:
        // Rear columns are far apart in angle: mix each with its neighbours,
        // a light anti-aliasing at the front (1/6 of the neighbours), a
        // three-column box at the back. The extra weight grows as
        // (1 - cos view)^2 / 4, so the sides are barely touched.
        static void smoothBack(core::Frame& f)
        {
            uint8_t w[MATRIX_WIDTH];
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
            {
                const auto back = uint8_t((32767 - core::icos16(viewAngle(x))) >> 8); // 0 front .. 255 back
                w[x] = uint8_t(40 + scale8(scale8(back, back), 130));
            }
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                CRGB row[MATRIX_WIDTH];
                for (uint8_t x = 0; x < MATRIX_WIDTH; ++x) row[x] = f.at(x, y);
                for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                {
                    if (w[x] == 0) continue;
                    const CRGB& l = row[core::wrapX(int32_t(x) - 1)];
                    const CRGB& r = row[core::wrapX(int32_t(x) + 1)];
                    const CRGB side((l.r + r.r) >> 1, (l.g + r.g) >> 1, (l.b + r.b) >> 1);
                    f.at(x, y) = blend(row[x], side, w[x]);
                }
            }
        }

        // Terrain height in world units: two octaves of noise, the valleys
        // flattened a little so there is green floor between the peaks.
        static int32_t height(uint16_t nx, uint16_t ny, int32_t rel)
        {
            // The fine octave only roughens the slopes: stronger, it splits a
            // mountain into one-column spikes at 16 px.
            const int32_t n = (inoise8(nx, ny) * 7 + inoise8(uint16_t(nx * 2 + 9000), uint16_t(ny * 2)) * 1) >> 3;
            int32_t h = (n - 40) * 3 / 2; // inoise8 mostly spans 40..210
            if (h < 0) h = 0;
            if (h > 255) h = 255;
            h = (((h * h) >> 8) + h) >> 1; // flatter valleys, steeper peaks
            return (h * rel) >> 8;
        }

        // Where the retro sun - due "north", the heading the flight started
        // with - sits on the panorama: Q8 column, found between the two
        // columns whose view angles straddle it.
        [[nodiscard]] int32_t sunColumn() const
        {
            const int32_t want = int32_t(int16_t(uint16_t(0 - heading_)));
            int32_t prev = int16_t(viewAngle(0));
            const int32_t first = prev;
            for (uint8_t x = 1; x <= MATRIX_WIDTH; ++x)
            {
                // Past the last column the panorama closes onto column 0, a
                // full turn on.
                const int32_t next = x < MATRIX_WIDTH ? int16_t(viewAngle(x)) : first + 65536;
                int32_t w = want;
                if (w < first) w += 65536;
                if (w >= prev && w < next)
                    return core::wrapQ8(int32_t(x - 1) * 256 + ((w - prev) * 256) / (next - prev));
                prev = next;
            }
            return 0;
        }

        void column(core::Frame& f, uint8_t x, uint8_t look, int32_t rel) const
        {
            const uint16_t view = viewAngle(x);
            const auto a = uint16_t(heading_ + view);
            // The rear half of the panorama is a few coarse columns over
            // receding terrain: march it with longer steps, which keeps the
            // full circle within the old 60-degree window's budget.
            const uint8_t stride = uint16_t(view + 16384) < 32768 ? 3 : 2;
            const int32_t dx = core::icos16(a), dy = core::isin16(a);
            const auto cx = uint16_t(camX_ >> 8), cy = uint16_t(camY_ >> 8);
            const int32_t h = camH_;
            int32_t filled = 0; // Q8 rows from the bottom already painted
            int32_t prevH = -1;
            for (uint8_t z = 1; z <= kMaxZ; z = uint8_t(z + 1 + (z >> stride)))
            {
                const auto nx = uint16_t(cx + ((dx * z * kUnit) >> 15));
                const auto ny = uint16_t(cy + ((dy * z * kUnit) >> 15));
                const int32_t th = height(nx, ny, rel);
                // Screen row of this sample's top, Q8 from the bottom.
                const int32_t top = kHorizon + ((((th << 8) - h) * kFocal) / z);
                if (top > filled)
                {
                    CRGB c = terrain(look, th, rel, nx, ny, z);
                    // Slopes facing the camera are lit, the far sides darker.
                    if (prevH >= 0)
                    {
                        const int32_t s = 200 + (th - prevH) * 24;
                        c.nscale8_video(uint8_t(s < 90 ? 90 : (s > 255 ? 255 : s)));
                    }
                    // Haze: far terrain melts into the horizon sky.
                    const uint8_t fog = uint8_t(z * 255 / kMaxZ);
                    c = blend(c, haze(look), scale8(scale8(fog, fog), 150));
                    paint(f, x, filled, top, c);
                    filled = top;
                    if (filled >= 16 * 256) return;
                }
                prevH = th;
            }
            // Whatever is left is sky.
            for (int32_t y = filled >> 8; y < 16; ++y)
                paint(f, x, filled > (y << 8) ? filled : (y << 8), (y + 1) << 8, sky(look, uint8_t(y), x));
        }

        // Paints rows [from, to) (Q8 rows from the bottom) of column x. A row
        // that something nearer already partly covers keeps that share, so a
        // ridge rising by a fraction of a row brightens its top row by that
        // fraction instead of jumping a whole pixel.
        static void paint(core::Frame& f, uint8_t x, int32_t from, int32_t to, CRGB c)
        {
            if (to > 16 * 256) to = 16 * 256;
            if (from < 0) from = 0;
            for (int32_t y = from >> 8; y < 16 && (y << 8) < to; ++y)
            {
                const int32_t lo = (y << 8) > from ? (y << 8) : from;
                const int32_t hi = ((y + 1) << 8) < to ? ((y + 1) << 8) : to;
                CRGB& px = f.at(x, uint8_t(y));
                if (lo == (y << 8)) px = c; // the row starts here: what comes above blends in later
                else nblend(px, c, uint8_t(hi - lo > 255 ? 255 : hi - lo));
            }
        }

        static CRGB terrain(uint8_t look, int32_t th, int32_t rel, uint16_t nx, uint16_t ny, uint8_t z)
        {
            const auto t = uint8_t(rel > 0 ? (th * 255) / rel : 0); // 0 valley .. 255 peak
            switch (look)
            {
            case Desert:
                return t < 150 ? blend(CRGB(110, 45, 8), CRGB(220, 120, 30), uint8_t(t * 255 / 150))
                               : blend(CRGB(220, 120, 30), CRGB(110, 30, 15), uint8_t((t - 150) * 255 / 105));
            case Snow:
                // Dark valleys, blue-grey slopes, white peaks, all against a
                // sky lighter than the slopes: value separates them, not hue.
                return t < 140 ? blend(CRGB(8, 12, 30), CRGB(45, 52, 80), uint8_t(t * 255 / 140))
                               : blend(CRGB(45, 52, 80), CRGB(235, 240, 255), uint8_t((t - 140) * 255 / 115));
            case Retro:
            {
                // Dark violet hills with a glowing magenta grid on them.
                const uint8_t gx = uint8_t(nx), gy = uint8_t(ny);
                const uint8_t lx = gx < 128 ? gx : uint8_t(255 - gx);
                const uint8_t ly = gy < 128 ? gy : uint8_t(255 - gy);
                const uint8_t near = lx < ly ? lx : ly;
                // Near rows only, and thick: further away the grid lines get
                // finer than a pixel and alias into scattered dots.
                CRGB c(18, 0, 36);
                if (z <= 8 && near < 28)
                {
                    const auto fade = uint8_t(255 - z * 24);
                    c = blend(c, CRGB(255, 0, 170), scale8(uint8_t(255 - near * 9), fade));
                }
                return c;
            }
            default:
                if (t < 100) return blend(CRGB(5, 50, 8), CRGB(40, 100, 15), uint8_t(t * 255 / 100));
                if (t < 165) return blend(CRGB(40, 100, 15), CRGB(100, 65, 30), uint8_t((t - 100) * 255 / 65));
                if (t < 210) return blend(CRGB(100, 65, 30), CRGB(110, 105, 100), uint8_t((t - 165) * 255 / 45));
                return blend(CRGB(110, 105, 100), CRGB(255, 255, 255), uint8_t((t - 210) * 255 / 45));
            }
        }

        // The colour far terrain fades into: a little greyer and darker than
        // the sky at the horizon, so distant ridges stay as silhouettes
        // instead of melting into the sky.
        static CRGB haze(uint8_t look)
        {
            switch (look)
            {
            case Desert: return CRGB(115, 100, 90);
            case Snow: return CRGB(60, 70, 95);
            case Retro: return CRGB(60, 6, 50);
            default: return CRGB(55, 75, 105);
            }
        }

        CRGB sky(uint8_t look, uint8_t y, uint8_t x) const
        {
            const uint8_t k = y <= (kHorizon >> 8) ? 0 : uint8_t((y - (kHorizon >> 8)) * 255 / (15 - (kHorizon >> 8)));
            switch (look)
            {
            case Desert: return blend(CRGB(150, 140, 130), CRGB(20, 50, 140), k);
            case Snow: return blend(CRGB(90, 140, 210), CRGB(15, 45, 150), k);
            case Retro:
            {
                // A striped sun sitting on the horizon, straight ahead of where
                // the flight started; it goes round the lamp as the heading
                // turns.
                CRGB c = blend(CRGB(90, 10, 70), CRGB(8, 0, 25), k);
                const int32_t ddx = core::dxWrapQ8(int32_t(x) * 256 - sunX_), ddy = (int32_t(y) - 12) * 256;
                const int32_t r2 = (ddx * ddx + ddy * ddy) >> 8;
                // Yellow at the top to pink at the bottom, the lower half cut
                // by dark bands.
                if (r2 < 13 * 256 && !(y < 12 && (y & 1) == 0))
                    c = blend(CRGB(255, 40, 110), CRGB(255, 210, 0), uint8_t((y - 9) * 50));
                return c;
            }
            default: return blend(CRGB(80, 110, 160), CRGB(5, 20, 90), k);
            }
        }

        core::Drift steer_;
        uint32_t camX_ = 0, camY_ = 0; // Q8 noise units, wrapping
        int32_t camH_ = 20 << 8;      // Q8 world units
        int32_t sunX_ = 0;            // retro sun, Q8 column
        uint16_t heading_ = 0;
    };
}

REGISTER_EFFECT(Mountains, "Полёт над горами", Sky)
