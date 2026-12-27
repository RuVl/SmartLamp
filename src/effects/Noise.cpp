// 3D Perlin noise through a palette: lava, clouds, ocean, plasma and the rest
// of the classic FastLED NoisePlusPalette family. One engine, one Select.
//
// The picture must flow, not flicker. Two things make noise flicker on 16x16:
// moving through z (which reshapes the field in place) by more than a few
// percent of a lattice cell per frame, and a striped palette that turns a
// small change of the noise value into a black/colour flip. So z moves at most
// ~1/10 of a cell per frame, most of the motion is a sideways drift (which the
// eye reads as movement), and the field is low-passed in time at every speed.
//
// The lamp is a cylinder, so the field is sampled on a ring (core::CylNoise):
// the sideways drift turns the ring, and the morph that a flat panel took
// from z comes from sliding the ring's centre - the third axis is the height.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    struct Noise final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 30);
        PARAM(scale, "Масштаб", 1, 100, 25);
        PARAM(palette, "Палитра", core::Select{
            FSTR("Плазма;Лава;Облака;Океан;Лес;Радуга;Павлин;Зебра;Безумие"), 0});

        void begin(core::Frame&) override
        {
            turn_ = uint32_t(random16()) << 8;
            y_ = uint32_t(random16()) << 8;
            cu_ = uint32_t(random16()) << 8;
            cv_ = uint32_t(random16()) << 8;
            primed_ = false;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int which = int(palette);
            if (which != loaded_) load(which);
            if (which == Madness) madness(dtMs);

            sample(f, dtMs);
            draw(f, which, dtMs);
        }

    private:
        enum Which : int { Plasma, Lava, Clouds, Ocean, Forest, RainbowP, Peacock, Zebra, Madness };
        static constexpr uint16_t kMadBlendMs = 3000;
        static constexpr uint16_t kMadCycleMs = 9000;
        // Madness wanders between the saturated palettes only - Plasma, Lava,
        // Ocean, Forest, Rainbow: clouds and zebra are near-grey and read as
        // mud halfway through a blend, peacock's stripes as grain.
        static int pickMad()
        {
            const uint8_t r = random8(5);
            return r < Clouds ? r : r + 1;
        }

        static void fillPalette(CRGBPalette16& p, int which)
        {
            switch (which)
            {
            case Lava: p = LavaColors_p; break;
            case Clouds: p = CloudColors_p; break;
            case Ocean: p = OceanColors_p; break;
            case Forest: p = ForestColors_p; break;
            case RainbowP: p = RainbowColors_p; break;
            case Peacock: p = RainbowStripeColors_p; break;
            case Zebra:
                fill_solid(p.entries, 16, CRGB::Black);
                p[0] = p[4] = p[8] = p[12] = CRGB::White;
                break;
            default: p = PartyColors_p; break;
            }
        }

        // Lava, clouds and the like are meant to sit still in hue; the rainbow
        // family cycles through its palette over time.
        static bool cycles(int which)
        {
            return which == RainbowP || which == Peacock || which == Zebra || which == Plasma || which == Madness;
        }

        // A striped palette flips black/colour every 32 (Peacock) or 64 (Zebra)
        // index steps: the noise is spread over part of the wheel there so a
        // stripe is a shape, not a shimmer. Madness does the same because its
        // palettes change underneath and the hue keeps turning: half the
        // wheel at a time is plenty of colour.
        static uint8_t spread(int which)
        {
            return which == Peacock ? 96 : which == Zebra || which == Madness ? 128 : 255;
        }

        void load(int which)
        {
            if (which == Madness)
            {
                // Start from the palette on screen and blend away from it.
                madFrom_ = uint8_t(loaded_ < 0 || loaded_ == Madness ? Plasma : loaded_);
                madTo_ = uint8_t(pickMad());
                madT_ = 0;
            }
            fillPalette(pal_, which == Madness ? madFrom_ : which);
            loaded_ = which;
        }

        // Madness: the scale breathes and the palette wanders on its own:
        // a straight RGB cross-fade of two catalogue palettes over ~3 s, then
        // ~6 s of rest on the new one.
        void madness(uint16_t dtMs)
        {
            breath_.advance(dtMs, 50); // one breath in 20 s
            madT_ = uint16_t(madT_ + dtMs);
            if (madT_ >= kMadCycleMs)
            {
                madT_ = 0;
                madFrom_ = madTo_;
                do madTo_ = uint8_t(pickMad()); while (madTo_ == madFrom_);
            }
            const uint16_t t = madT_ < kMadBlendMs ? madT_ : kMadBlendMs;
            const auto amount = uint8_t(ease8InOutCubic(uint8_t((uint32_t(t) * 255) / kMadBlendMs)));
            CRGBPalette16 from;
            CRGBPalette16 to;
            fillPalette(from, madFrom_);
            fillPalette(to, madTo_);
            for (uint8_t k = 0; k < 16; ++k) pal_[k] = blend(from[k], to[k], amount);
        }

        void sample(core::Frame& f, uint16_t dtMs)
        {
            const int16_t sp = speed;
            const int16_t sv = scale;
            if (sp != speedSeen_ || sv != scaleSeen_)
            {
                speedSeen_ = sp;
                scaleSeen_ = sv;
                // z in 1/256 noise units per ms: 0.02..0.6 units, i.e. 0.3..9
                // units (1/800..1/28 of a lattice cell) per 16 ms frame; faster
                // than that the plasma no longer flows, it flickers.
                zRate_ = uint16_t(core::sliderMapF(sp, 5.0f, 150.0f) + 0.5f);
                // Noise units per pixel: 1 is one lattice cell across the
                // lamp (a single slow blob), 100 eight cells (fine grain).
                sc_ = core::sliderMap(sv, 16, 80);
                // The rainbow family turns once in ~50 s at speed 1, ~13 s at
                // the default and ~5 s at 100.
                hueRate_ = uint16_t(core::sliderMapF(sp, 20.0f, 200.0f) + 0.5f);
            }
            uint16_t sc = sc_;
            if (loaded_ == Madness)
                sc = uint16_t((uint32_t(sc) * (128 + ((core::wave8(breath_.get()) * 3) >> 2))) >> 8); // 0.5x..1.25x: finer is grain

            // Drift sideways at about the pace of the morph: in noise units,
            // so a coarse field (small sc) slides by more pixels than a fine one.
            const uint32_t dz = uint32_t(zRate_) * (dtMs > 1000 ? 1000 : dtMs);
            // Stripes turn every change of shape into a black/colour edge
            // sweeping past: they morph at half the pace and keep the drift.
            const uint32_t dm = loaded_ == Peacock || loaded_ == Zebra ? dz / 2 : dz;
            // The centre slides along a fixed direction: on two sides of the
            // ring that moves the samples along it (a drift), on the other two
            // through new noise (the morph). The turn below carries those
            // sides round the lamp, so no side keeps the faster drift.
            cu_ += dm * 7 / 8;
            cv_ += dm / 2;
            // 3/4 dz noise units sideways, sc of them a column, 4096 turn
            // units a column; Q8.
            turn_ += dz * (3 * 4096 / 4) / sc;
            y_ -= dz / 2;

            core::CylNoise ring;
            ring.setup(sc, uint16_t(turn_ >> 8), uint16_t(cu_ >> 8), uint16_t(cv_ >> 8));
            const auto y0 = uint16_t(y_ >> 8);
            // Temporal low-pass: what the eye would call motion blur. Keeps
            // what remains of z flicker under the visible threshold at any speed.
            const uint8_t keep = primed_ ? uint8_t(255 - core::dtFade(dtMs, 110)) : 0;
            for (uint8_t i = 0; i < f.width(); ++i)
            {
                const uint16_t u = ring.u(i);
                const uint16_t v = ring.v(i);
                for (uint8_t j = 0; j < f.height(); ++j)
                {
                    uint8_t data = inoise8(u, v, uint16_t(y0 + sc * j));
                    // Stretch the middling noise range towards the ends.
                    data = qsub8(data, 16);
                    data = qadd8(data, scale8(data, 39));
                    noise_[i][j] = uint8_t(blend8(data, noise_[i][j], keep));
                }
            }
            primed_ = true;
        }

        void draw(core::Frame& f, int which, uint16_t dtMs)
        {
            const uint8_t hue = cycles(which) ? uint8_t(hue_.advance(dtMs, hueRate_) >> 8) : 0;
            const uint8_t span = spread(which);
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            for (uint8_t x = 0; x < w; ++x)
                for (uint8_t y = 0; y < h; ++y)
                {
                    // The hue is the same field turned half round the lamp
                    // and upside down: a second field for free, so dark and
                    // bright do not follow hue. It is as seamless as the
                    // first, and it drifts the other way up.
                    const uint8_t back = uint8_t(x + w / 2 < w ? x + w / 2 : x + w / 2 - w);
                    const uint8_t index = uint8_t(scale8(noise_[back][h - 1 - y], span) + hue);
                    uint8_t bri = noise_[x][y];
                    // Palettes carry their own light/dark range; only dim the low half.
                    bri = bri > 127 ? 255 : dim8_raw(uint8_t(bri * 2));
                    f.at(x, y) = ColorFromPalette(pal_, index, bri);
                }
        }

        uint8_t noise_[MATRIX_WIDTH][MATRIX_HEIGHT] = {};
        CRGBPalette16 pal_{PartyColors_p};
        uint32_t turn_ = 0; // the ring's turn, Q8 (65536 << 8 = once round)
        uint32_t y_ = 0; // noise coordinates, 1/256 units: the height axis
        uint32_t cu_ = 0; // and the ring's centre
        uint32_t cv_ = 0;
        core::Phase hue_;
        core::Phase breath_;
        uint16_t zRate_ = 0;
        uint16_t sc_ = 0;
        uint16_t hueRate_ = 0;
        uint16_t madT_ = 0; // ms into the current blend-and-rest cycle
        uint8_t madFrom_ = Plasma;
        uint8_t madTo_ = Plasma;
        int16_t speedSeen_ = -1;
        int16_t scaleSeen_ = -1;
        int loaded_ = -1;
        bool primed_ = false;
    };
}

REGISTER_EFFECT(Noise, "Шум 3D", Blends)
