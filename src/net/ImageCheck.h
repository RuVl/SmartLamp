#pragma once
// Is this a whole firmware image, and one of ours? Asked about every new
// firmware before the bootloader is told to copy it: the copy goes over the
// running one, and half an image or another device's leaves a lamp that only a
// USB cable brings back.
//
// Ours, not signed: the owner may put in a build of their own.
//
// Every image carries its length and CRC (elf2bin.py in the ESP8266 core), so
// a file cut short or damaged anywhere shows without a look at its segments.
// Pure logic, fed in pieces; UpdateGuard.cpp connects it to the core's Update.

#include <stddef.h>
#include <stdint.h>

#include "core/Flash.h"

namespace net
{
    // Every firmware for this lamp has these words in it, this check's own copy
    // if nothing else. Lamps already in use look for them: never change them.
    static const char kProductMark[] CORE_PROGMEM = "SmartLamp v2";

    class ImageCheck
    {
    public:
        enum class Verdict : uint8_t { Good, NotFirmware, Broken, Foreign };

        void add(const uint8_t* data, size_t len)
        {
            for (; len > 0; --len, ++data) add(*data);
        }

        Verdict verdict() const
        {
            if (first_ != kImageMagic) return Verdict::NotFirmware;
            if (at_ < kStamp + 8 || length_ != at_) return Verdict::Broken;
            if (crc_ != stamped_ && !otherFlashMode()) return Verdict::Broken;
            return matched_ == kMarkLength ? Verdict::Good : Verdict::Foreign;
        }

    private:
        static constexpr uint8_t kImageMagic = 0xE9;
        static constexpr uint32_t kStamp = 0x1010; // the length, then the CRC
        static constexpr uint32_t kPolynomial = 0x04C11DB7;
        static constexpr uint8_t kMarkLength = sizeof(kProductMark) - 1;

        static uint32_t doubled(uint32_t v) { return (v << 1) ^ ((v >> 31) != 0 ? kPolynomial : 0); }

        void add(uint8_t b)
        {
            if (at_ == 0) first_ = b;
            if (at_ >= kStamp && at_ < kStamp + 8)
            {
                // The CRC was taken with zeros here.
                uint32_t& w = at_ < kStamp + 4 ? length_ : stamped_;
                w |= uint32_t(b) << (8 * (at_ & 3));
                b = 0;
            }
            crc_ ^= uint32_t(b) << 24;
            for (uint8_t i = 0; i < 8; ++i) crc_ = doubled(crc_);
            // The first letter comes only once in the mark, so a mismatch can
            // only start over there.
            if (matched_ < kMarkLength)
            {
                if (b == markAt(matched_)) ++matched_;
                else matched_ = b == markAt(0) ? 1 : 0;
            }
            ++at_;
        }

        static uint8_t markAt(uint8_t i) { return CORE_READ_BYTE(&kProductMark[i]); }

        // Update writes this lamp's own flash mode, 0 to 3, into the third byte
        // of what it stages, as esptool does; the CRC is that of the file. A CRC
        // is linear: a byte changed by d changes it by d moved past everything
        // that follows, whatever that is. So the original is found without
        // having been kept.
        bool otherFlashMode() const
        {
            const uint32_t changed = crc_ ^ stamped_;
            for (uint32_t d = 1; d < 4; ++d)
                if (times(d << 24, power(at_ - 2)) == changed) return true;
            return false;
        }

        // Products of polynomials over GF(2), modulo the CRC's.
        static uint32_t times(uint32_t a, uint32_t b)
        {
            uint32_t r = 0;
            for (int8_t i = 31; i >= 0; --i)
            {
                r = doubled(r);
                if ((b >> i & 1) != 0) r ^= a;
            }
            return r;
        }

        // x^(8 * bytes): what a CRC is multiplied by as that many zeros pass.
        static uint32_t power(uint32_t bytes)
        {
            uint32_t r = 1, x = 0x100;
            for (; bytes != 0; bytes >>= 1)
            {
                if ((bytes & 1) != 0) r = times(r, x);
                x = times(x, x);
            }
            return r;
        }

        uint32_t at_ = 0;
        uint32_t crc_ = 0xFFFFFFFF;
        uint32_t length_ = 0;
        uint32_t stamped_ = 0;
        uint8_t first_ = 0;
        uint8_t matched_ = 0;
    };
}
