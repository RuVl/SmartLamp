#pragma once
// What the time of day does to the lamp's light without anybody touching it:
// the sleep timer, the quiet hours and the alarm.
//
// One object for the three of them, because they share everything: the clock,
// the place in the frame where the light is worked out, and the rule that the
// person wins. app::Lamp calls step() once a frame and asks light() how
// bright the finished frame goes out. Nothing here changes what the owner has
// set: the saved brightness, effect and power stay as they were.
//
// Settings and events come from the panel and MQTT in the SDK's sys context,
// so each is one atomic word that step() picks up; the rest belongs to the
// render side.

#include <stdint.h>

#include <atomic>

#include "Env.h"
#include "Flash.h"

namespace core
{
    // The hours at night when the lamp gives no more than a little light. Kept
    // as one word, so a change arrives whole and costs one entry in the database.
    struct QuietHours
    {
        uint16_t from = 23 * 60; // minutes of the day; past midnight when from > to
        uint16_t to = 7 * 60;
        uint8_t percent = 0;     // of brightness, 0 for "no quiet hours"

        [[nodiscard]] uint32_t pack() const { return uint32_t(to) << 18 | uint32_t(from) << 7 | percent; }
        // Anything out of range reads as the default.
        static QuietHours of(uint32_t word);
        // Equal ends mean never.
        [[nodiscard]] bool covers(uint16_t minuteOfDay) const;
    };

    // A dawn that is complete at the time set and stays for half an hour. One
    // word, like the quiet hours.
    struct Alarm
    {
        enum Days : uint8_t { Off, Weekdays, Daily, Weekend };

        uint16_t at = 7 * 60;   // full light, minutes of the day
        uint8_t dawn = 20;      // minutes it takes to get there, 1..60
        uint8_t percent = 100;  // of brightness, 1..100
        Days days = Off;

        [[nodiscard]] uint32_t pack() const { return uint32_t(days) << 24 | uint32_t(dawn) << 18 | uint32_t(at) << 7 | percent; }
        static Alarm of(uint32_t word);

        // Seconds since the dawn began, -1 when there is none now. A dawn
        // belongs to the day it wakes up on, `weekday` (1 = Monday), also when
        // it starts before midnight.
        [[nodiscard]] int32_t secondsIn(const Clock& clock, uint8_t& weekday) const;

        static constexpr uint8_t kHoldMinutes = 30;
    };

    class Param;

    // "7:00", "07:00" -> minutes of the day.
    bool parseTime(const char* text, uint16_t& minutes);

    class Routine
    {
    public:
        // --- from any context ---

        // Goes dark over the last part of `minutes`, 0 calls it off. Asking
        // again starts the count again.
        void sleep(uint8_t minutes);

        // Whole minutes left, rounded up; 0 when no timer runs.
        [[nodiscard]] uint8_t sleepLeft() const { return sleepLeft_.load(std::memory_order_relaxed); }

        void setQuiet(const QuietHours& q);
        [[nodiscard]] QuietHours quietHours() const { return QuietHours::of(quiet_.load(std::memory_order_relaxed)); }

        // Quiet hours are on now.
        [[nodiscard]] bool quiet() const { return isQuiet_; }

        void setAlarm(const Alarm& a);
        [[nodiscard]] Alarm alarm() const { return Alarm::of(alarm_.load(std::memory_order_relaxed)); }

        // The person did something to the light. A fade under way is off: they
        // are not asleep. So is a dawn, until the next time: they are up.
        void touch() { touches_.store(uint8_t(touches_.load(std::memory_order_relaxed) + 1), std::memory_order_relaxed); }

        // --- render side ---

        // Before the first frame, with the settings as they were saved. Quiet
        // until the clock says otherwise: a lamp whose power blinks at night
        // must not shine at full until the time server answers.
        // A dawn that should be under way is picked up where the clock has it.
        // `noDawn`: the alarm stays silent until the next start, its settings kept.
        void begin(const QuietHours& q, const Alarm& a, bool noDawn = false);

        // Once a frame, before light(). `on` is the owner's switch; `goingOut`
        // says that the lamp is on its way to black, and nothing may get
        // brighter meanwhile. True once, when the sleep timer has run out: the
        // lamp is dark by then and is to be switched off.
        bool step(uint32_t nowMs, uint16_t dtMs, const Clock& clock, bool on, bool goingOut);

        // The light of a frame at the owner's brightness (0..255), in 1/256: a
        // fade over twenty minutes needs the steps in between. `dawn`: the
        // frame is the dawn's, which has a brightness of its own.
        [[nodiscard]] uint16_t light(uint8_t brightness, bool dawn = false) const;

        // The lamp is to show the dawn now, switched on or not.
        [[nodiscard]] bool dawn() const { return dawn_; }

        // The dawn is drawn by the effect «Рассвет», which can follow a clock:
        // its parameters for that, and the clock to show it. That way it is
        // exactly as far as it should be, whenever it was built.
        static constexpr uint32_t kDawnEffect = fnv1a("Рассвет");
        void dress(Param* params) const;
        [[nodiscard]] Clock dawnClock() const;

        // Faded so far that the lamp looks switched off.
        [[nodiscard]] bool looksOff() const { return gain_ < kFull / 64; }

        // The sleep timer is dimming the lamp.
        [[nodiscard]] bool fading() const { return fading_; }

        static constexpr uint8_t kMaxSleepMinutes = 240;

    private:
        void stepQuiet(uint32_t nowMs, uint16_t dtMs, const Clock& clock);
        // The share of the light the dawn leaves to what is on the matrix.
        uint16_t stepDawn(const Clock& clock, bool touched);

        static constexpr uint16_t kFull = 65535;
        // Into the quiet hours and out of them.
        static constexpr uint16_t kQuietMs = 10000;
        // After power-up without the time: this long quiet, then as usual. A lamp
        // without a network never learns the time and has no quiet hours.
        static constexpr uint32_t kTimeWaitMs = 60000;
        // A lamp that is on goes dark this gently before the dawn, and the dawn
        // before the lamp goes back to what it was.
        static constexpr uint32_t kDawnInMs = 10000;
        static constexpr uint32_t kDawnOutMs = 30000;
        // The last third of the time, and no more than this: long enough not
        // to be noticed, short enough to read by until then.
        static constexpr uint32_t kMaxFadeMs = 20 * 60000UL;
        // Back to full light after a fade was called off: at once, but without
        // a flash in the eyes.
        static constexpr uint16_t kReturnMs = 1000;

        // Minutes, and a count in the high byte so that asking for the same
        // number twice is still two requests.
        std::atomic<uint16_t> sleepRequest_{0};
        std::atomic<uint8_t> sleepLeft_{0};
        std::atomic<uint8_t> touches_{0};
        std::atomic<uint8_t> quietLight_{0}; // the limit, 0..255
        std::atomic<uint8_t> alarmLight_{0};
        std::atomic<uint32_t> quiet_{0};
        std::atomic<uint32_t> alarm_{0};

        uint32_t sleepStartMs_ = 0;
        uint32_t alarmSeen_ = 0; // the alarm dawnMs_ is counted for
        uint32_t dawnMs_ = 0;   // since the dawn began; stands still once it is called off
        uint8_t dawnDay_ = 0;   // the weekday it wakes up on
        // The weekday whose dawn is over, 0 for none: once it has come to full
        // light it does not come twice when the clock is set back, nor after a touch.
        uint8_t servedDay_ = 0;
        bool dawn_ = false;
        bool noDawn_ = false;
        uint16_t sleepSeen_ = 0;
        uint16_t gain_ = kFull; // of the light, 0..kFull
        uint16_t quietShare_ = 0; // how far into the quiet hours, 0..kFull
        uint8_t sleepMinutes_ = 0;
        uint8_t touchSeen_ = 0;
        bool wasOn_ = false;
        bool fading_ = false;
        bool isQuiet_ = false;
    };
}
