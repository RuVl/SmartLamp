// Lava lamp: wax blobs warm up in the puddle at the bottom, swell, pinch off
// and rise, cool at the top and sink back, merging and splitting on the way.
// Both the wax and the liquid are the owner's colours.
//
// The lamp is a cylinder, and so is a lava lamp's glass: there are no side
// walls. Blobs meander round through the joint, push each other and merge
// across it (every x distance goes the short way round), and the puddle's
// surface is noise on a ring.
#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Noise.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxBlobs = 7;
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;

    // The field of one blob is (1 - d^2/R^2)^2 inside R = 1.5r, the Wyvill
    // kernel: smooth, zero at R, and free of the division per pixel that a
    // 1/d^2 metaball costs. 65536 is 1.0. A lone blob reaches the threshold at
    // d = r, (1 - 1/2.25)^2 = 0.309. The short reach keeps blobs apart until
    // they nearly touch; a longer one fuses the whole lamp into one lump.
    constexpr uint32_t kThreshold = 20227;
    // A wide soft rim: on 16x16 a hard-edged blob reads as a block of pixels.
    constexpr uint32_t kEdgeLo = kThreshold * 45 / 100;
    constexpr uint32_t kEdgeHi = kThreshold * 160 / 100;

    // core::dxWrap for the blobs' float physics: -8..8 columns.
    float dxRound(float dx)
    {
        if (!core::kWrapX) return dx;
        constexpr float w = float(kW);
        if (dx > w * 0.5f) dx -= w;
        else if (dx < -w * 0.5f) dx += w;
        return dx;
    }

    struct Blob
    {
        float x;
        float y;
        float vx;
        float vy;
        float r;
        float heat; // 0 cold .. 1 hot
        float rate; // how quickly this one heats and cools, so blobs fall out of step
        uint8_t pick; // where in the size range its radius sits
    };

    struct LavaLamp final : core::Effect
    {
        PARAM(wax, "Воск", core::Color{0xFF6000});
        PARAM(liquid, "Жидкость", core::Color{0x2C0014});
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Капли", 3, kMaxBlobs, 5);
        PARAM(size, "Размер", core::Range{12, 26, 15, 21});

        void begin(core::Frame& f) override
        {
            f.clear();
            spawn();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(count) != n_) spawn();
            if (int16_t(size) != sizeSeen_) resize();

            // A real lamp takes a minute for a round trip; 1 is near that, 100
            // about ten times quicker. On 16 LEDs real-lamp pace looks paused,
            // so the default runs about twice as fast as a real one.
            float dt = float(dtMs) * 0.001f * core::sliderMapF(speed, 0.6f, 6.0f);
            // Read divided by 25 and by 33 as noise coordinates: where both
            // come round.
            clock_ = (clock_ + uint32_t(dt * 1000.0f + 0.5f)) % (825u << 16);
            // Small steps keep the springs and drag stable after a long frame.
            while (dt > 0.0f)
            {
                const float h = dt > 0.04f ? 0.04f : dt;
                physics(h);
                dt -= h;
            }
            draw(f);
        }

    private:
        // Blobs already in the lamp stay where they are; only new ones
        // appear, so changing the count does not reshuffle the picture.
        void spawn()
        {
            const uint8_t from = n_;
            n_ = uint8_t(count);
            for (uint8_t i = from; i < n_; ++i)
            {
                Blob& b = blobs_[i];
                b.x = float(random8(160)) * 0.1f;
                b.y = float(random8(150)) * 0.1f;
                // Clearly warm low down and clearly cool up high, already at
                // its drift speed, so blobs pass each other from the first
                // second: one at the neutral heat would hang still for half a
                // minute, and the lamp would look paused.
                const float tint = float(random8(50)) * 0.004f;
                b.heat = b.y < 7.5f ? 0.75f + tint : 0.05f + tint;
                b.vx = 0;
                b.vy = (b.heat - 0.5f) * 1.6f;
                b.rate = 0.7f + float(random8(60)) * 0.01f;
                b.pick = random8();
            }
            resize();
        }

        void resize()
        {
            sizeSeen_ = size;
            const uint8_t lo = size.lo();
            const uint8_t hi = size.hi();
            for (uint8_t i = 0; i < n_; ++i)
                blobs_[i].r = float(lo + (int(hi - lo) * blobs_[i].pick) / 255) * 0.1f;
        }

        void physics(float dt)
        {
            for (uint8_t i = 0; i < n_; ++i)
            {
                Blob& b = blobs_[i];
                // The coil heats the bottom, the top is cool, and in between a
                // blob slowly loses what it has.
                if (b.y < 2.5f) b.heat += 0.30f * b.rate * dt;
                else if (b.y > 11.0f) b.heat -= 0.30f * b.rate * dt;
                else b.heat -= 0.03f * dt;
                b.heat = b.heat < 0 ? 0 : (b.heat > 1 ? 1 : b.heat);

                // Warm wax is lighter than the liquid, cold wax heavier; the
                // liquid is thick, so velocity follows buoyancy closely.
                b.vy += ((b.heat - 0.5f) * 2.4f - b.vy * 1.5f) * dt;
                // A slow sideways meander, different for every blob.
                const float wander = (float(core::noise8(uint16_t(i * 900), uint16_t(clock_ / 25))) - 128.0f) * (1.0f / 128.0f);
                b.vx += (wander * 0.6f - b.vx * 1.2f) * dt;

                // Blobs push each other aside rather than piling into one.
                for (uint8_t j = 0; j < n_; ++j)
                {
                    if (j == i) continue;
                    const float dx = dxRound(b.x - blobs_[j].x);
                    const float dy = b.y - blobs_[j].y;
                    const float near = (b.r + blobs_[j].r) * 0.9f;
                    if (dx * dx + dy * dy < near * near)
                        b.vx += (dx >= 0 ? 0.8f : -0.8f) * dt;
                }

                b.x += b.vx * dt;
                b.y += b.vy * dt;
                // No glass walls on a cylinder: round through the joint.
                if (b.x < 0) b.x += float(kW);
                else if (b.x >= float(kW)) b.x -= float(kW);
                // A blob sinks into the puddle and bumps against the cap.
                const float minY = -b.r * 0.4f;
                const float maxY = 15.5f - b.r * 0.3f;
                if (b.y < minY) { b.y = minY; b.vy = 0; }
                if (b.y > maxY) { b.y = maxY; b.vy = 0; }
            }
        }

        void draw(core::Frame& f)
        {
            // Per blob, once a frame: centre and radius in Q8, and 2^24 / R^2,
            // so the kernel below is multiplies only.
            core::Q8 cx[kMaxBlobs];
            core::Q8 cy[kMaxBlobs];
            uint32_t r2[kMaxBlobs];
            uint32_t inv[kMaxBlobs];
            uint8_t heat[kMaxBlobs];
            for (uint8_t i = 0; i < n_; ++i)
            {
                cx[i] = core::Q8(blobs_[i].x * 256.0f);
                cy[i] = core::Q8(blobs_[i].y * 256.0f);
                const auto R = uint32_t(blobs_[i].r * 1.5f * 256.0f); // R = 1.5r, Q8
                r2[i] = (R * R) >> 8;                                 // Q8
                inv[i] = (uint32_t(1) << 24) / (r2[i] == 0 ? 1 : r2[i]);
                heat[i] = uint8_t(blobs_[i].heat * 255.0f);
            }

            const CRGB waxC = wax.rgb();
            const CRGB liqC = liquid.rgb();
            const auto t8 = uint16_t(clock_ / 33);
            for (uint8_t x = 0; x < kW; ++x)
            {
                // The puddle's surface sways a little. The noise is read on a
                // ring, 40 units between columns as on the flat panel, so it
                // closes at the joint; time is the third axis.
                constexpr int32_t kRing = (int32_t(kW) * 40 * 10430) >> 16; // radius
                const auto a = uint16_t(uint32_t(x) * 65536u / kW);
                const auto u = uint16_t(32768 + ((kRing * core::icos16(a)) >> 15));
                const auto v = uint16_t(32768 + ((kRing * core::isin16(a)) >> 15));
                const uint16_t pool = uint16_t(330 + (core::noise8(u, v, t8) >> 1)); // rows x 256
                // A blob's distance across the lamp is the same in the whole
                // column: worked out (the short way round) once per column.
                int32_t dxs[kMaxBlobs];
                for (uint8_t i = 0; i < n_; ++i) dxs[i] = core::dxWrapQ8(core::q8(int(x)) - cx[i]);
                for (uint8_t y = 0; y < kH; ++y)
                {
                    const core::Q8 py = core::q8(int(y));
                    // The puddle: past the threshold below its surface, fading
                    // out a row and a half above it, so a blob sitting on it
                    // melts in and one rising out of it pinches off.
                    const int32_t above = int32_t(py) - int32_t(pool);
                    uint32_t field = 0;
                    if (above < 384)
                    {
                        const int32_t p = int32_t(kThreshold) - (above * int32_t(kThreshold) / 384);
                        field = uint32_t(p < 0 ? 0 : (p > int32_t(kThreshold * 3) ? kThreshold * 3 : p));
                    }
                    uint32_t warm = field * 255; // the puddle is as hot as it gets
                    for (uint8_t i = 0; i < n_; ++i)
                    {
                        const int32_t dx = dxs[i];
                        const int32_t dy = py - cy[i];
                        const uint32_t d2 = uint32_t((dx * dx + dy * dy) >> 8);
                        if (d2 >= r2[i]) continue;
                        const uint32_t s = ((r2[i] - d2) * inv[i]) >> 16; // 0..256
                        const uint32_t k = s * s;                          // 0..65536
                        field += k;
                        warm += k * heat[i];
                    }
                    f.at(x, y) = shade(field, warm, y, waxC, liqC);
                }
            }
        }

        static CRGB shade(uint32_t field, uint32_t warm, uint8_t y, CRGB waxC, CRGB liqC)
        {
            // The liquid is lit from below by the coil.
            CRGB liq = liqC;
            liq.nscale8_video(uint8_t(60 + (kH - 1 - y) * 11));
            if (field <= kEdgeLo) return liq;

            const uint8_t hot = uint8_t(warm / field);
            // Deeper inside a blob is brighter: it reads as a lump, not a cut-out.
            constexpr uint32_t kCore = kThreshold * 2;
            const uint32_t depth = field >= kCore ? 255 : ((field - kEdgeLo) * 255) / (kCore - kEdgeLo);
            CRGB w = waxC;
            w.nscale8_video(uint8_t(60 + (depth * 195 >> 8)));
            // Hot wax glows towards yellow; cold wax keeps its colour. Any
            // whiter, and the puddle behind the shade is a pale peach.
            w = blend(w, CRGB(255, 165, 45), uint8_t(hot / 3));
            if (field >= kEdgeHi) return w;
            const auto a = uint8_t(((field - kEdgeLo) * 255) / (kEdgeHi - kEdgeLo));
            return blend(liq, w, ease8InOutQuad(a));
        }

        Blob blobs_[kMaxBlobs] = {};
        uint32_t clock_ = 0; // ms of lamp time, scaled by the speed
        int16_t sizeSeen_ = -1;
        uint8_t n_ = 0;
    };
}

// store: Капли воска нагреваются внизу, всплывают, сливаются и снова тонут; цвет воска и жидкости выбираете вы.
// store-version: 1
REGISTER_EFFECT(LavaLamp, "Лавовая лампа", Light)
