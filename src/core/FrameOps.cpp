#include "FrameOps.h"

#include "Cylinder.h"

namespace core
{
    namespace
    {
        // One row or column of scratch on the stack; the lamp's render runs on
        // the 4 KB loop stack, so this is sized by the real matrix, not "big
        // enough for anything".
        constexpr uint8_t kMaxSide = MATRIX_WIDTH > MATRIX_HEIGHT ? MATRIX_WIDTH : MATRIX_HEIGHT;

        // Shifts the n pixels that at(i) yields by d (Q8) towards higher i.
        template <typename At>
        void shiftLine(uint8_t n, Q8 d, bool wrap, At at)
        {
            if (n == 0 || n > kMaxSide) return;
            CRGB tmp[kMaxSide];
            for (uint8_t i = 0; i < n; ++i) tmp[i] = at(i);

            const int32_t whole = q8Floor(d);
            const uint16_t frac = q8Frac(d);
            auto src = [&](int32_t s) -> CRGB {
                if (wrap) s = ((s % n) + n) % n;
                return (s >= 0 && s < n) ? tmp[s] : CRGB(CRGB::Black);
            };
            for (uint8_t i = 0; i < n; ++i)
            {
                // Pixel i takes (1 - frac) of the pixel `whole` behind it and
                // frac of the one after that: the content slides towards +i.
                const CRGB a = src(int32_t(i) - whole);
                if (frac == 0)
                {
                    at(i) = a;
                    continue;
                }
                const CRGB b = src(int32_t(i) - whole - 1);
                const uint16_t ka = 256 - frac;
                at(i) = CRGB(uint8_t((a.r * ka + b.r * frac) >> 8), uint8_t((a.g * ka + b.g * frac) >> 8),
                             uint8_t((a.b * ka + b.b * frac) >> 8));
            }
        }

        // FastLED's blur1d: a pixel keeps 255 - amount and seeps amount/2
        // into each neighbour. Sequential and in place, through at(). On a
        // ring (wrap) the two ends seep into each other as well.
        template <typename At>
        void blurLine(uint8_t n, fract8 amount, At at, bool wrap = false)
        {
            const uint8_t keep = uint8_t(255 - amount);
            const uint8_t seep = uint8_t(amount >> 1);
            CRGB carry = CRGB::Black;
            CRGB first = CRGB::Black; // what pixel 0 gives to pixel n-1
            if (wrap && n > 1)
            {
                first = at(0);
                first.nscale8(seep);
            }
            for (uint8_t i = 0; i < n; ++i)
            {
                CRGB cur = at(i);
                CRGB part = cur;
                part.nscale8(seep);
                cur.nscale8(keep);
                cur += carry;
                if (i > 0) at(uint8_t(i - 1)) += part;
                at(i) = cur;
                carry = part;
            }
            if (wrap && n > 1)
            {
                at(0) += carry;         // from pixel n-1
                at(uint8_t(n - 1)) += first;
            }
        }
    }

    void blurRows(const Frame& f, fract8 amount)
    {
        for (uint8_t y = 0; y < f.height(); ++y)
            blurLine(f.width(), amount, [&](uint8_t x) -> CRGB& { return f.at(x, y); }, kWrapX);
    }

    void blurColumns(const Frame& f, fract8 amount)
    {
        for (uint8_t x = 0; x < f.width(); ++x)
            blurLine(f.height(), amount, [&](uint8_t y) -> CRGB& { return f.at(x, y); });
    }

    void blur2d(const Frame& f, fract8 amount)
    {
        blurRows(f, amount);
        blurColumns(f, amount);
    }

    void shiftRow(const Frame& f, uint8_t y, Q8 dx, bool wrap)
    {
        if (y >= f.height()) return;
        shiftLine(f.width(), dx, wrap, [&](uint8_t x) -> CRGB& { return f.at(x, y); });
    }

    void shiftColumn(const Frame& f, uint8_t x, Q8 dy, bool wrap)
    {
        if (x >= f.width()) return;
        shiftLine(f.height(), dy, wrap, [&](uint8_t y) -> CRGB& { return f.at(x, y); });
    }

    void shift(const Frame& f, int8_t dx, int8_t dy, bool wrap)
    {
        if (dx != 0)
            for (uint8_t y = 0; y < f.height(); ++y) shiftRow(f, y, q8(dx), wrap);
        if (dy != 0)
            for (uint8_t x = 0; x < f.width(); ++x) shiftColumn(f, x, q8(dy), wrap);
    }

    void mirrorX(const Frame& f)
    {
        const uint8_t w = f.width();
        for (uint8_t y = 0; y < f.height(); ++y)
            for (uint8_t x = 0; x < w / 2; ++x) f.at(uint8_t(w - 1 - x), y) = f.at(x, y);
    }

    void mirrorY(const Frame& f)
    {
        const uint8_t h = f.height();
        for (uint8_t x = 0; x < f.width(); ++x)
            for (uint8_t y = 0; y < h / 2; ++y) f.at(x, uint8_t(h - 1 - y)) = f.at(x, y);
    }

    void mirrorQuad(const Frame& f)
    {
        mirrorX(f);
        mirrorY(f);
    }

    void mirrorDiagonal(const Frame& f)
    {
        const uint8_t n = f.width() < f.height() ? f.width() : f.height();
        for (uint8_t y = 1; y < n; ++y)
            for (uint8_t x = 0; x < y; ++x) f.at(x, y) = f.at(y, x);
    }

    uint8_t dtFade(uint16_t dtMs, uint8_t perFrame)
    {
        if (perFrame == 0 || dtMs == 0) return 0;
        // How many 60 fps frames dtMs is, in Q8.
        const uint32_t frames = (uint32_t(dtMs) * 60 * 256 + 500) / 1000;
        const uint32_t keep = uint32_t(256 - perFrame) << 8; // per frame, Q16

        // keep^frames: whole frames by repeated multiplication, the fraction
        // by linear interpolation - within a level of the exact power.
        uint64_t total = 65536;
        for (uint32_t i = frames >> 8; i > 0 && total != 0; --i) total = (total * keep) >> 16;
        const uint32_t part = ((65536 - keep) * (frames & 0xFF)) >> 8;
        total = (total * (65536 - part)) >> 16;

        const uint32_t amount = (65536 - uint32_t(total) + 128) >> 8;
        return uint8_t(amount > 255 ? 255 : amount);
    }
}
