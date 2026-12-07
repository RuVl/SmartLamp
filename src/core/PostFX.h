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
    // So the wanted light goes through the inverse of that response, and the
    // fraction the strip cannot take is dithered - unless it is under a
    // quarter or over three quarters and a byte within 15 % of the light is
    // at hand, then that byte holds steady. The dither is a 4x4 ordered pattern in which each
    // pixel cycles through four thresholds in four frames: a cycle of 16
    // frames at 60 fps flickered red-green at 3 %. Within a frame neighbours
    // differ, and the tube's halo, several LEDs wide, blends them into the
    // mean. The board's driver sends every frame twice, so the cycle runs 30
    // times a second.
    //
    // `index` is the pixel's place on the strip, in rows of 16; `phase` counts
    // frames shown. At full brightness a byte comes out one step higher (red
    // one or two): the step it loses.
    CRGB toStrip(const CRGB& c, uint8_t brightness, uint16_t index, uint8_t phase);
}
