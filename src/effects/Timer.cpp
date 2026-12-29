// Timer: a countdown on a ring of the top and bottom rows, minutes over
// seconds between them.
//
// The ring is the time left, like a kitchen "time timer": it empties
// clockwise from twelve as time passes. Старт / пауза starts, pauses and
// resumes; while it repeats, pressed twice quickly while counting, it skips
// to the next phase. Сброс goes back to the start. When the time is up the
// lamp pulses softly - a light alarm, never a strobe.
//
// Повтор on: work, rest, work again, round and round, amber and green; a rest
// of 0 minutes goes straight on to the next work phase. Повтор off: one work
// phase, then the alarm. Повтор is read every frame: switched off during a
// rest, the timer stops when that rest ends.
//
// Every setting takes effect at once: new minutes restart the phase they
// belong to if it is the one counting (or show up straight away when idle or
// done); a change for the other phase is shown for a moment in that phase's
// colour, so the panel never seems to have been ignored.
//
// The countdown is the sum of dtMs, not the wall clock: it works on a lamp
// that has never seen the network. The cost: it counts only while this effect
// renders. The lamp caps one step at Lamp::kMaxStepMs (100 ms), so a longer
// stall is lost; switching the lamp off, another effect or a reboot loses
// the timer altogether.
//
// The lamp is a cylinder and a viewer sees about eight columns of it. A ring
// on the matrix border would spend half of every countdown on its two sides,
// which stand together at the back. So the ring is the front part of a
// squashed dial: the top row from twelve rightwards, the bottom row from
// right to left, the top row again back to twelve - columns 2..13, 24
// pixels, and every one of them in sight. The digits face the front too.

#include <FastLED.h>

#include "core/Draw.h"
#include "core/Font.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint16_t kDoublePressMs = 600;
    constexpr uint16_t kChimeMs = 1600;     // the glow at a phase change
    constexpr uint16_t kPeekMs = 2000;      // a changed setting for the other phase
    CRGB restColour() { return core::rgb(40, 255, 90); }

    // The ring, clockwise from twelve: top row 8..13, bottom row 13..2, top
    // row 2..7. Its sides would be at the back of the lamp, so it has none.
    constexpr uint8_t kRing = 24;
    void ringPixel(uint8_t i, uint8_t& x, uint8_t& y)
    {
        i %= kRing;
        if (i < 6) { x = uint8_t(8 + i); y = 15; return; }
        if (i < 18) { x = uint8_t(13 - (i - 6)); y = 0; return; }
        x = uint8_t(2 + (i - 18)); y = 15;
    }

    enum class State : uint8_t { Idle, Running, Paused, Done };

    struct Timer final : core::Effect
    {
        PARAM(start, "Старт / пауза", core::Button{});
        PARAM(reset, "Сброс", core::Button{});
        PARAM(repeat, "Повтор", core::Switch{false});
        PARAM(minutes, "Минут", 1, 90, 25);
        PARAM(rest, "Отдых, минут", 0, 30, 5);
        PARAM(color, "Цвет", core::Color{0xFF8020});

        void begin(core::Frame& f) override
        {
            f.clear();
            state_ = State::Idle;
            phase_ = 0;
            minutesSeen_ = minutes;
            restSeen_ = rest;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            settings();
            if (sincePress_ < 60000) sincePress_ = uint16_t(sincePress_ + dtMs);
            if (reset.pressed())
            {
                state_ = State::Idle;
                sincePress_ = 60000; // a start right after is a start, not a double press
            }
            chime_ = chime_ > dtMs ? uint16_t(chime_ - dtMs) : 0;
            peek_ = peek_ > dtMs ? uint16_t(peek_ - dtMs) : 0;

            if (start.pressed()) press();

            if (state_ == State::Idle)
            {
                phase_ = 0;
                total_ = remain_ = duration(0);
            }
            else if (state_ == State::Running)
            {
                if (remain_ > dtMs) remain_ -= dtMs;
                else endPhase();
            }
            if (state_ == State::Done && doneAge_ < 60000) doneAge_ = uint16_t(doneAge_ + dtMs);

            const uint16_t breath = breath_.advance(dtMs, 500);
            const uint16_t sweep = sweep_.advance(dtMs, 250);
            const CRGB c = colourOf(phase_);

            f.clear();
            backdrop(f, c, breath);
            ring(f, c, sweep);
            if (peek_ > 0) digits(f, colourOf(peekPhase_), duration(peekPhase_), 255);
            else digits(f, c, remain_, state_ == State::Paused ? core::osc8(breath, 70, 255) : (state_ == State::Idle ? 170 : 255));
        }

    private:
        [[nodiscard]] CRGB colourOf(uint8_t phase) const { return phase == 0 ? color.rgb() : restColour(); }

        [[nodiscard]] uint32_t duration(uint8_t phase) const
        {
            return uint32_t(phase == 0 ? int(minutes) : int(rest)) * 60000UL;
        }

        // Applies whatever the panel changed since the last frame.
        void settings()
        {
            if (int16_t(minutes) != minutesSeen_)
            {
                minutesSeen_ = minutes;
                changed(0);
            }
            if (int16_t(rest) != restSeen_)
            {
                restSeen_ = rest;
                changed(1);
            }
        }

        // A new length for `phase`. The phase that is counting starts over
        // with it (paused stays paused); an alarm that is up gives way to the
        // new setting. Idle shows the new minutes by itself.
        void changed(uint8_t phase)
        {
            const bool counting = state_ == State::Running || state_ == State::Paused;
            if (counting && phase == phase_)
            {
                total_ = remain_ = duration(phase);
                // A rest cut to nothing is over.
                if (remain_ == 0) endPhase();
                return;
            }
            if (state_ == State::Done && phase == 0)
            {
                state_ = State::Idle;
                return;
            }
            if (state_ == State::Idle && phase == 0) return;
            // Not this phase's: show it for a moment.
            peekPhase_ = phase;
            peek_ = kPeekMs;
        }

        void press()
        {
            const bool twice = sincePress_ < kDoublePressMs;
            const bool counting = state_ == State::Running || state_ == State::Paused;
            sincePress_ = 0;
            if (twice && repeat.on() && counting && wasCounting_)
            {
                // The first press of the two paused; this one skips instead.
                nextPhase();
                state_ = State::Running;
                return;
            }
            // A double press that began from rest is a start and a stray tap,
            // not a skip into the rest phase.
            if (twice && !wasCounting_) return;
            wasCounting_ = counting;
            switch (state_)
            {
            case State::Idle:
                state_ = State::Running;
                break;
            case State::Running:
                state_ = State::Paused;
                break;
            case State::Paused:
                state_ = State::Running;
                break;
            case State::Done:
                state_ = State::Idle;
                break;
            }
        }

        // The phase ran out: on to the next one, or the alarm.
        void endPhase()
        {
            if (repeat.on())
            {
                nextPhase();
                return;
            }
            remain_ = 0;
            state_ = State::Done;
            doneAge_ = 0;
        }

        // Work is followed by rest, unless the rest is 0 minutes; rest by work.
        void nextPhase()
        {
            phase_ = phase_ == 0 && int(rest) > 0 ? 1 : 0;
            total_ = remain_ = duration(phase_);
            chime_ = kChimeMs;
        }

        // A faint wash of the phase colour inside the ring: it breathes while
        // paused, pulses when the time is up, glows twice at a phase change.
        void backdrop(const core::Frame& f, CRGB c, uint16_t breath) const
        {
            uint8_t level = 0;
            if (state_ == State::Done)
            {
                // Ten seconds of slow, strong pulses, then a calm glow.
                level = doneAge_ < 10000 ? core::osc8(uint16_t(breath * 2), 0, 110) : core::osc8(breath, 6, 30);
            }
            else if (chime_ > 0)
            {
                const auto t = uint16_t(uint32_t(kChimeMs - chime_) * 65536u * 2 / kChimeMs);   // two glows
                level = scale8(core::tri8(t), 120);
            }
            else if (state_ == State::Running)
                level = 6;
            else if (state_ == State::Paused)
                level = core::osc8(breath, 4, 24);
            if (level == 0) return;
            const CRGB bg = CRGB(c).nscale8_video(level);
            for (uint8_t y = 1; y < f.height() - 1; ++y)
                for (uint8_t x = 1; x < f.width() - 1; ++x) f.at(x, y) = bg;
        }

        // The time left as an arc that empties clockwise from twelve; the
        // emptied part stays as a faint track.
        void ring(const core::Frame& f, CRGB c, uint16_t sweep) const
        {
            // Elapsed, in ring pixels, Q8.
            const Q8 gone = total_ == 0 ? 0 : Q8((uint64_t(total_ - remain_) * kRing * 256) / total_);
            for (uint8_t i = 0; i < kRing; ++i)
            {
                const Q8 cover = core::q8(i + 1) - gone;
                const uint16_t lit = cover <= 0 ? 0 : (cover >= 256 ? 256 : uint16_t(cover));
                uint8_t bri = uint8_t(10 + ((uint32_t(lit) * 245) >> 8));
                if (state_ == State::Idle)
                {
                    // Waiting: a soft highlight travels round the full ring.
                    const auto d = uint8_t((i * 256 / kRing) - (sweep >> 8));
                    bri = uint8_t(90 + scale8(core::icos8(d), 165) / 2);
                }
                uint8_t x, y;
                ringPixel(i, x, y);
                f.at(x, y) = CRGB(c).nscale8_video(bri);
            }
        }

        // Minutes over seconds, rounded up, so 0:00 shows only when it is over.
        static void digits(const core::Frame& f, CRGB c, uint32_t ms, uint8_t level)
        {
            const uint32_t s = (ms + 999) / 1000;
            const auto mm = uint8_t(s / 60 > 99 ? 99 : s / 60);
            const auto ss = uint8_t(s % 60);
            // Three columns wide, as in «Песочные цифры»: of a wider pair the
            // outer strokes are round the side of the lamp. The units stand a
            // column nearer the middle, like the front clock of core/Font.h, so
            // that their zero is not a bracket. A warm white: the strip's own
            // is lilac next to amber.
            const CRGB white = core::rgb(255, 190, 110);
            const CRGB ink = blend(c, white, 170).nscale8_video(level);
            const CRGB dim = blend(c, white, 60).nscale8_video(scale8(level, 150));
            core::drawDigit(f, core::kDigits3x5, mm / 10, 4, 13, ink, core::Blend::Over);
            core::drawDigit(f, core::kDigits3x5, mm % 10, 8, 13, ink, core::Blend::Over);
            core::drawDigit(f, core::kDigits3x5, ss / 10, 4, 6, dim, core::Blend::Over);
            core::drawDigit(f, core::kDigits3x5, ss % 10, 8, 6, dim, core::Blend::Over);
        }

        uint32_t total_ = 0;
        uint32_t remain_ = 0;
        core::Phase breath_;
        core::Phase sweep_;
        uint16_t sincePress_ = 60000;
        uint16_t chime_ = 0;
        uint16_t peek_ = 0;
        uint16_t doneAge_ = 0;
        int16_t minutesSeen_ = -1;
        int16_t restSeen_ = -1;
        State state_ = State::Idle;
        uint8_t phase_ = 0;
        uint8_t peekPhase_ = 0;
        bool wasCounting_ = false;   // counting before the last single press
    };
}

// store: Обратный отсчёт с кольцом, которое убывает, как на кухонном таймере; с повтором лампа сама чередует работу и отдых.
REGISTER_EFFECT(Timer, "Таймер", Text)
