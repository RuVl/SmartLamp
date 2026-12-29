// Sand digits: a clock whose digits are made of sand grains.
//
// When a digit changes, its grains come loose and run down - over the digits
// below, off their shoulders, into a small dune at the bottom - and the new
// digit is poured from the top, grain by grain, each falling straight to its
// place and setting there. When the hour turns, the whole clock collapses
// and is poured anew. Loose sand cools from the digits' colour to the dune's,
// and the dune drains slowly through the floor so it never fills the lamp.
//
// The sand is a cellular grid (one byte a cell): a set grain of a digit is a
// wall, a loose grain follows the sand rules. Grains being poured are not in
// the grid; they fly through everything to their target, so minutes can be
// poured past the hours.
//
// The lamp is a cylinder: the digits face the front, and the loose sand has
// no side walls - a grain slides across the joint at the back, so the dune
// closes round the lamp instead of heaping against a wall that is not there.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Font.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kSet = 0x80;          // a grain set in a digit: a wall
    constexpr uint8_t kWarm = 63;           // a loose grain fresh from a digit
    constexpr uint8_t kBlank = 0xFF;
    constexpr uint8_t kFlyers = 12;
    constexpr uint8_t kDuneMax = 24;        // loose grains before the floor drains
    constexpr uint16_t kStepMs = 35;        // one move of the sand
    constexpr uint16_t kSettleMs = 450;     // crumbling before the pour starts

    const core::DigitFont& kDigits = core::kDigits3x5;

    constexpr uint16_t kTrickleMs = 2000;   // a grain before the clock is known
    constexpr uint16_t kRepourMs = 20000;   // and the dashes poured anew

    // Slots: hours tens, units on rows 14..10; minutes on rows 8..4.
    // Functions, not arrays: a const array would sit in DRAM.
    constexpr uint8_t slotX(uint8_t i) { return (i & 1) ? 9 : 4; }
    constexpr uint8_t slotTop(uint8_t i) { return i < 2 ? 14 : 8; }

    struct Flyer
    {
        Q8 y;           // falling, Q8
        int16_t vy;     // px/s x 16
        uint8_t x;
        uint8_t ty;     // the row it sets at
        bool live;
    };

    struct SandDigits final : core::Effect
    {
        PARAM(pour, "Скорость высыпания", 1, 100, 50);
        PARAM(sec, "Песчинки секунд", core::Switch{true});
        PARAM(h12, "12 часов", core::Switch{false});
        PARAM(color, "Цифры", core::Color{0xFFC060});
        PARAM(dune, "Дюна", core::Color{0xA05020});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t& c : grid_) c = 0;
            for (Flyer& g : flyers_) g.live = false;
            for (uint8_t i = 0; i < 4; ++i)
            {
                shown_[i] = kBlank;
                poured_[i] = 0;
            }
            settle_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const core::Clock& c = core::env().clock;
            uint8_t want[4];
            target(c, want);

            // A new hour brings the whole clock down; otherwise only the
            // digits that changed crumble.
            const bool hourTurned = want[1] != shown_[1] || want[0] != shown_[0];
            for (uint8_t i = 0; i < 4; ++i)
            {
                if (want[i] == shown_[i] && !(hourTurned && shown_[i] != kBlank)) continue;
                crumble(i);
                shown_[i] = want[i];
                poured_[i] = 0;
                settle_ = kSettleMs;
            }

            if (c.valid && sec.on() && c.second != lastSecond_) drop();
            lastSecond_ = c.second;
            if (!c.valid)
            {
                // Before the clock is known: a trickle, and every 20 s the
                // dashes come down and are poured again - waiting, not frozen.
                waitMs_ = uint16_t(waitMs_ + dtMs);
                if (waitMs_ % kTrickleMs < dtMs) drop();
                if (waitMs_ >= kRepourMs)
                {
                    waitMs_ = 0;
                    for (uint8_t i = 0; i < 4; ++i)
                    {
                        crumble(i);
                        poured_[i] = 0;
                    }
                    settle_ = kSettleMs;
                }
            }
            else
                waitMs_ = 0;

            step_ += dtMs;
            while (step_ >= kStepMs)
            {
                step_ -= kStepMs;
                sandStep();
            }

            settle_ = settle_ > dtMs ? uint16_t(settle_ - dtMs) : 0;
            if (settle_ == 0) feed(dtMs);
            fly(dtMs);
            draw(f);
        }

    private:
        void target(const core::Clock& c, uint8_t out[4]) const
        {
            if (!c.valid)
            {
                for (uint8_t i = 0; i < 4; ++i) out[i] = core::kDigitDash;
                return;
            }
            uint8_t h = c.hour;
            bool blankTens = false;
            if (h12.on())
            {
                h = uint8_t(h % 12 == 0 ? 12 : h % 12);
                blankTens = h < 10;
            }
            out[0] = blankTens ? kBlank : uint8_t(h / 10);
            out[1] = uint8_t(h % 10);
            out[2] = uint8_t(c.minute / 10);
            out[3] = uint8_t(c.minute % 10);
        }

        static uint16_t cell(uint8_t x, uint8_t y) { return uint16_t(y * kW + x); }

        // One loose grain from a random place at the top.
        void drop()
        {
            const uint8_t x = random8(kW);
            if (grid_[cell(x, kH - 1)] == 0) grid_[cell(x, kH - 1)] = kWarm;
        }

        // Slot whose 3x5 box holds (x, y), or 0xFF.
        static uint8_t slotAt(uint8_t x, uint8_t y)
        {
            for (uint8_t i = 0; i < 4; ++i)
                if (x >= slotX(i) && x < slotX(i) + kDigits.width && y <= slotTop(i) &&
                    y > slotTop(i) - kDigits.height)
                    return i;
            return 0xFF;
        }

        // The set grains of slot i come loose. Flyers still on their way to
        // it are dropped where they are, as loose sand.
        void crumble(uint8_t i)
        {
            for (uint8_t r = 0; r < kDigits.height; ++r)
                for (uint8_t dx = 0; dx < kDigits.width; ++dx)
                {
                    uint8_t& g = grid_[cell(uint8_t(slotX(i) + dx), uint8_t(slotTop(i) - r))];
                    if (g & kSet) g = kWarm;
                }
            for (Flyer& fl : flyers_)
                if (fl.live && slotAt(fl.x, fl.ty) == i)
                {
                    fl.live = false;
                    const auto y = uint8_t(core::q8Round(fl.y));
                    if (y < kH && grid_[cell(fl.x, y)] == 0) grid_[cell(fl.x, y)] = kWarm;
                }
        }

        // Launches the next grain of a digit still being poured, bottom row
        // first, so a digit grows upwards like something being filled.
        void feed(uint16_t dtMs)
        {
            feedMs_ += dtMs;
            const uint16_t every = core::sliderMap(pour, 160, 18);
            while (feedMs_ >= every)
            {
                feedMs_ -= every;
                if (!launchOne()) feedMs_ = 0;
            }
        }

        bool launchOne()
        {
            for (int8_t r = int8_t(kDigits.height - 1); r >= 0; --r)
                for (uint8_t i = 0; i < 4; ++i)
                {
                    if (shown_[i] == kBlank) continue;
                    for (uint8_t dx = 0; dx < kDigits.width; ++dx)
                    {
                        const auto bit = uint16_t(1u << (r * kDigits.width + dx));
                        if ((poured_[i] & bit) || !core::digitPixel(kDigits, shown_[i], dx, uint8_t(r))) continue;
                        for (Flyer& fl : flyers_)
                        {
                            if (fl.live) continue;
                            poured_[i] |= bit;
                            fl = Flyer{core::q8(kH - 1), 0, uint8_t(slotX(i) + dx), uint8_t(slotTop(i) - r), true};
                            return true;
                        }
                        return false;   // all flyers busy: try again next time
                    }
                }
            return false;
        }

        // Poured grains fall under gravity and set on reaching their row.
        void fly(uint16_t dtMs)
        {
            for (Flyer& fl : flyers_)
            {
                if (!fl.live) continue;
                // 50 px/s^2, in px/s x 16.
                fl.vy = int16_t(fl.vy + (800L * dtMs) / 1000);
                if (fl.vy > 16 * 30) fl.vy = 16 * 30;
                fl.y -= Q8((int32_t(fl.vy) * 16 * dtMs) / 1000);
                if (fl.y <= core::q8(fl.ty))
                {
                    fl.live = false;
                    grid_[cell(fl.x, fl.ty)] = kSet;   // a loose grain there is absorbed
                    // Loose sand inside the digit's box would be walled into
                    // the hole of a 0, 6, 8 or 9 until the next crumble: the
                    // pour sweeps it away (it is lost in the fall anyway).
                    const uint8_t i = slotAt(fl.x, fl.ty);
                    for (uint8_t r = 0; i != 0xFF && r < kDigits.height; ++r)
                        for (uint8_t dx = 0; dx < kDigits.width; ++dx)
                        {
                            uint8_t& g = grid_[cell(uint8_t(slotX(i) + dx), uint8_t(slotTop(i) - r))];
                            if (!(g & kSet)) g = 0;
                        }
                }
            }
        }

        // One move of the loose sand: down, else diagonally down. A grain
        // resting on a digit (not on sand) creeps sideways now and then, so
        // sand does not pile up on the digits' shoulders for good.
        void sandStep()
        {
            ++tick_;
            uint8_t loose = 0;
            for (uint8_t y = 0; y < kH; ++y)
            {
                const bool rightward = ((y + tick_) & 1) != 0;
                for (uint8_t k = 0; k < kW; ++k)
                {
                    const uint8_t x = rightward ? k : uint8_t(kW - 1 - k);
                    uint8_t& g = grid_[cell(x, y)];
                    if (g == 0 || (g & kSet)) continue;
                    ++loose;
                    // Cool towards the dune's colour, a step every few moves.
                    if ((tick_ & 1) == 0 && g > 1) --g;
                    if (y == 0) continue;
                    uint8_t& below = grid_[cell(x, uint8_t(y - 1))];
                    if (below == 0)
                    {
                        below = g;
                        g = 0;
                        continue;
                    }
                    const int8_t first = random8(2) ? 1 : -1;
                    bool moved = false;
                    for (int8_t d : {first, int8_t(-first)})
                    {
                        const auto nx = int8_t(core::wrapX(x + d));
                        if (nx < 0 || nx >= kW) continue;
                        uint8_t& diag = grid_[cell(uint8_t(nx), uint8_t(y - 1))];
                        if (diag == 0)
                        {
                            diag = g;
                            g = 0;
                            moved = true;
                            break;
                        }
                    }
                    if (moved || !(below & kSet) || random8() > 40) continue;
                    const auto nx = int8_t(core::wrapX(x + first));
                    if (nx >= 0 && nx < kW && grid_[cell(uint8_t(nx), y)] == 0)
                    {
                        grid_[cell(uint8_t(nx), y)] = g;
                        g = 0;
                    }
                }
            }
            // The floor drains: past the limit, a grain from the bottom row
            // goes, and the dune above it slumps into the hole.
            if (loose > kDuneMax)
            {
                const uint8_t x = random8(kW);
                for (uint8_t k = 0; k < kW; ++k)
                {
                    uint8_t& g = grid_[cell(uint8_t((x + k) % kW), 0)];
                    if (g != 0 && !(g & kSet))
                    {
                        g = 0;
                        break;
                    }
                }
            }
        }

        void draw(const core::Frame& f) const
        {
            const CRGB digit = color.rgb();
            const CRGB sand = dune.rgb();
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint8_t g = grid_[cell(x, y)];
                    if (g == 0)
                        f.at(x, y) = CRGB::Black;
                    else if (g & kSet)
                        f.at(x, y) = digit;
                    else
                        f.at(x, y) = blend(sand, digit, uint8_t(g * 4));
                }
            for (const Flyer& fl : flyers_)
                if (fl.live) core::pointWu(f, core::q8(fl.x), fl.y, digit, core::Blend::Max);
        }

        uint8_t grid_[kW * kH] = {};
        Flyer flyers_[kFlyers] = {};
        uint16_t poured_[4] = {};   // pixels of each slot launched, a bit each
        uint8_t shown_[4] = {};
        uint16_t step_ = 0;
        uint16_t feedMs_ = 0;
        uint16_t settle_ = 0;
        uint16_t waitMs_ = 0;
        uint8_t tick_ = 0;
        uint8_t lastSecond_ = 0xFF;
    };
}

// store: Часы из песка: старая цифра осыпается в дюну внизу, а новая насыпается сверху песчинка за песчинкой.
REGISTER_EFFECT(SandDigits, "Песочные цифры", Text)
