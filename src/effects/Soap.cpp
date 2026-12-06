// Soap film: iridescent colours swirling, folding and marbling into each
// other. Almost nothing is drawn: every frame each row of the old picture is
// dragged sideways by its own slowly changing noise value, then each column
// up or down, round a torus. Neighbouring rows are dragged by different
// amounts, so bands shear and fold into swirls; a slow noise "pump" turns the
// colours in place so that the endless resampling never blurs the film flat.
//
// The picture that is dragged is a map of palette positions, not colours:
// resampling colours every frame averages red and cyan into grey and the
// film goes to mud in seconds, while a palette position blended with its
// neighbour is still a pure palette colour.
//
// The lamp is a cylinder: the rows were already dragged round it, and every
// field that varies along x - the column drags, the pump, the thickness, the
// first paint - is noise on a ring (core::CylNoise), so nothing changes
// abruptly at the joint.
//
// Idea: WLED's Soap, FireLamp's EffectFlower (Stepko). Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kSide = 16;
    // Thickness noise below this is black film; it lights up over the next
    // ~100 levels.
    constexpr uint8_t kThin = 68;
    // The slow fields are sampled every 4 (pump) and every 2 (thickness)
    // pixels, the far edge included.
    constexpr uint8_t kPumpGrid = kSide / 4 + 1;
    constexpr uint8_t kThickGrid = kSide / 2 + 1;

    // Mother-of-pearl: soft pastels that run into each other. Cyclic.
    const TProgmemRGBPalette16 kPearl FL_PROGMEM = {
        0xFF4090, 0xD040D0, 0x8048FF, 0x4070FF, 0x30A0E0, 0x30C0A0, 0x50D070, 0x90D040,
        0xD0C040, 0xFF9040, 0xFF6060, 0xE04CA0, 0xA058E0, 0x6080FF, 0x8070E0, 0xE05CA0};

    // An oil slick on a puddle: dark with thin bright interference bands.
    const TProgmemRGBPalette16 kOil FL_PROGMEM = {
        0x0C0418, 0x0C0418, 0x3A0870, 0x1830C0, 0x0070A0, 0x0C0820, 0x0C0820, 0x00804A,
        0x907800, 0xC04010, 0x140410, 0x140410, 0x900848, 0x00A0A0, 0x60A000, 0x0C0418};

    // FastLED's blur1d (what core::blur2d does to each line): a pixel keeps
    // 255 - amount and seeps amount/2 into each neighbour, in place. Inline
    // colour maths over any line accessor. `ring`: the line closes on itself,
    // as a row does round the lamp.
    // TODO(helpers): core::blur2d makes three at() calls and two out-of-line
    // CRGB calls per pixel; this effect spent a third of its frame there.
    template <typename At>
    void blurLine(uint8_t n, uint8_t keep, uint8_t seep, At at, bool ring = false)
    {
        // Round a ring pixel 0 has the last pixel as its previous one.
        uint8_t cr = 0, cg = 0, cb = 0; // what the previous pixel seeps on
        if (ring)
        {
            const CRGB& last = at(uint8_t(n - 1));
            cr = scale8(last.r, seep);
            cg = scale8(last.g, seep);
            cb = scale8(last.b, seep);
        }
        CRGB wrap; // what pixel 0 seeps back into the last one
        for (uint8_t i = 0; i < n; ++i)
        {
            CRGB& p = at(i);
            const uint8_t sr = scale8(p.r, seep), sg = scale8(p.g, seep), sb = scale8(p.b, seep);
            if (i > 0)
            {
                CRGB& q = at(uint8_t(i - 1));
                q.r = qadd8(q.r, sr);
                q.g = qadd8(q.g, sg);
                q.b = qadd8(q.b, sb);
            }
            else wrap = CRGB(sr, sg, sb);
            p.r = qadd8(scale8(p.r, keep), cr);
            p.g = qadd8(scale8(p.g, keep), cg);
            p.b = qadd8(scale8(p.b, keep), cb);
            cr = sr;
            cg = sg;
            cb = sb;
        }
        if (ring)
        {
            CRGB& q = at(uint8_t(n - 1));
            q.r = qadd8(q.r, wrap.r);
            q.g = qadd8(q.g, wrap.g);
            q.b = qadd8(q.b, wrap.b);
        }
    }

    // ColorFromPalette(pal, index, 255, LINEARBLEND) over a palette copied
    // to RAM: the same arithmetic, inline, without a flash read per pixel.
    CRGB fromPalette(const CRGB (&pal)[16], uint8_t index)
    {
        const uint8_t hi = index >> 4;
        const uint8_t f2 = uint8_t((index & 15) << 4);
        const CRGB& a = pal[hi];
        if (f2 == 0) return a;
        const CRGB& b = pal[(hi + 1) & 15];
        const uint8_t f1 = uint8_t(255 - f2);
        return {uint8_t(scale8(a.r, f1) + scale8(b.r, f2)), uint8_t(scale8(a.g, f1) + scale8(b.g, f2)),
                uint8_t(scale8(a.b, f1) + scale8(b.b, f2))};
    }

    struct Soap final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(amp, "Смазывание", 1, 100, 50);
        PARAM(palette, "Палитра", core::Select{FSTR("Радуга;Перламутр;Масло"), 1});

        void begin(core::Frame& f) override
        {
            fresh_ = true;
            f.clear();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || amp != ampSeen_)
            {
                speedSeen_ = speed;
                ampSeen_ = amp;
                // Speed runs the whole film in slow or fast motion: the noise
                // clock and the drags together. Scaling only the clock left
                // the drag field frozen at the slow end, so every row kept
                // sliding the same way and speed 1 churned faster than 35.
                const float pace = core::sliderMapF(speedSeen_, 0.15f, 2.5f);
                // Noise time in units per ms, Q12: 0.33 lattice cells a second
                // at pace 1. Fine units, so the slow end still moves.
                rate_ = uint32_t(0.084f * pace * 4096.0f + 0.5f);
                // Drag at the strongest noise, Q8 px per 16 ms frame.
                drag_ = int16_t(core::sliderMapF(ampSeen_, 40.0f, 400.0f) * pace + 0.5f);
            }

            // Drags are per frame; a long frame must not tear the film apart.
            const uint16_t step = dtMs > 33 ? 33 : dtMs;
            time_ += rate_ * dtMs;
            const auto t = uint16_t(time_ >> 12); // inoise8 repeats every 65536: wrapping is seamless
            const uint16_t hue = hue_.advance(dtMs, 9);

            const uint8_t w = f.width() < kSide ? f.width() : kSide;
            const uint8_t h = f.height() < kSide ? f.height() : kSide;
            // Every field along x is noise on a ring round the lamp: x on
            // the ring, the height (or time, for the column drags) on the
            // third axis. Where a field also changes with time, the ring's
            // centre moves instead. The offsets keep the fields unrelated.
            core::CylNoise ring;
            if (fresh_)
            {
                ring.setup(40, 0, t);
                for (uint8_t y = 0; y < h; ++y)
                    for (uint8_t x = 0; x < w; ++x)
                        idx_[y][x] = uint16_t(inoise8(ring.u(x), ring.v(x), uint16_t(y * 40)) * 3 << 8);
            }

            const int32_t scale = int32_t(drag_) * step; // / (16 * 64) below
            for (uint8_t y = 0; y < h; ++y)
            {
                const uint8_t n = inoise8(uint16_t(y * 70), t, 7000);
                const auto d = core::Q8((int32_t(n) - 128) * scale / (16 * 64));
                drag(w, d, [&](uint8_t x) -> uint16_t& { return idx_[y][x]; });
            }
            ring.setup(70, 0, 21000);
            for (uint8_t x = 0; x < w; ++x)
            {
                const uint8_t n = inoise8(ring.u(x), ring.v(x), t);
                const auto d = core::Q8((int32_t(n) - 128) * scale / (16 * 64));
                drag(h, d, [&](uint8_t y) -> uint16_t& { return idx_[y][x]; });
            }
            fresh_ = false;

            // The film is dragged round a torus and never gets fresh paint, so
            // resampling would slowly blur it to one colour. A gentle pump - a
            // slow noise field turning each pixel's palette position - keeps
            // making new bands for the drags to fold.
            //
            // A finer field is the film's thickness: where it is thin the
            // film goes dark, as a bubble does between its bands. Pastels
            // edge to edge lit a dark room like a lamp shade (0.84 mean
            // brightness); the thin patches bring that to about half. A
            // field of its own, not a dark band in the palette: neighbouring
            // pixels sit far apart in the palette, and dark entries there
            // turn the film into speckle.
            //
            // Both fields are smooth over a few pixels, so they are sampled on
            // a coarse grid and filled in between: 3-D noise for every pixel
            // of two fields would cost the lamp 2 ms a frame.
            //
            // The grids keep their far column: round the lamp it is column 0
            // again, so it is a copy of it rather than a sample of its own.
            uint8_t pumpAt[kPumpGrid][kPumpGrid];
            uint8_t thickAt[kThickGrid][kThickGrid];
            ring.setup(120 / 4, 0, uint16_t(t + 30000)); // 120 noise units a grid step of 4 px
            for (uint8_t gy = 0; gy < kPumpGrid; ++gy)
                for (uint8_t gx = 0; gx < kPumpGrid; ++gx)
                {
                    const auto x = uint8_t((gx * 4) & (kSide - 1));
                    pumpAt[gy][gx] = inoise8(ring.u(x), ring.v(x), uint16_t(gy * 120));
                }
            ring.setup(150 / 2, 0, uint16_t(t + 47000), 20000);
            for (uint8_t gy = 0; gy < kThickGrid; ++gy)
                for (uint8_t gx = 0; gx < kThickGrid; ++gx)
                {
                    const auto x = uint8_t((gx * 2) & (kSide - 1));
                    thickAt[gy][gx] = inoise8(ring.u(x), ring.v(x), uint16_t(gy * 150));
                }
            const auto pump = int32_t(step) * drag_ / 128; // more drag blurs more, so it needs more pump
            const auto shift = uint8_t(hue >> 8); // the whole film drifts slowly through the palette
            CRGB pal[16];
            loadPalette(pal);
            // Soften the staircase where a row was dragged past its
            // neighbour: core::blur2d(f, 48), rows then columns. A row is
            // blurred while it is still in a local buffer.
            constexpr uint8_t kKeep = 255 - 48, kSeep = 48 / 2;
            CRGB row[kSide];
            for (uint8_t y = 0; y < h; ++y)
            {
                // Both fields are bilinear, which separates: down the grid
                // columns once per row, then across per pixel.
                uint16_t pumpRow[kPumpGrid];
                uint16_t thickRow[kThickGrid];
                columnsAt<2>(pumpAt, y, pumpRow);
                columnsAt<1>(thickAt, y, thickRow);
                for (uint8_t x = 0; x < w; ++x)
                {
                    const int32_t n = across<2>(pumpRow, x);
                    idx_[y][x] = uint16_t(idx_[y][x] + (n - 128) * pump);
                    const int32_t thick = across<1>(thickRow, x);
                    const int32_t lit = thick > kThin ? ((thick - kThin) * 5) >> 1 : 0;
                    CRGB c = fromPalette(pal, uint8_t((idx_[y][x] >> 8) + shift));
                    c.nscale8_video(uint8_t(lit > 255 ? 255 : lit));
                    row[x] = c;
                }
                blurLine(w, kKeep, kSeep, [&](uint8_t x) -> CRGB& { return row[x]; }, core::kWrapX);
                for (uint8_t x = 0; x < w; ++x) f.at(x, y) = row[x];
            }
            CRGB* px = f.raw();
            uint16_t col[kSide];
            for (uint8_t x = 0; x < w; ++x)
            {
                for (uint8_t y = 0; y < h; ++y) col[y] = f.xy(x, y);
                blurLine(h, kKeep, kSeep, [&](uint8_t y) -> CRGB& { return px[col[y]]; });
            }
        }

    private:
        // A field sampled every 2^k pixels, bilinear between the four
        // samples around a pixel. First down the grid columns for row y
        // (weights sum to 2^k)...
        template <uint8_t k, uint8_t n>
        static void columnsAt(const uint8_t (&g)[n][n], uint8_t y, uint16_t (&out)[n])
        {
            constexpr uint8_t step = 1 << k;
            const uint8_t gy = y >> k;
            const uint8_t fy = y & (step - 1);
            const uint8_t gy1 = fy ? gy + 1 : gy;
            for (uint8_t i = 0; i < n; ++i) out[i] = uint16_t(g[gy][i] * (step - fy) + g[gy1][i] * fy);
        }

        // ...then across at pixel x, rounded back to the field's 0..255.
        template <uint8_t k, uint8_t n>
        static int32_t across(const uint16_t (&col)[n], uint8_t x)
        {
            constexpr uint8_t step = 1 << k;
            const uint8_t gx = x >> k;
            const int32_t fx = x & (step - 1);
            const uint8_t gx1 = fx ? gx + 1 : gx;
            return (int32_t(col[gx]) * (step - fx) + int32_t(col[gx1]) * fx + (step * step / 2)) >> (2 * k);
        }

        void loadPalette(CRGB (&pal)[16]) const
        {
            const TProgmemRGBPalette16* src = &RainbowColors_p;
            if (uint8_t(palette) == 1) src = &kPearl;
            if (uint8_t(palette) == 2) src = &kOil;
            for (uint8_t i = 0; i < 16; ++i) pal[i] = CRGB(FL_PGM_READ_DWORD_NEAR(&(*src)[0] + i));
        }

        // Moves a line of palette positions (Q8.8) by d (Q8 px) round a
        // torus: what leaves one edge comes back at the other, so no flat
        // block of new paint is ever pushed in. Positions are on a circle:
        // 250 and 6 are neighbours, and the blend takes the short way round.
        template <typename At>
        static void drag(uint8_t n, core::Q8 d, At at)
        {
            uint16_t tmp[kSide];
            for (uint8_t i = 0; i < n; ++i) tmp[i] = at(i);
            const int32_t whole = core::q8Floor(d);
            const int32_t frac = core::q8Frac(d);
            // Source index of pixel 0, wrapped once: a modulo per pixel is a
            // ROM division on the lamp, 512 of them a frame. A drag is a few
            // pixels, so even the one modulo per line is a loop of compares.
            int32_t s = -whole;
            while (s < 0) s += n;
            while (s >= n) s -= n;
            for (uint8_t i = 0; i < n; ++i)
            {
                const uint16_t a = tmp[s];
                const uint16_t b = tmp[s == 0 ? n - 1 : s - 1];
                const auto diff = int16_t(uint16_t(b - a));
                at(i) = uint16_t(a + ((diff * frac + 128) >> 8));
                if (++s == n) s = 0;
            }
        }

        uint32_t time_ = 0;
        core::Phase hue_;
        uint32_t rate_ = 1;
        int16_t drag_ = 0;
        int16_t speedSeen_ = -1;
        int16_t ampSeen_ = -1;
        uint16_t idx_[kSide][kSide] = {}; // palette position, Q8.8
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Soap, "Мыльные разводы", Patterns)
