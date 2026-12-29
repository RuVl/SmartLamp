#include "Routine.h"

#include "Effect.h"
#include "PostFX.h"

namespace core
{
    namespace
    {
        constexpr uint16_t kDayMinutes = 24 * 60;

        // left/whole in 1/65536, squared. Light is seen roughly as its square
        // root, so a fade that is even to the eye is a square in light.
        uint16_t eased(uint32_t left, uint32_t whole)
        {
            if (left >= whole) return 65535;
            const auto r = uint32_t(uint64_t(left) * 65535 / whole);
            return uint16_t((r * r) >> 16);
        }
    }

    QuietHours QuietHours::of(uint32_t word)
    {
        QuietHours q;
        const uint8_t percent = word & 0x7F;
        const uint16_t from = (word >> 7) & 0x7FF;
        const uint16_t to = (word >> 18) & 0x7FF;
        if (percent > 100 || from >= kDayMinutes || to >= kDayMinutes) return q;
        q.percent = percent;
        q.from = from;
        q.to = to;
        return q;
    }

    bool QuietHours::covers(uint16_t minuteOfDay) const
    {
        if (from <= to) return minuteOfDay >= from && minuteOfDay < to;
        return minuteOfDay >= from || minuteOfDay < to;
    }

    Alarm Alarm::of(uint32_t word)
    {
        Alarm a;
        const uint8_t percent = word & 0x7F;
        const uint16_t at = (word >> 7) & 0x7FF;
        const uint8_t dawn = (word >> 18) & 0x3F;
        if (percent == 0 || percent > 100 || at >= kDayMinutes || dawn == 0 || dawn > 60) return a;
        a.percent = percent;
        a.at = at;
        a.dawn = dawn;
        a.days = Days((word >> 24) & 3);
        return a;
    }

    int32_t Alarm::secondsIn(const Clock& clock, uint8_t& weekday) const
    {
        if (days == Off || !clock.valid) return -1;
        const int32_t now = (clock.hour * 60 + clock.minute) * 60L + clock.second;
        // The time set, of yesterday, today and tomorrow: near midnight the dawn
        // starts the day before, or the light lasts into the day after.
        for (int8_t shift = -1; shift <= 1; ++shift)
        {
            const int32_t t = now - ((at - dawn) * 60L + shift * 86400L);
            if (t < 0 || t >= (dawn + kHoldMinutes) * 60L) continue;
            const auto day = uint8_t((clock.weekday + 6 + shift) % 7 + 1);
            if ((days == Weekdays && day > 5) || (days == Weekend && day < 6)) continue;
            weekday = day;
            return t;
        }
        return -1;
    }

    bool parseTime(const char* text, uint16_t& minutes)
    {
        uint16_t part[2] = {0, 0};
        uint8_t digits = 0, at = 0;
        for (; *text != 0; ++text)
        {
            if (*text == ':' && at == 0 && digits != 0)
            {
                at = 1;
                digits = 0;
                continue;
            }
            if (*text < '0' || *text > '9' || ++digits > 2) return false;
            part[at] = uint16_t(part[at] * 10 + (*text - '0'));
        }
        if (at != 1 || digits != 2 || part[0] > 23 || part[1] > 59) return false;
        minutes = uint16_t(part[0] * 60 + part[1]);
        return true;
    }

    void Routine::setQuiet(const QuietHours& q)
    {
        quiet_.store(q.pack(), std::memory_order_relaxed);
        quietLight_.store(gammaCorrect(q.percent), std::memory_order_relaxed);
    }

    void Routine::setAlarm(const Alarm& a)
    {
        alarmLight_.store(gammaCorrect(a.percent), std::memory_order_relaxed);
        alarm_.store(a.pack(), std::memory_order_relaxed);
    }

    void Routine::begin(const QuietHours& q, const Alarm& a, bool noDawn)
    {
        noDawn_ = noDawn;
        setQuiet(q);
        setAlarm(a);
        alarmSeen_ = a.pack();
        quietShare_ = q.percent != 0 ? kFull : 0;
        touchSeen_ = touches_.load(std::memory_order_relaxed);
    }

    void Routine::stepQuiet(uint32_t nowMs, uint16_t dtMs, const Clock& clock)
    {
        const QuietHours q = quietHours();
        isQuiet_ = q.percent != 0 &&
                   (clock.valid ? q.covers(uint16_t(clock.hour * 60 + clock.minute)) : nowMs < kTimeWaitMs);
        const uint32_t move = uint32_t(dtMs) * kFull / kQuietMs;
        if (isQuiet_) quietShare_ = uint16_t(quietShare_ + move < kFull ? quietShare_ + move : kFull);
        else quietShare_ = uint16_t(quietShare_ > move ? quietShare_ - move : 0);
    }

    uint16_t Routine::stepDawn(const Clock& clock, bool touched)
    {
        if (noDawn_) return kFull;
        const uint32_t word = alarm_.load(std::memory_order_relaxed);
        const Alarm was = Alarm::of(alarmSeen_);
        const Alarm a = Alarm::of(word);
        const bool edited = word != alarmSeen_, moved = a.at != was.at;
        alarmSeen_ = word;
        uint8_t day = 0;
        const int32_t t = a.secondsIn(clock, day);
        // A new time may ring today although the old one did, or was just
        // doing it - but one that has passed is meant for the next day. The
        // other settings leave a dawn under way, and one called off, as it is.
        if (edited && (moved || !dawn_))
        {
            if (t >= a.dawn * 60L) servedDay_ = day;
            else if (moved || was.days == Alarm::Off) servedDay_ = 0;
        }
        if (touched && t >= 0) servedDay_ = day;

        if (t < 0 || day == servedDay_)
        {
            // By the clock alone: over, or the clock was set back. Before full
            // light nobody has been woken yet, and it is to come again.
            if (dawn_ && !edited && t < 0) servedDay_ = dawnMs_ >= a.dawn * 60000UL ? dawnDay_ : 0;
            dawn_ = false;
            return kFull;
        }

        const uint32_t ms = uint32_t(t) * 1000 + clock.ms;
        if (!dawn_)
        {
            if (ms < kDawnInMs) return eased(kDawnInMs - ms, kDawnInMs);
            dawn_ = true;
            gain_ = 0;
        }
        dawnDay_ = day;
        dawnMs_ = ms;
        return eased((a.dawn + Alarm::kHoldMinutes) * 60000UL - ms, kDawnOutMs);
    }

    void Routine::dress(Param* params) const
    {
        // By hash: the names themselves would sit in RAM.
        constexpr uint32_t kDuration = fnv1a("duration"), kWake = fnv1a("wake"), kBri = fnv1a("bri"), kCycle = fnv1a("cycle");
        for (Param* p = params; p != nullptr; p = p->next())
        {
            const uint32_t key = fnv1a(p->key());
            if (key == kDuration) p->set(Alarm::of(alarmSeen_).dawn);
            else if (key == kWake) p->set(1); // to 5:00, see dawnClock()
            else if (key == kBri) p->set(packRange(0, 100));
            else if (key == kCycle) p->set(0);
        }
    }

    Clock Routine::dawnClock() const
    {
        return civilTime(5 * 3600L - Alarm::of(alarmSeen_).dawn * 60L + int32_t(dawnMs_ / 1000), 0, uint16_t(dawnMs_ % 1000));
    }

    void Routine::sleep(uint8_t minutes)
    {
        if (minutes > kMaxSleepMinutes) minutes = kMaxSleepMinutes;
        const uint8_t count = uint8_t((sleepRequest_.load(std::memory_order_relaxed) >> 8) + 1);
        sleepRequest_.store(uint16_t(count << 8 | minutes), std::memory_order_relaxed);
        // Seen by whoever asks before the next frame.
        sleepLeft_.store(minutes, std::memory_order_relaxed);
    }

    bool Routine::step(uint32_t nowMs, uint16_t dtMs, const Clock& clock, bool on, bool goingOut)
    {
        stepQuiet(nowMs, dtMs, clock);

        const uint8_t touches = touches_.load(std::memory_order_relaxed);
        const bool touched = touches != touchSeen_;
        touchSeen_ = touches;

        // Before the fade a touch means nothing: people set the timer first
        // and pick the effect after.
        if ((touched && fading_) || (wasOn_ && !on)) sleepMinutes_ = 0;
        wasOn_ = on;

        const uint16_t request = sleepRequest_.load(std::memory_order_relaxed);
        if (request != sleepSeen_)
        {
            sleepSeen_ = request;
            sleepMinutes_ = uint8_t(request);
            sleepStartMs_ = nowMs;
        }

        const bool wasDawn = dawn_;
        uint16_t target = stepDawn(clock, touched);
        uint8_t minutesLeft = 0;
        bool expired = false;
        fading_ = false;
        if (sleepMinutes_ != 0)
        {
            const uint32_t whole = sleepMinutes_ * 60000UL;
            const uint32_t elapsed = nowMs - sleepStartMs_;
            const uint32_t left = elapsed < whole ? whole - elapsed : 0;
            const uint32_t fade = whole / 3 < kMaxFadeMs ? whole / 3 : kMaxFadeMs;
            // The dawn is not dimmed by a timer still running from the night.
            if (const uint16_t dimmed = eased(left, fade); !dawn_ && dimmed < target) target = dimmed;
            fading_ = !dawn_ && left < fade;
            minutesLeft = uint8_t((left + 59999) / 60000);
            if (left == 0)
            {
                sleepMinutes_ = 0;
                fading_ = false;
                expired = true;
            }
        }
        sleepLeft_.store(minutesLeft, std::memory_order_relaxed);

        // Down as the fade says, up gently - and not at all while the lamp is
        // going out: after a fade that ended in the dark it would flash. The frame
        // that ends the dawn is the first of that way.
        if (target <= gain_) gain_ = target;
        else if (!goingOut && (dawn_ || !wasDawn))
        {
            const uint32_t up = gain_ + uint32_t(dtMs) * kFull / kReturnMs;
            gain_ = uint16_t(up < target ? up : target);
        }
        return expired;
    }

    uint16_t Routine::light(uint8_t brightness, bool dawn) const
    {
        if (dawn)
        {
            // The effect brings the sky up from black by itself, but not its
            // stars: they come out over the first third.
            const uint32_t rise = Alarm::of(alarmSeen_).dawn * 20000UL;
            const uint32_t light = uint32_t(alarmLight_.load(std::memory_order_relaxed)) * (eased(dawnMs_, rise) + 1u) >> 8;
            return uint16_t((light * (uint64_t(gain_) + 1)) >> 16);
        }
        uint32_t light = uint32_t(brightness) << 8;
        const uint32_t limit = uint32_t(quietLight_.load(std::memory_order_relaxed)) << 8;
        if (quietShare_ != 0 && light > limit)
            light = limit + uint32_t(uint64_t(light - limit) * eased(kFull - quietShare_, kFull) >> 16);
        return uint16_t((light * (uint64_t(gain_) + 1)) >> 16);
    }
}
