#pragma once
// Everything applied to a finished frame before it reaches the strip.
//
// Effects write raw colour and know nothing about brightness, gamma or the
// power supply. Those belong here, in one place, where they can be tested.

#include <stdint.h>

#include <FastLED.h>

namespace core
{
    // Perceptual brightness: a slider at 50% should look half as bright, which a
    // linear scale does not deliver. GAMMA 1.5 matches the previous firmware.
    // Only 0 % maps to 0; every other percentage keeps the strip lit.
    uint8_t gammaCorrect(uint8_t percent);

    // Estimated draw of the frame at the given brightness, in milliamps. Used to
    // keep the matrix inside what the power supply can deliver.
    uint32_t estimateCurrent(const CRGB* pixels, uint16_t count, uint8_t brightness);

    // Highest brightness that keeps the frame under `limitMa`.
    uint8_t limitBrightness(const CRGB* pixels, uint16_t count,
                            uint8_t brightness, uint16_t limitMa);

    // One pixel as the strip should receive it: `c` at `brightness`, so that the
    // light coming out, not the byte, is proportional to both.
    //
    // Scaling the byte and dropping the fraction falls apart at the bottom of
    // the range. At 1-3 % brightness every channel ends up 0 or 1: orange shows
    // as red, and anything under half of full goes dark. And every channel
    // loses about one step of each PWM pulse, red a little more (measured on
    // lamp B with the camera, docs/sim-calibration.md): a 1 gives a seventh to
    // a quarter of a step's light, unevenly across the channels, so a dim
    // colour drifts as well as fades.
    //
    // So each channel's light goes through the inverse of that response and is
    // rounded to the byte that gives the closest light. A dim colour - under
    // 3 steps on every channel - is matched by hue instead, at a slightly
    // different brightness if that keeps the hue (see matchHue() in the .cpp).
    // The output is steady: nothing is dithered over time, because at the
    // bottom any switching between bytes shows as flicker. At full brightness
    // a byte comes out one step higher, the step it loses.
    //
    // `fraction` is 1/256 of a step of brightness on top. At night the whole
    // scale is a handful of steps, and in a fade over twenty minutes each would
    // be seen: with the fraction the pixels take them one by one.
    CRGB toStrip(const CRGB& c, uint8_t brightness, uint8_t fraction = 0);

    // toStrip() with a memory, for a driver that runs it on every pixel of a
    // frame. A dim colour costs it up to six trial matches - too much for 256
    // pixels next to a heavy effect - while a frame holds far fewer dim
    // colours than pixels. Lives for one frame, on the stack: 384 bytes of
    // static RAM is heap the network needs (docs/memory.md), and dim shades
    // of a moving effect change every frame anyway. Gives exactly what
    // toStrip() gives.
    class StripCache
    {
    public:
        StripCache();
        CRGB operator()(const CRGB& c, uint8_t brightness, uint8_t fraction = 0);

    private:
        static constexpr uint8_t kSizeBits = 6;
        static constexpr uint8_t kSize = 1 << kSizeBits;
        struct Entry
        {
            uint8_t key[3]; // key[0] == kEmpty: unused; a key is at most 48
            CRGB out;
        };
        static constexpr uint8_t kEmpty = 0xFF;
        Entry entries_[kSize];
    };
}
