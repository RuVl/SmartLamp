// Timer: a countdown on the 60-pixel border, minutes over seconds inside.
//
// The ring is the time left, like a kitchen "time timer": it empties
// clockwise from twelve as time passes. Старт / пауза starts, pauses and
// resumes; in Помидор, pressed twice quickly while counting, it skips to the
// next phase. Сброс goes back to the start. When the time is up the lamp
// pulses softly - a light alarm, never a strobe. Помидор alternates work and
// rest by itself, amber and green.
//
// The countdown is the sum of dtMs, not the wall clock: it works on a lamp
// that has never seen the network. The cost: it counts only while this effect
// renders. The lamp caps one step at Lamp::kMaxStepMs (100 ms), so a longer
// stall is lost; switching the lamp off, another effect or a reboot loses
// the timer altogether.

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
    constexpr CRGB kRest = CRGB(40, 255, 90);

    // TODO(helpers): Perimeter60, shared with Часы and Стрелочные часы.
    void perimeter60(uint8_t i, uint8_t& x, uint8_t& y)
    {
        i %= 60;
        if (i < 8) { x = uint8_t(8 + i); y = 15; return; }
        if (i < 23) { x = 15; y = uint8_t(14 - (i - 8)); return; }
        if (i < 38) { x = uint8_t(14 - (i - 23)); y = 0; return; }
        if (i < 53) { x = 0; y = uint8_t(1 + (i - 38)); return; }
        x = uint8_t(1 + (i - 53)); y = 15;
    }

    enum class State : uint8_t { Idle, Running, Paused, Done };

    struct Timer final : core::Effect
    {
        PARAM(start, "Старт / пауза", core::Button{});
        PARAM(reset, "Сброс", core::Button{});
        PARAM(mode, "Режим", core::Select{FSTR("Таймер;Помидор"), 0});
        PARAM(minutes, "Минут", 1, 90, 25);
        PARAM(rest, "Отдых, минут", 1, 30, 5);
        PARAM(color, "Цвет", core::Color{0xFF8020});

        void begin(core::Frame& f) override
        {
            f.clear();
            state_ = State::Idle;
            phase_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const bool pomodoro = uint8_t(mode) == 1;
            // A change of mode starts over: a rest phase makes no sense in Таймер.
            if (pomodoro != wasPomodoro_) state_ = State::Idle;
            wasPomodoro_ = pomodoro;
            if (reset.pressed()) state_ = State::Idle;
            if (sincePress_ < 60000) sincePress_ = uint16_t(sincePress_ + dtMs);
            if (chime_ > dtMs) chime_ = uint16_t(chime_ - dtMs);
            else chime_ = 0;

            if (start.pressed()) press(pomodoro);

            if (state_ == State::Idle)
            {
                phase_ = 0;
                total_ = remain_ = duration(0);
            }
            else if (state_ == State::Running)
            {
                if (remain_ > dtMs)
                    remain_ -= dtMs;
                else if (pomodoro)
                    nextPhase();
                else
                {
                    remain_ = 0;
                    state_ = State::Done;
                    doneAge_ = 0;
                }
            }
            if (state_ == State::Done && doneAge_ < 60000) doneAge_ = uint16_t(doneAge_ + dtMs);

            const uint16_t breath = breath_.advance(dtMs, 500);
            const uint16_t sweep = sweep_.advance(dtMs, 250);
            const CRGB c = phase_ == 0 ? color.rgb() : kRest;

            f.clear();
            backdrop(f, c, breath);
            ring(f, c, sweep);
            digits(f, c, breath);
        }

    private:
        uint32_t duration(uint8_t phase) const
        {
            return uint32_t(phase == 0 ? int(minutes) : int(rest)) * 60000UL;
        }

        void press(bool pomodoro)
        {
            const bool twice = sincePress_ < kDoublePressMs;
            const bool counting = state_ == State::Running || state_ == State::Paused;
            sincePress_ = 0;
            if (twice && pomodoro && counting && wasCounting_)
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

        void nextPhase()
        {
            phase_ ^= 1;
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
            const Q8 gone = total_ == 0 ? 0 : Q8((uint64_t(total_ - remain_) * 60 * 256) / total_);
            for (uint8_t i = 0; i < 60; ++i)
            {
                const Q8 cover = core::q8(i + 1) - gone;
                const uint16_t lit = cover <= 0 ? 0 : (cover >= 256 ? 256 : uint16_t(cover));
                uint8_t bri = uint8_t(10 + ((uint32_t(lit) * 245) >> 8));
                if (state_ == State::Idle)
                {
                    // Waiting: a soft highlight travels round the full ring.
                    const auto d = uint8_t((i * 256 / 60) - (sweep >> 8));
                    bri = uint8_t(90 + scale8(core::icos8(d), 165) / 2);
                }
                uint8_t x, y;
                perimeter60(i, x, y);
                f.at(x, y) = CRGB(c).nscale8_video(bri);
            }
        }

        // Minutes over seconds, rounded up, so 0:00 shows only when it is over.
        void digits(const core::Frame& f, CRGB c, uint16_t breath) const
        {
            const uint32_t s = (remain_ + 999) / 1000;
            const auto mm = uint8_t(s / 60 > 99 ? 99 : s / 60);
            const auto ss = uint8_t(s % 60);
            uint8_t level = 255;
            if (state_ == State::Paused) level = core::osc8(breath, 70, 255);
            else if (state_ == State::Idle) level = 170;
            const CRGB ink = blend(c, CRGB::White, 120).nscale8_video(level);
            const CRGB dim = blend(c, CRGB::White, 60).nscale8_video(scale8(level, 150));
            core::drawDigit(f, core::kDigits4x5, mm / 10, 3, 13, ink, core::Blend::Over);
            core::drawDigit(f, core::kDigits4x5, mm % 10, 9, 13, ink, core::Blend::Over);
            core::drawDigit(f, core::kDigits4x5, ss / 10, 3, 6, dim, core::Blend::Over);
            core::drawDigit(f, core::kDigits4x5, ss % 10, 9, 6, dim, core::Blend::Over);
        }

        uint32_t total_ = 0;
        uint32_t remain_ = 0;
        core::Phase breath_;
        core::Phase sweep_;
        uint16_t sincePress_ = 60000;
        uint16_t chime_ = 0;
        uint16_t doneAge_ = 0;
        State state_ = State::Idle;
        uint8_t phase_ = 0;
        bool wasPomodoro_ = false;
        bool wasCounting_ = false;   // counting before the last single press
    };
}

REGISTER_EFFECT(Timer, "Таймер", Text)
