// Thunderstorm: heavy clouds churn across the top, slanted rain falls and
// splashes on the ground; the clouds flicker from inside, and now and then a
// branching bolt forks to the ground with the several return strokes of real
// lightning; the room brightens once, softly, while the channel flickers.
//
// The lamp is a cylinder: the cloud deck is a noise ring the wind turns
// round the lamp, rain blows across the joint, and bolts strike anywhere.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxDrops = 24;
    constexpr uint8_t kMaxPoints = 48;
    constexpr uint8_t kMaxSplashes = 6;
    constexpr int8_t kPenUp = -128; // separates the trunk from the branches in the polyline
    constexpr uint8_t kCloudBase = 10;
    // Cloud noise: 56 units a column, kept in 1/256 units modulo one turn
    // round the lamp so the ring never jumps (65536 / kDriftTurn = 2 / 7).
    constexpr int32_t kCloudStep = 56;
    constexpr int32_t kDriftTurn = kCloudStep * MATRIX_WIDTH * 256;

    // Flash envelopes, {duration in 10 ms, level} per stage. The last stage
    // decays to zero. A cloud-to-ground bolt is a leader then return strokes
    // down the same channel 30-60 ms apart - the flicker that makes lightning
    // read as lightning. Between strokes the channel keeps glowing (never 0)
    // and the peaks fall off, so it flickers rather than strobes; the room
    // wash follows a smoothed copy of this (see roomLevel_), not this.
    const uint8_t kBoltEnvelope[] CORE_PROGMEM = {4, 255, 6, 70, 3, 200, 5, 60, 3, 170, 25, 170};
    // Intra-cloud discharge: softer, no channel to the ground.
    const uint8_t kCloudEnvelope[] CORE_PROGMEM = {6, 150, 8, 60, 4, 170, 30, 140};
    // Quiet time after a discharge ends before the next may start, ms: no
    // more than one flash of the room in any second, at any setting (the
    // photosensitivity guideline is three).
    constexpr uint16_t kGapAfterBolt = 2500;
    constexpr uint16_t kGapAfterCloud = 800;
    constexpr uint16_t kGapForButton = 1200;

    struct Drop
    {
        int16_t x, y; // Q8.8 pixels
        uint8_t speed; // px/s
    };

    struct Splash
    {
        int8_t x;
        uint8_t life; // ms left
    };

    struct Storm final : core::Effect
    {
        PARAM(freq, "Частота", 1, 100, 40);
        PARAM(rain, "Ливень", 1, 100, 60);
        PARAM(wind, "Ветер", 1, 100, 55);
        PARAM(bolt, "Молния", core::Button{});

        void begin(core::Frame& f) override
        {
            for (auto& d : drops_) respawn(d, true);
            untilNext_ = 2500;
            firstIsBolt_ = true; // show what the effect is about soon after switching to it
            (void)f;
        }

        // A cloud-to-ground strike as soon as the sky is quiet enough: the
        // «Молния» button. Presses during a strike or its gap wait for it.
        void strike() { wantStrike_ = true; }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (bolt.pressed()) strike();
            schedule(dtMs);
            const uint8_t level = envelope(dtMs);
            // The room follows the flash with an instant rise and a ~250 ms
            // fall, so the return strokes flicker in the channel while the
            // room brightens once.
            if (level >= roomLevel_) roomLevel_ = level;
            else
            {
                const uint32_t fall = (uint32_t(roomLevel_) * dtMs) / 250 + 1;
                roomLevel_ = fall >= roomLevel_ ? level : uint8_t(roomLevel_ - fall);
                if (roomLevel_ < level) roomLevel_ = level;
            }
            const int16_t windNow = int16_t(wind) - 50; // -49..50, 50 = 1 px sideways per px of fall

            // Noise coordinates in 1/256 of a noise unit. The clouds boil
            // slowly and ride the wind round the lamp. churn_ wraps modulo
            // 2^32 on purpose (the lamp runs for days); only its low bits
            // reach the noise, where the wrap is seamless. drift_ is the turn
            // of the cloud ring, kept within one turn.
            churn_ += uint32_t(dtMs) * 12;
            drift_ = (drift_ + int32_t(dtMs) * (6 + windNow / 3) + kDriftTurn) % kDriftTurn;
            // Cloud and rain light with the smoothed room level: a large area must
            // not follow the stroke-by-stroke flicker.
            drawSky(f, roomLevel_, uint16_t(churn_ >> 8));
            drawRain(f, dtMs, windNow, roomLevel_);
            if (bolt_ && (stage_ < stageCount_ || afterglow_ > 0)) drawBolt(f, level);
            if (roomLevel_ > 0) flashRoom(f, roomLevel_);
        }

    private:
        // ---- lightning --------------------------------------------------

        void schedule(uint16_t dtMs)
        {
            if (stage_ < stageCount_ || afterglow_ > 0) return;
            sinceEnd_ = uint16_t(sinceEnd_ + dtMs < 60000 ? sinceEnd_ + dtMs : 60000);
            if (wantStrike_ && sinceEnd_ >= kGapForButton)
            {
                wantStrike_ = false;
                start(true);
                if (untilNext_ < kGapAfterBolt) untilNext_ = kGapAfterBolt;
                return;
            }
            if (untilNext_ > dtMs)
            {
                untilNext_ -= dtMs;
                return;
            }
            // 70 % of discharges stay inside the cloud, as in a real storm.
            const bool isBolt = firstIsBolt_ || random8() < 77;
            start(isBolt);
            firstIsBolt_ = false;
            // Exponential waiting time: storms come in irregular bursts, not on
            // a metronome. -ln(u) for u in (0, 1], once per event. The wait
            // counts from the end of this discharge.
            const float mean = core::sliderMapF(freq, 40000.0f, 3000.0f);
            const float u = float(random16(1, 65535)) / 65536.0f;
            const float wait = -logf(u) * mean;
            const float gap = isBolt ? kGapAfterBolt : kGapAfterCloud;
            untilNext_ = uint16_t(wait < gap ? gap : (wait > 60000.0f ? 60000.0f : wait));
        }

        void start(bool bolt)
        {
            bolt_ = bolt;
            sinceEnd_ = 0;
            stage_ = 0;
            stageMs_ = 0;
            stageCount_ = bolt ? sizeof(kBoltEnvelope) / 2 : sizeof(kCloudEnvelope) / 2;
            afterglow_ = bolt ? 300 : 0;
            if (bolt)
            {
                buildBolt();
                fx_ = points_[0];
                fy_ = points_[1];
            }
            else
            {
                fx_ = int8_t(random8(16));
                fy_ = int8_t(random8(kCloudBase + 1, 16));
            }
        }

        // Current flash level, advancing the envelope by dtMs.
        uint8_t envelope(uint16_t dtMs)
        {
            if (stage_ >= stageCount_)
            {
                afterglow_ = afterglow_ > dtMs ? uint16_t(afterglow_ - dtMs) : 0;
                return 0;
            }
            const uint8_t* table = bolt_ ? kBoltEnvelope : kCloudEnvelope;
            stageMs_ += dtMs;
            uint16_t dur = uint16_t(CORE_READ_BYTE(table + (2 * stage_))) * 10;
            while (stageMs_ >= dur)
            {
                stageMs_ -= dur;
                if (++stage_ >= stageCount_) return 0;
                dur = uint16_t(CORE_READ_BYTE(table + (2 * stage_))) * 10;
            }
            const uint8_t peak = CORE_READ_BYTE(table + (2 * stage_) + 1);
            if (stage_ + 1 < stageCount_) return peak;
            return uint8_t(uint32_t(peak) * (dur - stageMs_) / dur); // the last stage dies away
        }

        // A jagged channel from the cloud base to the ground: each step goes
        // down one or two rows and sideways by up to a pixel, pulled back
        // towards where it started so it stays a bolt, not a zigzag round
        // the lamp. x may leave 0..15 by a few columns: drawing wraps it.
        // Branches fork off the trunk, stored after it behind a pen-up mark.
        void buildBolt()
        {
            int8_t forkX[4], forkY[4];
            uint8_t forks = 0;
            uint8_t n = 0;
            const auto x0 = int8_t(random8(16));
            int8_t x = x0;
            int8_t y = int8_t(kCloudBase + random8(2));
            points_[n++] = x;
            points_[n++] = y;
            while (y > 0 && n + 2 <= kMaxPoints)
            {
                y = int8_t(y - 1 - (random8() < 90 ? 1 : 0));
                if (y < 0) y = 0;
                int8_t step = int8_t(random8(3)) - 1;
                if (x - x0 > 2) step = int8_t(step - (random8() < 128 ? 1 : 0));
                if (x0 - x > 2) step = int8_t(step + (random8() < 128 ? 1 : 0));
                x = int8_t(x + step);
                points_[n++] = x;
                points_[n++] = y;
                if (forks < 4 && y > 2 && random8() < 50) // ~20 % per step
                {
                    forkX[forks] = x;
                    forkY[forks] = y;
                    ++forks;
                }
            }
            trunkEnd_ = n;
            for (uint8_t b = 0; b < forks && n + 4 <= kMaxPoints; ++b)
            {
                points_[n++] = kPenUp;
                points_[n++] = kPenUp;
                int8_t bx = forkX[b];
                int8_t by = forkY[b];
                const int8_t dir = random8() < 128 ? -1 : 1;
                points_[n++] = bx;
                points_[n++] = by;
                for (uint8_t len = random8(2, 5); len > 0 && by > 0 && n + 2 <= kMaxPoints; --len)
                {
                    by = int8_t(by - 1);
                    bx = int8_t(bx + (random8() < 170 ? dir : 0));
                    points_[n++] = bx;
                    points_[n++] = by;
                }
            }
            pointCount_ = n;
        }

        void drawBolt(core::Frame& f, uint8_t level) const
        {
            // The channel stays faintly visible between strokes - the eye's
            // afterimage - and turns violet as it cools after the last one.
            CRGB body;
            if (stage_ < stageCount_)
            {
                const uint8_t l = level < 110 ? 110 : level;
                body = boltColor_;
                body.nscale8_video(l);
            }
            else
            {
                body = CRGB(70, 28, 130);
                body.nscale8_video(uint8_t(afterglow_ * 255 / 300));
            }
            // The halo round the channel follows the smoothed level: only the
            // one-pixel core flickers with the strokes.
            CRGB glow = stage_ < stageCount_ ? boltColor_ : body;
            if (stage_ < stageCount_) glow.nscale8_video(roomLevel_);
            glow.nscale8_video(50);
            for (uint8_t i = 2; i < pointCount_; i += 2)
            {
                if (points_[i] == kPenUp || points_[i - 2] == kPenUp) continue;
                const bool branch = i >= trunkEnd_;
                CRGB c = body;
                if (branch) c.nscale8_video(128);
                const core::Q8 x0 = core::q8(points_[i - 2]), y0 = core::q8(points_[i - 1]);
                const core::Q8 x1 = core::q8(points_[i]), y1 = core::q8(points_[i + 1]);
                if (!branch)
                {
                    // One-pixel glow on either side, so the bolt reads as light,
                    // not as a drawn line.
                    core::lineWu(f, x0 - 256, y0, x1 - 256, y1, glow, core::Blend::Max);
                    core::lineWu(f, x0 + 256, y0, x1 + 256, y1, glow, core::Blend::Max);
                }
                core::lineWu(f, x0, y0, x1, y1, c, core::Blend::Max);
                core::plot(f, points_[i], points_[i + 1], c, core::Blend::Max);
            }
        }

        // The room lights up: everything brightens a little, the ground more.
        void flashRoom(core::Frame& f, uint8_t level) const
        {
            CRGB wash = boltColor_;
            wash.nscale8_video(level / 32);
            for (uint16_t i = 0; i < f.count(); ++i) f[i] += wash;
            if (bolt_)
            {
                CRGB ground = boltColor_;
                ground.nscale8_video(level / 6);
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, 0) += ground;
            }
        }

        // ---- sky and rain -----------------------------------------------

        void drawSky(core::Frame& f, uint8_t level, uint16_t tz) const
        {
            const CRGB sky(2, 3, 7);
            const CRGB dark(2, 2, 6);
            const CRGB light(46, 50, 68);
            // The wind carries the deck towards +x: the ring turns back.
            core::CylNoise ring;
            ring.setup(kCloudStep, uint16_t(0 - uint16_t(drift_ * 2 / 7)), tz);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // Overcast at the top, ragged and thinner towards the base.
                const int cover = y > kCloudBase - 3 ? (y - (kCloudBase - 3)) * 28 : 0;
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = sky;
                    uint8_t density = 0;
                    if (cover > 0)
                    {
                        const uint8_t n = inoise8(ring.u(x), ring.v(x), uint16_t(y * 70));
                        const int v = (n + cover - 190) * 2;
                        density = uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v));
                        const int shade = (n - 85) * 3; // stretch: inoise8 seldom leaves 50..200
                        c = blend(sky, blend(dark, light, uint8_t(shade < 0 ? 0 : (shade > 255 ? 255 : shade))), density);
                    }
                    if (level > 0)
                    {
                        // Lit from inside around the discharge point: a cheap
                        // octagonal distance is plenty at this size.
                        const int ax = abs(int(core::dxWrap(int32_t(x) - fx_))), ay = abs(int(y) - fy_);
                        const int d = ax > ay ? ax + ay / 2 : ay + ax / 2;
                        // Only cloud lights up, and only near the discharge:
                        // the clear air below stays dark.
                        const int glow = 255 - d * 55;
                        if (glow > 0 && density > 0)
                        {
                            CRGB lit = boltColor_;
                            lit.nscale8_video(scale8(scale8(uint8_t(glow), scale8(level, 85)), density));
                            c += lit;
                        }
                    }
                    f.at(x, y) = c;
                }
            }
        }

        void drawRain(core::Frame& f, uint16_t dtMs, int16_t windNow, uint8_t level)
        {
            const auto n = uint8_t((int(rain) - 1) * kMaxDrops / 99);
            CRGB drop(35, 45, 70);
            drop += CRGB(level / 4, level / 4, level / 3); // rain glitters in the flash
            for (uint8_t i = 0; i < n; ++i)
            {
                Drop& d = drops_[i];
                const int32_t fall = int32_t(d.speed) * dtMs * 256 / 1000;
                d.y = int16_t(d.y - fall);
                d.x = int16_t(core::wrapQ8(d.x + (fall * windNow) / 50));
                if (d.y < 0)
                {
                    addSplash(int8_t(d.x >> 8));
                    respawn(d, false);
                    continue;
                }
                // A streak along the direction of fall, fading towards the
                // tail, so a drop reads as falling rain and not as a dot.
                const core::Q8 midX = d.x - (windNow * 320) / 50;
                const core::Q8 tailX = d.x - (windNow * 704) / 50;
                core::lineWu(f, midX, d.y + 320, d.x, d.y, drop, core::Blend::Add);
                core::lineWu(f, tailX, d.y + 704, midX, d.y + 320, CRGB(drop).nscale8_video(110), core::Blend::Add);
            }
            for (auto& s : splashes_)
            {
                if (s.life == 0) continue;
                const uint8_t a = uint8_t(s.life * 2);
                CRGB c(30, 38, 55);
                c.nscale8_video(a);
                core::plot(f, s.x - 1, 0, c);
                core::plot(f, s.x + 1, 0, c);
                c.nscale8_video(110);
                core::plot(f, s.x, 1, c);
                s.life = s.life > dtMs ? uint8_t(s.life - dtMs) : 0;
            }
        }

        void addSplash(int8_t x)
        {
            for (auto& s : splashes_)
                if (s.life == 0)
                {
                    s.x = x;
                    s.life = 120;
                    return;
                }
        }

        void respawn(Drop& d, bool anywhere) const
        {
            // Any column: the wind blows rain round the lamp, not off it.
            d.x = int16_t(random16(MATRIX_WIDTH * 256));
            d.y = int16_t((anywhere ? random8(kCloudBase) : kCloudBase - 1 + random8(3)) * 256 + random8());
            d.speed = random8(14, 22);
        }

        Drop drops_[kMaxDrops];
        Splash splashes_[kMaxSplashes] = {};
        int8_t points_[kMaxPoints] = {};
        uint32_t churn_ = 0;
        int32_t drift_ = 0;
        CRGB boltColor_ = CRGB(0xC8, 0xC8, 0xFF); // the «Цвет молнии» colour widget will set this
        uint16_t untilNext_ = 0;
        uint16_t stageMs_ = 0;
        uint16_t afterglow_ = 0;
        uint8_t stage_ = 0;
        uint8_t stageCount_ = 0;
        uint8_t pointCount_ = 0;
        uint8_t trunkEnd_ = 0;
        int8_t fx_ = 8, fy_ = 12;
        bool bolt_ = false;
        bool firstIsBolt_ = false;
        bool wantStrike_ = false;
        uint8_t roomLevel_ = 0;
        uint16_t sinceEnd_ = 0;
    };
}

REGISTER_EFFECT(Storm, "Гроза", Sky)
