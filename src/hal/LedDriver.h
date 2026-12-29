#pragma once
// Transport to the LED strip. The one place that knows about the hardware.
//
// The strip is fed from I2S DMA via NeoPixelBus: the driver hands the frame
// to hardware and returns immediately without blocking interrupts - which is
// what keeps the async web server intact. See
// docs/adr/0003-hardware-led-transport.md.

#include <stdint.h>

#include <FastLED.h>

namespace hal
{
    // What the bytes in the buffer stand for.
    enum class Output : uint8_t
    {
        Light, // colour an effect drew: through core::toStrip(), corrected for the strip
        Bytes, // bytes for the strip as they are, only scaled - calibration frames
    };

    class LedDriver
    {
    public:
        virtual ~LedDriver() = default;

        virtual void begin(CRGB* pixels, uint16_t count) = 0;

        // Hands the buffer to the hardware. Returns without waiting for the last
        // bit to leave the pin. `fraction`: 1/256 of a step of brightness on top,
        // for Output::Light (core::toStrip).
        virtual void show(uint8_t brightness, Output output, uint8_t fraction = 0) = 0;

        // True while the previous frame is still being clocked out.
        [[nodiscard]] virtual bool busy() const = 0;
    };

    LedDriver& ledDriver();
}
