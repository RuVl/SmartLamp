// Heart: a heart beating with a lub-dub, swelling and glowing, a heart-shaped
// ring of light spreading out after each beat. The button knocks three quick
// beats.
#include <FastLED.h>

#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    // The heart is a square turned 45 degrees with a disc on each upper side
    // (the classic construction), measured as a signed distance in Q8 pixels:
    // negative inside. A distance, not a bitmap, because the beat scales it
    // smoothly, the edge comes out anti-aliased, and the halo is simply the
    // set of points at a growing distance - a ring the shape of the heart.
    //
    // The textbook proportions leave a cleft a fraction of a pixel deep, which
    // a 16x16 heart loses: the discs sit further apart and lower here, and the
    // square's top corner is cut off where they meet. 14.2 px wide, 11 tall
    // as designed; drawn at kSize of that (below).
    constexpr core::Q8 kSide = core::q8(7.6);
    constexpr core::Q8 kHalf = kSide / 2;
    constexpr core::Q8 kTip = core::q8(-5.8);     // bottom point, below the centre
    constexpr core::Q8 kLobeX = core::q8(3.5);
    constexpr core::Q8 kLobeY = core::q8(1.6);
    constexpr core::Q8 kLobeR = core::q8(3.6);
    constexpr core::Q8 kCleft = core::q8(2.44);   // where the discs cross at u = 0
    constexpr int32_t kInvSqrt2 = 181;            // 1/sqrt(2) in Q8
    // The lamp is a cylinder: from any one side about ten columns face the
    // eye, and a 13.6-px heart curved its lobes away round the sides. Drawn
    // at 0.8 it is ~11.4 px wide and both lobes sit on the visible front;
    // the lobes are set wider apart than before so the cleft between them
    // stays two pixels deep at that size.
    constexpr int32_t kSize = 205; // Q8

    core::Q8 heartDistance(core::Q8 u, core::Q8 v)
    {
        if (u < 0) u = -u; // symmetric
        // The square, in coordinates along its sides.
        const core::Q8 a = ((u + v - kTip) * kInvSqrt2) >> 8;
        const core::Q8 b = ((-u + v - kTip) * kInvSqrt2) >> 8;
        const core::Q8 qx = (a > kHalf ? a - kHalf : kHalf - a) - kHalf;
        const core::Q8 qy = (b > kHalf ? b - kHalf : kHalf - b) - kHalf;
        const core::Q8 outside = core::Q8(core::hypot32(qx > 0 ? qx : 0, qy > 0 ? qy : 0));
        const core::Q8 in = qx > qy ? qx : qy;
        core::Q8 box = outside + (in < 0 ? in : 0);
        if (v - kCleft > box) box = v - kCleft; // cut at the cleft
        const core::Q8 lobe = core::Q8(core::hypot32(u - kLobeX, v - kLobeY)) - kLobeR;
        return box < lobe ? box : lobe;
    }

    // A smooth bump of half-width w around c: (1 - x^2)^2.
    float bump(float phase, float c, float w)
    {
        const float x = (phase - c) / w;
        if (x <= -1.0f || x >= 1.0f) return 0.0f;
        const float k = 1.0f - x * x;
        return k * k;
    }

    constexpr uint16_t kHaloMs = 600;
    constexpr uint16_t kKnockMs = 340;
    constexpr uint8_t kKnocks = 3;

    struct Heart final : core::Effect
    {
        // Up to 120: faster, the lub and dub become red flashes several times a
        // second over most of the lamp - too much for a photosensitive eye.
        PARAM(bpm, "Пульс", 40, 120, 64);
        PARAM(halo, "Ореол", core::Switch{true});
        PARAM(color, "Цвет", core::Color{0xFF0020});
        PARAM(knock, "Тук-тук", core::Button{});

        void begin(core::Frame& f) override { f.clear(); }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (knock.pressed() && knockMs_ == 0) knockMs_ = 1;

            float pulse = 0.0f;
            float dub = 0.0f;
            bool beat = false;
            if (knockMs_ > 0)
            {
                // Three quick, strong beats, then the regular rhythm again
                // from a pause.
                const uint16_t before = knockMs_;
                knockMs_ = uint16_t(knockMs_ + dtMs);
                if (knockMs_ >= kKnocks * kKnockMs)
                {
                    knockMs_ = 0;
                    beat_.set(32768);
                }
                else
                {
                    beat = before == 1 || before / kKnockMs != knockMs_ / kKnockMs;
                    pulse = 1.3f * bump(float(knockMs_ % kKnockMs) / kKnockMs, 0.08f, 0.16f);
                    strong_ = true;
                }
            }
            if (knockMs_ == 0)
            {
                const uint16_t before = beat_.get();
                const uint16_t ph = beat_.advance(dtMs, core::bpm(bpm));
                beat = ph < before; // wrapped: a new heartbeat
                // Lub, then a softer dub a quarter of a beat later. The bumps
                // straddle the wrap so the lub swells in rather than snapping.
                const float p = float(ph) / 65536.0f;
                pulse = bump(p, 0.05f, 0.09f) + bump(p, 1.05f, 0.09f);
                dub = bump(p, 0.27f, 0.08f);
                if (beat) strong_ = false;
            }
            if (beat) haloMs_ = 0;
            else if (haloMs_ < kHaloMs) haloMs_ = uint16_t(haloMs_ + dtMs);

            draw(f, pulse, dub);
        }

    private:
        void draw(core::Frame& f, float pulse, float dub)
        {
            const CRGB base = color.rgb();
            // Scale and brightness swell with the beat.
            // The dub swells the heart but barely brightens it: one flash per
            // beat, not two.
            const float scale = 1.0f + 0.12f * (pulse + 0.6f * dub);
            const auto inv = int32_t(256.0f / scale) * 256 / kSize; // Q8
            const auto scl = int32_t(256.0f * scale) * kSize / 256; // Q8
            const auto level = uint8_t(pulse > 1.0f ? 255 : 165 + int(90.0f * pulse + 20.0f * dub));
            const auto bloom = uint8_t(pulse > 1.0f ? 110 : 25 + int(85.0f * pulse + 15.0f * dub));

            // The halo: a ring spreading 7 px out from the edge, fading.
            const bool ring = halo.on() && haloMs_ < kHaloMs;
            const core::Q8 ringAt = core::Q8((uint32_t(haloMs_) * 7 * 256) / kHaloMs);
            const uint32_t left = kHaloMs - haloMs_;
            const auto ringLevel = uint8_t(((left * left) / kHaloMs * (strong_ ? 255 : 170)) / kHaloMs);

            CRGB lit = base;
            lit.nscale8_video(level);
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // Pixel offset from the centre, shrunk by the beat's scale:
                    // sampling a smaller heart is drawing a bigger one.
                    const core::Q8 u = ((core::q8(int(x)) - core::q8(7.5)) * inv) >> 8;
                    const core::Q8 v = ((core::q8(int(y)) - core::q8(7.5)) * inv) >> 8;
                    const core::Q8 d = (heartDistance(u, v) * scl) >> 8; // back in pixels

                    CRGB c = CRGB::Black;
                    if (d < core::q8(0.5))
                    {
                        // Inside, with a soft highlight on the upper left lobe
                        // that makes it read as a rounded thing.
                        c = lit;
                        const core::Q8 hx = u + kLobeX;
                        const core::Q8 hy = v - kLobeY - core::q8(0.6);
                        const int32_t r2 = (hx * hx + hy * hy) >> 8;
                        constexpr int32_t kSpot = core::q8(2.6) * core::q8(2.6) >> 8;
                        if (r2 < kSpot) c = blend(c, CRGB::White, uint8_t(((kSpot - r2) * 70) / kSpot));
                        // Anti-aliased edge over the last pixel.
                        if (d > -core::q8(0.5)) c.nscale8_video(uint8_t((core::q8(0.5) - d) * 255 / 256));
                    }
                    if (d > -core::q8(0.5))
                    {
                        // A glow around the heart that breathes with the beat.
                        const core::Q8 out = d < 0 ? 0 : d;
                        if (out < core::q8(2))
                        {
                            const auto g = uint8_t(255 - (out * 255) / core::q8(2));
                            CRGB k = base;
                            k.nscale8_video(scale8(scale8(g, g), bloom));
                            c += k;
                        }
                        if (ring)
                        {
                            const core::Q8 off = d > ringAt ? d - ringAt : ringAt - d;
                            if (off < core::q8(1.2))
                            {
                                const auto a = uint8_t(255 - (off * 255) / core::q8(1.2));
                                CRGB k = base;
                                k.nscale8_video(scale8(a, ringLevel));
                                c += k;
                            }
                        }
                    }
                    f.at(x, y) = c;
                }
        }

        core::Phase beat_;
        uint16_t haloMs_ = kHaloMs;
        uint16_t knockMs_ = 0;
        bool strong_ = false;
    };
}

REGISTER_EFFECT(Heart, "Сердце", Light)
