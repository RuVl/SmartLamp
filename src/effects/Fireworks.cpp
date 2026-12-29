// Fireworks over a town at night: now and then a rocket climbs and opens into
// a peony, a ring, a golden willow or crackling glitter; the sparks fall under
// gravity and drag. Between them there is a night to look at: a deep blue sky
// with a few stars, houses with lit windows on the horizon and a river that
// mirrors the sky. "Город" off leaves the sky alone.
//
// The lamp is a tube: rockets go up all round it, though most of them where
// they are seen, on the front; sparks fly across the joint, and the river's ripple borrows light from the other side of it.
//
// Ideas: jasoncoon's fireworks gist, WLED's particle-system fireworks. Own
// implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    // Rockets and sparks share one pool; 10 bytes each.
    constexpr uint8_t kPool = 48;

    enum Kind : uint8_t
    {
        kRocket = 0,
        kSpark = 1,  // peony and ring sparks, rocket exhaust
        kWillow = 2, // gold, heavy drag, long drooping trails
        kCrackle = 3, // goes out in white glitter
    };

    enum Burst : uint8_t
    {
        kMix = 0,
        kPeony,
        kRing,
        kWillowBurst,
        kCrackleBurst,
    };

    // Skyline for "Город": building height above the horizon per column, and
    // which floors have a lit window (bit 0 = the lowest floor). Houses are two
    // or three columns wide: narrower ones run together behind the shade.
    const uint8_t kSkyline[16] CORE_PROGMEM = {2, 2, 4, 4, 3, 3, 1, 1, 2, 2, 5, 5, 3, 3, 3, 2};
    const uint8_t kWindows[16] CORE_PROGMEM = {0b00, 0b10, 0b0010, 0b0, 0b0, 0b100, 0b0, 0b0,
                                               0b01, 0b00, 0b01000, 0b00010, 0b0, 0b010, 0b0, 0b01};

    constexpr int8_t kHorizon = 3; // first sky row in "Город"; rows below are the river

    struct Particle
    {
        int16_t x, y;   // Q8.8 px
        int16_t vx, vy; // Q8.8 px/s
        uint8_t life;   // 0 = free slot; brightness follows it down
        uint8_t meta;   // hue in the top six bits, Kind in the low two
    };

    // v (Q8.8 px/s) over dt ms -> Q8.8 px, rounded: 1049 / 2^20 is 1/1000.
    // 64-bit: v x dt x 1049 leaves int32 for a fast rocket and a long frame.
    inline int32_t travel(int32_t v, uint16_t dtMs)
    {
        return int32_t((int64_t(v) * dtMs * 1049 + (int64_t(1) << 19)) >> 20);
    }

    // Physics never steps more than this at once: a 1 s hitch with a drag of
    // 6/s in one Euler step would reverse every spark.
    constexpr uint16_t kMaxStepMs = 40;

    struct Fireworks final : core::Effect
    {
        PARAM(rate, "Запуски", 1, 100, 40);
        PARAM(size, "Размер", 1, 100, 50);
        PARAM(type, "Тип", core::Select{FSTR("Микс;Пион;Кольцо;Ива;Треск"), 0});
        PARAM(gravity, "Гравитация", 1, 100, 35);
        PARAM(city, "Город", core::Switch{true});
        PARAM(fire, "Запустить", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Particle& p : pool_) p.life = 0;
            nextMs_ = 300; // the first rocket goes up almost at once
            glow_ = 0;
            flash_ = 0;
        }

        // One rocket now; the auto timer calls it. A rocket may take a dim
        // spark's slot, never another rocket's.
        void launch()
        {
            Particle* r = take(true);
            if (r == nullptr) return;
            const bool town = city.on();
            const int16_t floor = town ? kHorizon : 0;
            const uint8_t apex = town ? uint8_t(random8(11, 15)) : uint8_t(random8(9, 13));
            // Three in four on the front of the lamp.
            r->x = int16_t(random8() < 192 ? cols_ * 48 + random16(uint16_t(cols_ * 160)) : random16(uint16_t(cols_ * 256)));
            r->y = int16_t(floor * 256 - 128);
            r->vx = int16_t(random8(160)) - 80;
            // Climb to the apex: v0 = sqrt(2 g h), in Q8.8 px/s.
            const uint32_t h = uint32_t(apex - floor) * 256;
            r->vy = int16_t(core::isqrt32(2 * uint32_t(g_) * h));
            r->life = 255;
            r->meta = uint8_t((random8() & 0xFC) | kRocket);
        }

        // A volley of three rockets: the «Запустить» button.
        void volley()
        {
            for (uint8_t i = 0; i < 3; ++i) launch();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            configure();
            cols_ = f.width();
            if (fire.pressed()) volley();

            // Rockets go up at random intervals around the mean rate, so
            // bursts do not tick like a metronome.
            if (nextMs_ <= dtMs)
            {
                launch();
                nextMs_ = uint16_t((uint32_t(periodMs_) * random8(96, 255)) >> 7) + 1;
            }
            else
            {
                nextMs_ = uint16_t(nextMs_ - dtMs);
            }

            f.fade(core::dtFade(dtMs, 24));
            const bool town = city.on();
            twinkle_ += dtMs;
            sky(f, town ? kHorizon : 0);

            const uint16_t sim = dtMs > kMaxStepMs ? kMaxStepMs : dtMs;
            for (uint8_t i = 0; i < kPool; ++i)
            {
                Particle& p = pool_[i];
                if (p.life == 0) continue;
                step(f, p, i, sim);
            }

            // The light of a burst on the town: up in a tenth of a second, down in
            // a second or two.
            if (flash_ > glow_)
            {
                glow_ = qadd8(glow_, uint8_t(dtMs > 100 ? 255 : dtMs * 5 / 2));
                if (glow_ >= flash_) flash_ = 0;
            }
            else glow_ = scale8(glow_, core::dtFade(dtMs, 6) ^ 0xFF);
            if (town)
            {
                skyline(f);
                river(f, dtMs);
            }
        }

    private:
        void configure()
        {
            if (rate != rateSeen_)
            {
                rateSeen_ = rate;
                // A rocket every 12 s at 1, 3.5 s at the default, 0.5 s at 100.
                periodMs_ = core::sliderMap(rateSeen_, 12000, 500);
            }
            if (gravity != gravitySeen_)
            {
                gravitySeen_ = gravity;
                // ~7 px/s^2 at the middle: a rocket climbs for about 1.5 s.
                g_ = uint16_t(core::sliderMapF(gravitySeen_, 3.0f, 16.0f) * 256.0f);
            }
            if (size != sizeSeen_)
            {
                sizeSeen_ = size;
                burstV_ = uint16_t(core::sliderMapF(sizeSeen_, 5.0f, 16.0f) * 256.0f);
            }
        }

        // A free slot, or - when `steal` - the dimmest spark if the pool is
        // full: a dying spark vanishing is invisible, a burst cut short is not.
        Particle* take(bool steal)
        {
            Particle* dimmest = nullptr;
            for (Particle& p : pool_)
            {
                if (p.life == 0) return &p;
                if (steal && (p.meta & 3) != kRocket && (dimmest == nullptr || p.life < dimmest->life)) dimmest = &p;
            }
            return dimmest;
        }

        void spark(int16_t x, int16_t y, int16_t vx, int16_t vy, uint8_t life, uint8_t hue, Kind kind,
                   bool steal = true)
        {
            Particle* s = take(steal);
            if (s == nullptr) return;
            *s = Particle{x, y, vx, vy, life, uint8_t((hue & 0xFC) | kind)};
        }

        void burst(const Particle& r)
        {
            auto kind = Burst(uint8_t(type));
            if (kind == kMix) kind = Burst(random8(kPeony, kCrackleBurst + 1));
            const uint8_t hue = r.meta & 0xFC;
            const uint8_t n = kind == kRing ? 16 : (kind == kWillowBurst ? 12 : 20);
            const uint8_t turn = random8();
            for (uint8_t i = 0; i < n; ++i)
            {
                const uint8_t a = uint8_t(turn + i * 256 / n + random8(8));
                uint16_t v = burstV_;
                Kind k = kSpark;
                uint8_t h = hue;
                switch (kind)
                {
                case kPeony: // a filled sphere; some get the second colour
                    v = uint16_t((uint32_t(v) * random8(150, 255)) >> 8);
                    if (i & 1) h = uint8_t(hue + 32);
                    break;
                case kRing: // one speed: a clean ring
                    break;
                case kWillowBurst:
                    // Slow and heavy: they open a little, then hang and fall.
                    v = uint16_t((uint32_t(v) * random8(150, 200)) >> 7);
                    k = kWillow;
                    h = 28;
                    break;
                default: // crackle
                    v = uint16_t((uint32_t(v) * random8(130, 255)) >> 8);
                    k = kCrackle;
                    break;
                }
                const int16_t vx = int16_t((int32_t(core::icos8(a)) - 128) * v / 128);
                const int16_t vy = int16_t((int32_t(core::isin8(a)) - 128) * v / 128);
                spark(r.x, r.y, int16_t(vx + r.vx), int16_t(vy + r.vy), 255, h, k);
            }
            flash_ = 200;
            glowHue_ = kind == kWillowBurst ? 28 : hue;
        }

        void step(core::Frame& f, Particle& p, uint8_t i, uint16_t dtMs)
        {
            const auto kind = Kind(p.meta & 3);
            const uint8_t hue = p.meta & 0xFC;
            const int16_t ox = p.x;
            const int16_t oy = p.y;

            // Drag per second: willows hang in the air, sparks slow quickly so
            // the burst opens fast and then droops.
            // Willows reach their slow terminal speed at once and fall straight.
            const int32_t drag = kind == kRocket ? 0 : (kind == kWillow ? 3 : 2);
            const auto gv = int32_t((uint32_t(g_) * dtMs) / 1000);
            p.vy = int16_t(p.vy - gv);
            if (drag != 0)
            {
                p.vx = int16_t(p.vx - travel(p.vx * drag, dtMs));
                p.vy = int16_t(p.vy - travel(p.vy * drag, dtMs));
            }
            p.x = int16_t(core::wrapQ8(p.x + travel(p.vx, dtMs)));
            p.y = int16_t(p.y + travel(p.vy, dtMs));
            // Where it was, the short way round: a streak across the joint is
            // a step back, not a line across the whole lamp.
            const int16_t sx = int16_t(p.x - core::dxWrapQ8(p.x - ox));

            if (kind == kRocket)
            {
                // Exhaust: a few dim sparks left behind, only into free slots.
                if (random8() < dtMs * 6)
                    spark(ox, oy, int16_t(int16_t(random8(128)) - 64), -128, 110, 24, kSpark, false);
                // Max, not Add: a slow rocket adds itself up into a white pillar.
                core::lineWu(f, sx, oy, p.x, p.y, CRGB(170, 84, 22), core::Blend::Max);
                core::pointWu(f, p.x, p.y, CRGB(255, 180, 90), core::Blend::Max);
                if (p.vy <= 0)
                {
                    // Copy first: the burst may reuse this very slot.
                    const Particle r = p;
                    p.life = 0;
                    burst(r);
                }
                return;
            }

            // Life runs down at a per-spark rate (the index spreads them) so a
            // burst does not go out all at once; the remainder is dithered.
            const uint16_t perSec = kind == kWillow ? 60 : uint16_t(150 + (i * 37 & 63));
            const uint32_t dec = uint32_t(perSec) * dtMs;
            uint16_t drop = uint16_t(dec / 1000);
            if (random16(1000) < dec % 1000) ++drop;
            if (drop >= p.life || p.y < -256)
            {
                p.life = 0;
                return;
            }
            p.life = uint8_t(p.life - drop);

            // White-hot first, then the colour; the last third fades out.
            const uint8_t l = p.life;
            const uint8_t sat = l > 220 ? uint8_t(80 + (255 - l) * 4) : 225;
            // The first tenth of a second swells: all the sparks are still in
            // one spot, and at full light they flash the whole lamp white.
            const uint8_t val = l > 230 ? uint8_t(30 + (255 - l) * 9) : (l > 170 ? 255 : uint8_t(l * 3 / 2));
            if (kind == kCrackle && l < 120)
            {
                // Crackle: the spark is gone; now and then a warm glint where
                // it was, and dark in between.
                if (random8() < 7) core::pointWu(f, p.x, p.y, CRGB(255, 190, 110), core::Blend::Max);
                return;
            }
            if (kind == kWillow)
            {
                // A willow is its streak: drawn back along the velocity over
                // the last ~1.5 s, brighter near the head, so the length comes
                // from the drawing, not from a slow fade that would smear
                // everything else too.
                const CRGB head = CHSV(28, 200, scale8(val, 220));
                CRGB near = head;
                near.nscale8_video(150);
                CRGB far = head;
                far.nscale8_video(60);
                const int32_t mx = p.x - p.vx / 2;
                const int32_t my = p.y - p.vy / 2;
                core::lineWu(f, p.x - p.vx * 3 / 2, p.y - p.vy * 3 / 2, mx, my, far, core::Blend::Max);
                core::lineWu(f, mx, my, p.x, p.y, near, core::Blend::Max);
                core::pointWu(f, p.x, p.y, head, core::Blend::Max);
                return;
            }
            const CRGB c = CHSV(hue, sat, val);
            if (sx != p.x || oy != p.y) core::lineWu(f, sx, oy, p.x, p.y, c);
            core::pointWu(f, p.x, p.y, c);
        }

        // The night: what there is to look at between two rockets. A floor
        // under the picture, so the sparks' trails fade into it.
        void sky(core::Frame& f, uint8_t from) const
        {
            for (uint8_t y = from; y < f.height(); ++y)
            {
                const uint8_t low = uint8_t(f.height() - y); // lighter at the horizon
                const CRGB c(uint8_t(1 + low / 5), uint8_t(2 + low / 5), uint8_t(8 + low));
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) |= c;
            }
            for (uint8_t i = 0; i < 9; ++i)
            {
                // Scattered by two strides that share no factor with the
                // width; each star breathes on its own period, 6..12 s.
                const uint8_t v = core::osc8(uint16_t(twinkle_ * (5 + i % 5) + i * 9000u), 16, uint8_t(50 + i * 7));
                f.at(uint8_t(i * 5 + 1) % f.width(), uint8_t(f.height() - 1 - (i * 3) % 7)) |= CRGB(v, v, v);
            }
        }

        void skyline(core::Frame& f) const
        {
            // Bursts light up the walls in their own colour.
            const CRGB flash = CHSV(glowHue_, 200, scale8(glow_, 60));
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                // The 16-column skyline repeats on a wider matrix.
                const uint8_t h = CORE_READ_BYTE(&kSkyline[x & 15]);
                const uint8_t win = CORE_READ_BYTE(&kWindows[x & 15]);
                for (uint8_t k = 0; k < h; ++k)
                {
                    CRGB c = (win >> k) & 1 ? CRGB(150, 74, 10) : CRGB(1, 1, 3);
                    c += flash;
                    f.at(x, uint8_t(kHorizon + k)) = c;
                }
            }
        }

        // The river mirrors the rows above the horizon, dimmer and bluer, each
        // row swayed sideways by its own ripple.
        void river(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t t = ripple_.advance(dtMs, 700);
            const uint8_t w = f.width();
            CRGB row[32];
            // The bursts glow on the water too.
            const CRGB flash = CHSV(glowHue_, 200, scale8(glow_, 40));
            for (int8_t y = kHorizon - 1; y >= 0; --y)
            {
                // A squeezed mirror: the river is three rows and the sky thirteen,
                // so each river row reflects every third sky row, and the
                // bursts high up do show in the water.
                const int32_t up = kHorizon + (kHorizon - 1 - y) * 3;
                const auto src = uint8_t(up < f.height() ? up : f.height() - 1);
                // Rows nearer the viewer ripple more.
                const int32_t amp = 60 + (kHorizon - 1 - y) * 40;
                const int32_t dx = (int32_t(core::wave8(uint16_t(t + y * 19000))) - 128) * amp / 128;
                const int32_t whole = dx >> 8;
                const auto frac = uint8_t(dx & 0xFF);
                for (uint8_t x = 0; x < w && x < 32; ++x)
                {
                    const int32_t sx = x + whole;
                    const CRGB a = f.at(uint8_t(core::wrapX(sx)), src);
                    const CRGB b = f.at(uint8_t(core::wrapX(sx + 1)), src);
                    CRGB c = blend(a, b, frac);
                    c.nscale8(uint8_t(150 - (kHorizon - 1 - y) * 25));
                    c += CRGB(0, 1, 4);
                    c += flash;
                    row[x] = c;
                }
                for (uint8_t x = 0; x < w && x < 32; ++x) f.at(x, uint8_t(y)) = row[x];
            }
        }

        Particle pool_[kPool] = {};
        core::Phase ripple_;
        uint16_t nextMs_ = 0;
        uint16_t periodMs_ = 1000;
        uint16_t g_ = 0;
        uint16_t burstV_ = 0;
        int16_t rateSeen_ = -1;
        int16_t gravitySeen_ = -1;
        int16_t sizeSeen_ = -1;
        uint32_t twinkle_ = 0;
        uint8_t glow_ = 0;  // light of the last burst on the town
        uint8_t flash_ = 0; // what it is rising to, 0 = fading
        uint8_t glowHue_ = 0;
        uint8_t cols_ = 16;
    };
}

// store: Ракеты взлетают над ночным городом и раскрываются пионами, кольцами и золотыми ивами, а внизу течёт река, в которой отражается небо.
REGISTER_EFFECT(Fireworks, "Фейерверк", Sky)
