// The strip is driven by I2S DMA through NeoPixelBus.
//
// FastLED's ESP8266 backend bit-bangs WS2812B and blocks interrupts for about
// 7.7 ms per frame, which tears async HTTP responses apart. NeoPixelBus hands
// the frame to DMA instead. The cost is the pin: the DMA method is wired to
// GPIO3 (RX) in hardware and ignores whatever pin it is given.
//
// FastLED stays in the build as the colour library - only the transport
// changes. See docs/adr/0003-hardware-led-transport.md.

#include "hal/LedDriver.h"

#include "core/PostFX.h"

#include <NeoPixelBus.h>

namespace hal
{
    namespace
    {
        constexpr uint16_t kPixelCount = MATRIX_WIDTH * MATRIX_HEIGHT;

        // Pixels wired before the matrix that are not part of the picture: a
        // level-shifting "sacrificial" WS2812B fed through a diode reads the
        // ESP's 3.3 V data and re-drives it for the matrix. They stay black.
#ifndef LED_LEAD_PIXELS
#define LED_LEAD_PIXELS 0
#endif
        constexpr uint16_t kLeadPixels = LED_LEAD_PIXELS;

        // A single-transistor level shifter inverts the line; the inverted
        // method pre-inverts the waveform so the strip still sees WS2812 timing.
#ifdef LED_DATA_INVERTED
        using Method = NeoEsp8266DmaInverted800KbpsMethod;
#else
        using Method = NeoEsp8266Dma800KbpsMethod;
#endif
        NeoPixelBus<NeoGrbFeature, Method> bus(kLeadPixels + kPixelCount, LED_DATA_PIN);

        class DmaDriver final : public LedDriver
        {
        public:
            void begin(CRGB* pixels, uint16_t count) override
            {
                pixels_ = pixels;
                count_ = count < kPixelCount ? count : kPixelCount;
                bus.Begin();
                bus.ClearTo(RgbColor(0));
                bus.Show();
            }

            void show(uint8_t brightness, Output output) override
            {
#ifdef LAMP_MEMLOG
                if (pending_) ++skipped_;
#endif
                brightness_ = brightness;
                output_ = output;
                pending_ = true;
                pump(millis());
            }

            void pump(uint32_t nowMs) override
            {
                if (pixels_ == nullptr || !bus.CanShow()) return;
                // A repeat is due a frame's transfer after the last send: the
                // DMA is done with it by then, and the next new frame, 16 ms
                // after the last, finds the strip free again.
                if (!pending_ && nowMs - sentMs_ < kRepeatMs) return;
#ifdef LAMP_MEMLOG
                // Bench only: a picture that stands still while loop() runs
                // means the DMA never reported the previous frame as sent.
                if (sentMs_ != 0 && nowMs - sentMs_ >= 100)
                    Serial.printf("dma: gap %u ms, %u frames skipped\n", unsigned(nowMs - sentMs_), unsigned(skipped_));
                skipped_ = 0;
#endif
                pending_ = false;
                sentMs_ = nowMs;
                // Brightness is applied while copying, so the frame the effect drew
                // stays untouched and the next frame starts from full-range colour.
                for (uint16_t i = 0; i < count_; ++i)
                {
                    const CRGB& c = pixels_[i];
                    const CRGB o = output_ == Output::Light
                        ? core::toStrip(c, brightness_, i, phase_)
                        : CRGB(scale8(c.r, brightness_), scale8(c.g, brightness_), scale8(c.b, brightness_));
                    bus.SetPixelColor(kLeadPixels + i, RgbColor(o.r, o.g, o.b));
                }
                bus.Show();
                ++phase_;
            }

            bool busy() const override { return !bus.CanShow(); }

        private:
            // (lead + 256) pixels x 24 bits x 1.25 us is ~7.7 ms on the wire.
            static constexpr uint32_t kRepeatMs = 8;

            CRGB* pixels_ = nullptr;
            uint16_t count_ = 0;
            uint8_t brightness_ = 0;
            Output output_ = Output::Light;
            bool pending_ = false;
            uint32_t sentMs_ = 0;
            uint8_t phase_ = 0; // frames sent, for the dither pattern
#ifdef LAMP_MEMLOG
            uint32_t skipped_ = 0;
#endif
        };
    }

    LedDriver& ledDriver()
    {
        static DmaDriver instance;
        return instance;
    }
}
