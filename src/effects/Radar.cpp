// Radar: a phosphor radar scope. The beam sweeps round leaving an
// afterglow, faint range lines mark the distance, and targets drifting
// across the field light up as the beam passes them, then slowly fade until
// the next sweep finds them again.
//
// The lamp is a tube, so the scope is the panoramic kind (a B-scope, as on
// a real radar's range-bearing display): the bearing is the way round the
// lamp and the range is the height, near at the bottom. The beam is a
// vertical band that goes round and round the lamp, so whoever looks at it
// sees it pass, as from a lighthouse. A round screen on a flat square was
// cut at the joint and half of it faced nobody.
//
// Own implementation (the scope idea is the classic one, as in Aurora
// PatternRadar and zranger radar2d).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxTargets = 6;
    // Width of the beam's soft front edge, 16-bit angle: about 3/4 of a
    // column, so the beam glides from column to column even at speed.
    constexpr uint16_t kLead = 3000;
    // One column of bearing, 16-bit angle.
    constexpr uint16_t kColumn = 65536 / MATRIX_WIDTH;
    // Fixed point of a target's position: 1/65536 px.
    constexpr int32_t kPx = 65536;
    constexpr int32_t kRound = int32_t(MATRIX_WIDTH) * kPx;
    // Targets keep this far (px) inside the top and bottom rows.
    constexpr int32_t kRangeMin = kPx;
    constexpr int32_t kRangeMax = (MATRIX_HEIGHT - 2) * kPx;

    struct Target
    {
        int32_t x; // bearing, 0..kRound, 1/65536 px
        int32_t y; // range
        int8_t vx; // 1/65536 px per ms: 30 is about half a pixel a second
        int8_t vy;
        uint8_t bri;
        uint8_t hold; // 2 ms units the echo stays at full after a hit
    };

    struct Radar final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(trail, "Послесвечение", 1, 100, 35);
        PARAM(targets, "Цели", 0, kMaxTargets, 3);
        PARAM(phosphor, "Фосфор", core::Select{FSTR("Зелёный;Янтарный;Синий;Свой"), 0});
        PARAM(custom, "Свой цвет", core::Color{0xFF40C0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (auto& t : t_) spawn(t);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Clockwise seen from above, like a real scope: the beam angle
            // runs backwards.
            const uint16_t before = beam_.get();
            // 0.1..0.6 turns a second: a faster bright beam passes the viewer
            // often enough to read as a flashing lighthouse.
            const auto rate = int32_t(core::sliderMapF(speed, 100.0f, 600.0f));
            const uint16_t beam = beam_.advance(dtMs, -rate);
            const auto swept = uint16_t(before - beam);
            // Afterglow length as an angle; 16-bit for a smooth gradient.
            const auto glowLen = uint16_t((16 + (int32_t(trail) - 1) * 204 / 99) << 8);
            const CRGB tint = colour();

            for (uint8_t x = 0; x < f.width(); ++x)
            {
                // Angle the beam has travelled since it passed this column.
                // Once round the lamp is exactly one turn: no joint.
                const auto lag = uint16_t(uint16_t(x * kColumn) - beam);
                uint8_t sweep = 0;
                if (lag < glowLen)
                {
                    const auto g = uint8_t(255 - uint32_t(lag) * 255 / glowLen);
                    sweep = scale8(g, g); // phosphor decays fast, then lingers
                }
                else if (lag > uint16_t(65535 - kLead))
                {
                    // The beam has a soft front edge: a column brightens
                    // over a few degrees instead of snapping on, which at
                    // speed would read as a flicker.
                    sweep = uint8_t(uint32_t(lag - uint16_t(65535 - kLead)) * 255 / kLead);
                }
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    // The faint lit face of the tube and two range lines,
                    // a third and two thirds of the way out.
                    uint8_t v = qadd8(sweep, 3);
                    if (y == 5 || y == 10) v = qadd8(v, 16);
                    f.at(x, y) = phos(tint, v);
                }
            }

            drawTargets(f, dtMs, beam, swept, tint);
        }

    private:
        [[nodiscard]] CRGB colour() const
        {
            switch (uint8_t(phosphor))
            {
                case 3: return custom.rgb();
                case 1: return CRGB(255, 120, 0);
                case 2: return CRGB(40, 110, 255);
                default: return CRGB(40, 255, 70);
            }
        }

        // Phosphor brightness v in the tube's colour; the brightest part of
        // the trace burns towards white, as on a real screen.
        static CRGB phos(CRGB tint, uint8_t v)
        {
            CRGB c = tint;
            c.nscale8_video(v);
            if (v > 200)
            {
                const auto w = uint8_t((v - 200) * 2);
                c += CRGB(w, w, w);
            }
            return c;
        }

        static void spawn(Target& t)
        {
            // Anywhere round the lamp, at any range, heading somewhere slowly.
            t.x = int32_t(random16()) * MATRIX_WIDTH;
            t.y = kRangeMin + int32_t((uint32_t(random16()) * uint32_t((kRangeMax - kRangeMin) >> 8)) >> 8);
            t.vx = int8_t(int8_t(random8(61)) - 30);
            t.vy = int8_t(int8_t(random8(61)) - 30);
            t.bri = 0;
            t.hold = 0;
        }

        void drawTargets(core::Frame& f, uint16_t dtMs, uint16_t beam, uint16_t swept, CRGB tint)
        {
            const auto n = uint8_t(targets);
            // Targets switched back on must not flash up with the echo they
            // had when they were hidden.
            for (uint8_t i = shownN_; i < n; ++i) spawn(t_[i]);
            shownN_ = n;
            // An echo fades to about a third in two seconds, whatever dtMs.
            const uint8_t keep = uint8_t(255 - ((dtMs > 600 ? 600 : dtMs) + 3) / 6);
            for (uint8_t i = 0; i < n; ++i)
            {
                Target& t = t_[i];
                // A ship, not a fly: well under a pixel a second. It sails
                // on round the lamp; out of range it is gone, and a new one
                // appears somewhere.
                t.x += int32_t(t.vx) * dtMs;
                t.y += int32_t(t.vy) * dtMs;
                t.x %= kRound;
                if (t.x < 0) t.x += kRound;
                if (t.y < kRangeMin || t.y > kRangeMax) spawn(t);

                // The beam crossed the target's bearing this frame: echo.
                const auto bearing = uint16_t(t.x / MATRIX_WIDTH);
                // It stays at full for 300 ms, so it stands out once the
                // beam has moved on, then fades with the afterglow.
                if (uint16_t(uint16_t(beam + swept) - bearing) <= swept)
                {
                    t.bri = 255;
                    t.hold = 150;
                }
                else if (t.hold > 0)
                {
                    const uint16_t step = (dtMs + 1) >> 1;
                    t.hold = step >= t.hold ? 0 : uint8_t(t.hold - step);
                }
                else
                {
                    t.bri = scale8(t.bri, keep);
                }

                if (t.bri < 4) continue;
                // White-hot while fresh, cooling to the phosphor colour as
                // it fades, so an echo never looks like more trail.
                CRGB c = phos(tint, t.bri);
                const uint8_t w = scale8(scale8(t.bri, t.bri), 200);
                c += CRGB(w, w, w);
                core::discWu(f, t.x >> 8, t.y >> 8, core::q8(0.9), c, core::Blend::Max);
            }
        }

        Target t_[kMaxTargets] = {};
        core::Phase beam_;
        uint8_t shownN_ = 0; // targets drawn last frame
    };
}

REGISTER_EFFECT(Radar, "Радар", Geometry)
