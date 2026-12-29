#pragma once
// An effect as a module: a file the lamp writes into free flash and runs from
// there, without being reflashed. This header is the format and nothing else -
// no Arduino, no flash driver - so tools and host tests can check it.
//
// The file:
//
//     Header (64 bytes, part of the image) and the rest of the image, cut into
//     chunks of kChunkData bytes; after each chunk, kChunkMap bytes with one
//     bit per 32-bit word of it;
//     the signature, kTrailer bytes: RSA-3072, PKCS#1 v1.5 over the SHA-256 of
//     everything before it. Zeros in an unsigned file.
//
// A set bit marks a word that holds an address inside the module, stored as an
// offset from its start: the loader adds the address it put the module at.
// That is the only relocation there is. Whatever a module needs from the
// firmware it calls through the export table (Exports.S), which sits at the
// same address in every firmware - so a module survives a firmware update
// without being touched, as long as the ABI number holds.
//
// Chunks, not one table for the file: the loader then needs one chunk of RAM
// at a time, whatever the module's size.

#include <stddef.h>
#include <stdint.h>

namespace modules
{
    constexpr uint32_t kMagic = 0x444D4C53;      // "SLMD"
    constexpr uint32_t kTableMagic = 0x544D4C53; // "SLMT"
    constexpr uint16_t kFormat = 2; // 1 was the trial: no signature
    constexpr uint16_t kTargetEsp8266 = 1;

    // What an effect sees of core/ besides the exported functions: the layout
    // of Param, Frame, Env, EffectDesc, and the meaning of every export. Raise
    // it when any of that changes - older modules are then left alone, not run.
    constexpr uint32_t kAbi = 1;

    // The matrix an effect is compiled for: its size is a constant in the code.
    constexpr uint32_t kMatrix = MATRIX_WIDTH | MATRIX_HEIGHT << 8 | (MATRIX_WRAP_X ? 1u : 0u) << 16;

    constexpr uint32_t kErased = 0xFFFFFFFF;

    constexpr size_t kChunkData = 1024;
    constexpr size_t kChunkMap = kChunkData / 32;
    constexpr size_t kChunkFile = kChunkData + kChunkMap;

    constexpr size_t kTrailer = 384;

    // The largest effect so far is 7.4 KB.
    constexpr uint32_t kMaxImage = 32 * 1024;

    // Whole 32-bit words: the header is read straight from flash.
    struct Header
    {
        uint32_t magic;       // written last, so a half-written module is not one
        uint32_t formatTarget; // kFormat << 16 | target
        uint32_t abi;
        uint32_t size;        // of the image, this header included; a multiple of 4
        uint32_t descOffset;  // the core::EffectDesc
        uint32_t arena;       // sizeof the effect
        uint32_t id;          // the effect's id, fnv1a(name)
        uint32_t version;     // of the effect
        uint32_t exports;     // how many table entries it relies on
        uint32_t fileCrc;     // of the file between this header and the signature
        // Filled in by the lamp when the module is in place:
        uint32_t loadAddress;
        uint32_t imageCrc;    // of the image after this header, as relocated
        uint32_t matrix;      // kMatrix of the build
        uint32_t toggles;     // the lamp's: is it switched off, see switchedOff()
        uint32_t reserved[2];
    };

    constexpr size_t kHeaderSize = 64;
    static_assert(sizeof(Header) == kHeaderSize, "the header is part of the file format");

    // CRC-32 (zlib's), bitwise: a table would cost 1 KB of RAM or flash for a
    // few KB checked once per boot. Feed it word by word from flash.
    constexpr uint32_t kCrcStart = 0xFFFFFFFF;

    inline uint32_t crcByte(uint32_t crc, uint8_t b)
    {
        crc ^= b;
        for (uint8_t i = 0; i < 8; ++i) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0u);
        return crc;
    }

    inline uint32_t crcWord(uint32_t crc, uint32_t w)
    {
        for (uint8_t i = 0; i < 4; ++i) crc = crcByte(crc, uint8_t(w >> (8 * i)));
        return crc;
    }

    constexpr uint32_t crcEnd(uint32_t crc) { return ~crc; }

    // Whether a module is switched off is kept in its own header, so it survives
    // power loss and goes away with the module. Flash bits only go from 1 to 0
    // without an erase: every change clears one more, and an odd number of
    // cleared bits means off. 32 changes, then zero: a reinstall starts over.
    inline bool switchedOff(uint32_t toggles) { return (__builtin_popcount(~toggles) & 1) != 0; }
    constexpr uint32_t toggled(uint32_t toggles) { return toggles & (toggles - 1); }

    // Two copies of one effect are left when the power goes between the new
    // one's magic and the old one's removal. Is `a` the one to keep? `whole`:
    // its checksum is right.
    inline bool betterCopy(const Header& a, bool aWhole, const Header& b, bool bWhole)
    {
        if (aWhole != bWhole) return aWhole;
        if (a.version != b.version) return a.version > b.version;
        return !switchedOff(a.toggles); // the same again, put in to replace it
    }

    // How many chunks an image of `size` bytes is cut into, where the signature
    // starts and the length of the whole file.
    constexpr uint32_t chunkCount(uint32_t size) { return (size + kChunkData - 1) / kChunkData; }
    constexpr uint32_t trailerAt(uint32_t size) { return size + chunkCount(size) * kChunkMap; }
    constexpr uint32_t fileSize(uint32_t size) { return trailerAt(size) + kTrailer; }

    // The image bytes in chunk n.
    constexpr uint32_t chunkBytes(uint32_t size, uint32_t n)
    {
        return size - n * kChunkData < kChunkData ? size - n * kChunkData : uint32_t(kChunkData);
    }

    // Turns a chunk's offsets into addresses. False if a marked word points
    // outside the module - a damaged file, whatever its checksum says.
    inline bool relocate(uint32_t* words, uint32_t bytes, const uint8_t* map, uint32_t base, uint32_t imageSize)
    {
        for (uint32_t i = 0; i < bytes / 4; ++i)
        {
            if (!((map[i >> 3] >> (i & 7)) & 1)) continue;
            if (words[i] >= imageSize) return false;
            words[i] += base;
        }
        return true;
    }

    enum class Verdict : uint8_t { Ok, NotModule, WrongLamp, OtherAbi, Broken, TooLarge };

    // Everything about a header that can be told without the image.
    // `exports` and `arena` are what this firmware offers.
    inline Verdict judge(const Header& h, uint32_t exports, uint32_t arena)
    {
        if (h.magic != kMagic) return Verdict::NotModule;
        if ((h.formatTarget & 0xFFFF) != kTargetEsp8266) return Verdict::WrongLamp;
        // Before anything the format may have changed the meaning of.
        if (h.formatTarget >> 16 != kFormat) return Verdict::OtherAbi;
        if (h.matrix != kMatrix) return Verdict::WrongLamp;
        if (h.abi != kAbi || h.exports > exports) return Verdict::OtherAbi;
        if (h.size > kMaxImage || h.arena > arena) return Verdict::TooLarge;
        if (h.size <= kHeaderSize || h.size % 4 != 0) return Verdict::Broken;
        if (h.descOffset < kHeaderSize || h.descOffset % 4 != 0 || h.descOffset > h.size - 20) return Verdict::Broken;
        return Verdict::Ok;
    }
}
