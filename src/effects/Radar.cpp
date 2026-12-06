// Radar: a phosphor radar scope. The beam sweeps round leaving an
// afterglow, faint range rings mark the distance, and targets drifting
// across the field light up as the beam passes them, then slowly fade until
// the next sweep finds them again.
//
// Own implementation (the scope idea is the classic one, as in Aurora
// PatternRadar and zranger radar2d).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Polar.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxTargets = 6;
    // Scope radius in polar-table units (16 per pixel): the whole width.
    constexpr uint8_t kScope = 120;
    // Targets stay this far from the centre (Q8 px), inside the scope.
    constexpr int32_t kTargetMax = core::q8(6.3);
    // Width of the beam's soft front edge, 16-bit angle (about 8 degrees).
    constexpr uint16_t kLead = 1500;

    struct Target
    {
        int32_t x; // offset from the centre, 1/65536 px
        int32_t y;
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
            // Clockwise, like a real scope: the beam angle runs backwards.
            const uint16_t before = beam_.get();
            const auto rate = int32_t(core::sliderMapF(speed, 100.0f, 2000.0f));
            const uint16_t beam = beam_.advance(dtMs, -rate);
            const auto swept = uint16_t(before - beam);
            // Afterglow length as an angle; 16-bit for a smooth gradient.
            const auto glowLen = uint16_t((16 + (int32_t(trail) - 1) * 204 / 99) << 8);
            const CRGB tint = colour();

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t r = core::polarRadius(x, y);
                    CRGB& px = f.at(x, y);
                    if (r > kScope + 8)
                    {
                        px = CRGB::Black;
                        continue;
                    }
                    // Angle the beam has travelled since it passed here.
                    const auto lag = uint16_t((uint16_t(core::polarAngle(x, y)) << 8) - beam);
                    uint8_t v = 0;
                    if (lag < glowLen)
                    {
                        const auto g = uint8_t(255 - uint32_t(lag) * 255 / glowLen);
                        v = scale8(g, g); // phosphor decays fast, then lingers
                    }
                    else if (lag > uint16_t(65535 - kLead))
                    {
                        // The beam has a soft front edge: a pixel brightens
                        // over a few degrees instead of snapping on, which
                        // at speed would read as a flicker.
                        v = uint8_t(uint32_t(lag - uint16_t(65535 - kLead)) * 255 / kLead);
                    }
                    // The faint lit face of the tube and two range rings.
                    v = qadd8(v, 3);
                    if (r > 58 && r < 70) v = qadd8(v, 16);
                    if (r > 106) v = qadd8(v, 16);
                    // Soft edge of the round screen.
                    if (r > kScope - 8) v = scale8(v, uint8_t((kScope + 8 - r) * 16 - 1));
                    px = phos(tint, v);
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
            // Somewhere inside the scope, heading somewhere slowly.
            const uint16_t a = random16();
            const int32_t d = core::q8(1.5) + int32_t(random16(uint16_t(kTargetMax - core::q8(1.5))));
            t.x = core::q8Cos(a, d) << 8;
            t.y = core::q8Sin(a, d) << 8;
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
                // A ship, not a fly: well under a pixel a second.
                t.x += int32_t(t.vx) * dtMs;
                t.y += int32_t(t.vy) * dtMs;
                const core::Q8 x = t.x >> 8;
                const core::Q8 y = t.y >> 8;
                if (core::hypot32(x, y) > uint32_t(kTargetMax)) spawn(t);

                // The beam crossed the target's bearing this frame: echo.
                const uint16_t bearing = core::angle16(x, y);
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
                core::discWu(f, core::q8(7.5) + x, core::q8(7.5) + y, core::q8(0.9), c, core::Blend::Max);
            }
        }

        Target t_[kMaxTargets] = {};
        core::Phase beam_;
        uint8_t shownN_ = 0; // targets drawn last frame
    };
}

REGISTER_EFFECT(Radar, "Радар", Geometry)
