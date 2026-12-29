// Touch pad: ttp223, core::TouchPad to tell a finger from a fault on the line,
// EncButton for the gestures.
//
// The pad holds its output for as long as a finger is on it, so hold and
// multi-click are both available. Gesture meanings live in app/, not here.

#include "hal/Button.h"

#include "core/TouchPad.h"

#include <Arduino.h>
#include <EncButton.h>

namespace hal
{
    namespace
    {
        class TouchButton final : public Button
        {
        public:
            void begin() override
            {
                // Pulled up although the touch is high: the module drives the
                // line both ways, and one that has come off is then a steady
                // level, which TouchPad ignores, and not an antenna.
                pinMode(BUTTON_PIN, INPUT_PULLUP);
                // Library defaults are 50 / 500 / 600 ms. A single click is only
                // reported once the click window closes (it could still become a
                // double), so the window is what the user feels as lag: 200 ms is
                // the shortest that still lets a relaxed double tap through. The
                // library stores timeouts in 16 ms steps, so these land on 192
                // and 288. The pad debounces in hardware, so the software
                // debounce is nearly free.
                btn_.setDebTimeout(kDebounceMs);
                btn_.setClickTimeout(kClickWindowMs);
                btn_.setHoldTimeout(kHoldStartMs);
            }

            Gesture poll() override
            {
                const bool known = pad_.ready();
                btn_.tick(pad_.touched(digitalRead(BUTTON_PIN) == HIGH, millis()));
                if (!known && pad_.ready())
                    Serial.printf("button: line rests %s\n", pad_.restsHigh() ? "HIGH (module inverted or wire off)" : "low");

                // hold() with no argument: hold(n) means "held after n clicks"
                // and never fires for a plain press-and-hold.
                if (btn_.hold() && !holding_)
                {
                    holding_ = true;
                    return Gesture::HoldStart;
                }
                if (btn_.holding()) return Gesture::HoldTick;
                if (holding_ && btn_.release())
                {
                    holding_ = false;
                    return Gesture::HoldEnd;
                }

                // More than five is still somebody tapping for help.
                if (btn_.hasClicks() && btn_.getClicks() >= 5) return Gesture::Help;
                if (btn_.hasClicks(3)) return Gesture::TripleClick;
                if (btn_.hasClicks(2)) return Gesture::DoubleClick;
                if (btn_.hasClicks(1)) return Gesture::Click;
                return Gesture::None;
            }

        private:
            static constexpr uint8_t kDebounceMs = 20;
            static constexpr uint16_t kClickWindowMs = 200;
            static constexpr uint16_t kHoldStartMs = 300;

            core::TouchPad pad_;
            VirtButton btn_;
            bool holding_ = false;
        };
    }

#ifdef LAMP_BUTTON_DISABLED
    // The pad on lamp B fires gestures on its own; see platformio.ini.
    namespace
    {
        class NoButton final : public Button
        {
        public:
            void begin() override {}
            Gesture poll() override { return Gesture::None; }
        };
    }

    Button& button()
    {
        static NoButton instance;
        return instance;
    }
#else
    Button& button()
    {
        static TouchButton instance;
        return instance;
    }
#endif
}
