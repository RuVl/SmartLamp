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
        Light, // colour an effect drew: through core::toStrip(), dithered and corrected
        Bytes, // bytes for the strip as they are, only scaled - calibration frames
    };

    class LedDriver
    {
    public:
        virtual ~LedDriver() = default;

        virtual void begin(CRGB* pixels, uint16_t count) = 0;

        // A new frame in the buffer. It goes to the hardware as soon as the
        // strip is free - now, or from pump() - and never waits for the last
        // bit to leave the pin.
        virtual void show(uint8_t brightness, Output output) = 0;

        // Called every pass of the loop. Sends a frame show() could not send
        // yet, and between frames sends the last one again with the dither
        // moved on: the lamp renders at 60 fps, the strip takes ~120, and the
        // dither's cycle (core::toStrip()) needs the second to stop flickering.
        virtual void pump(uint32_t nowMs) = 0;

        // True while the previous frame is still being clocked out.
        [[nodiscard]] virtual bool busy() const = 0;
    };

    LedDriver& ledDriver();
}
