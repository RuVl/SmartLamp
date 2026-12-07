#include "hal/LedDriver.h"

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
            void show(uint8_t brightness, Output output) override
            {
                brightness_ = brightness;
                output_ = output;
            }

            // The page takes snapshots at its own pace; each moves the dither on.
            void pump(uint32_t) override {}

            bool busy() const override { return false; }

            static void snapshot(uint8_t* out, const uint16_t* indexMap)
            {
                constexpr uint16_t kPixels = MATRIX_WIDTH * MATRIX_HEIGHT;
                for (uint16_t i = 0; i < kPixels; ++i)
                {
                    // i walks the matrix; the map says where that cell sits on the strip.
                    const uint16_t s = indexMap[i];
                    const bool have = pixels_ != nullptr && s < count_;
                    const CRGB c = have ? pixels_[s] : CRGB::Black;
                    // The dither moves on per frame the page gets, not per
                    // frame rendered: the page shows every snapshot, so its
                    // average is the lamp's.
                    const CRGB o = output_ == Output::Light
                        ? core::toStrip(c, brightness_, s, phase_)
                        : CRGB(scale8(c.r, brightness_), scale8(c.g, brightness_), scale8(c.b, brightness_));
                    out[i * 3 + 0] = o.r;
                    out[i * 3 + 1] = o.g;
                    out[i * 3 + 2] = o.b;
                }
                ++phase_;
            }

        private:
            static inline CRGB* pixels_ = nullptr;
            static inline uint16_t count_ = 0;
            static inline uint8_t brightness_ = 0;
            static inline Output output_ = Output::Light;
            static inline uint8_t phase_ = 0;
        };
    }

    LedDriver& ledDriver()
    {
        static SimDriver instance;
        return instance;
    }

    void simSnapshot(uint8_t* out, const uint16_t* indexMap) { SimDriver::snapshot(out, indexMap); }
}
