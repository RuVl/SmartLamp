#include "hal/LedDriver.h"

#include <algorithm>

#include "core/PostFX.h"

#include "SimFrame.h"

namespace hal
{
    namespace
    {
        class SimDriver final : public LedDriver
        {
        public:
            void begin(CRGB* pixels, uint16_t count) override
            {
                pixels_ = pixels;
                count_ = count;
            }

            // The lamp renders full-range; brightness lands here, and is applied
            // in snapshot() the way the board's driver applies it.
            void show(uint8_t brightness, Output output, uint8_t fraction) override
            {
                // What the strip latched: the lamp may put the frame back
                // as the effect left it right after (the beacon does).
                std::copy_n(pixels_, std::min(count_, kPixels), latched_);
                brightness_ = brightness;
                fraction_ = fraction;
                output_ = output;
            }

            bool busy() const override { return false; }

            static void snapshot(uint8_t* out, const uint16_t* indexMap)
            {
                for (uint16_t i = 0; i < kPixels; ++i)
                {
                    // i walks the matrix; the map says where that cell sits on the strip.
                    const uint16_t s = indexMap[i];
                    const bool have = s < std::min(count_, kPixels);
                    const CRGB c = have ? latched_[s] : CRGB::Black;
                    const CRGB o = output_ == Output::Light
                        ? core::toStrip(c, brightness_, fraction_)
                        : CRGB(scale8(c.r, brightness_), scale8(c.g, brightness_), scale8(c.b, brightness_));
                    out[i * 3 + 0] = o.r;
                    out[i * 3 + 1] = o.g;
                    out[i * 3 + 2] = o.b;
                }
            }

        private:
            static constexpr uint16_t kPixels = MATRIX_WIDTH * MATRIX_HEIGHT;

            static inline CRGB* pixels_ = nullptr;
            static inline CRGB latched_[kPixels];
            static inline uint16_t count_ = 0;
            static inline uint8_t brightness_ = 0;
            static inline uint8_t fraction_ = 0;
            static inline Output output_ = Output::Light;
        };
    }

    LedDriver& ledDriver()
    {
        static SimDriver instance;
        return instance;
    }

    void simSnapshot(uint8_t* out, const uint16_t* indexMap) { SimDriver::snapshot(out, indexMap); }
}
