#pragma once
// The return to the previous firmware: where things lie in flash, what is
// written down between restarts, and the decision made at every start. Nothing
// but logic here - no Arduino, no flash driver - so host tests can pull the
// plug at every flash operation (test/test_rollback).
//
// docs/rollback.md tells the whole story. In short: before a staged update is
// allowed to replace the running firmware, that firmware is copied aside and a
// record is written: "from A to B". B's starts are counted in the record until
// B is found to work. Too many failed starts, and A is copied back.
//
// Everything here is read by firmwares older and newer than this one: a layout
// once shipped stays. Another one needs another kFormat, which this code then
// treats as no record at all.

#include <stddef.h>
#include <stdint.h>

namespace rollback
{
    // --- flash, 4 MB, eagle.flash.4m1m.ld ---
    // tools/rollback_check.py holds these against the linker's symbols after
    // every build with LAMP_ROLLBACK.
    constexpr uint32_t kSector = 4096;
    constexpr uint32_t kImage = 0x000000;     // bootloader, firmware, effect modules
    constexpr uint32_t kImageSize = 0x0FF000; // the last sector is the export table: rebuilt at a start
    constexpr uint32_t kCopy = 0x100000;      // the same, set aside
    constexpr uint32_t kStageFloor = 0x200000; // Update lays a new image from 0x300000 downwards
    constexpr uint32_t kJournal = 0x3FA000;   // between LittleFS and the EEPROM sector, nobody's

    // Two words of every Arduino image, behind its headers: length and CRC of
    // the whole image, written by elf2bin.py. Together they tell builds apart.
    constexpr uint32_t kIdOffset = 0x1010;

    // --- the record ---
    constexpr uint32_t kErased = 0xFFFFFFFF;
    constexpr uint32_t kMagic = 0x42524C53; // "SLRB"
    constexpr uint32_t kFormat = 1;

    // Above the module guard's two (modules/Store.cpp): a bad module must be
    // dropped before it costs a good firmware its place.
    constexpr uint32_t kMaxFailed = 5;
    // A flash that will not take the copy must not keep the lamp in a circle.
    constexpr uint32_t kMaxOrders = 3;
    constexpr uint32_t kMaxStarts = 32;

    // A flag is one word, written once between erases: a second write to the
    // same word is not safe on every flash chip (PUYA). Any value but kErased
    // counts as set, so a flag cut off half way is a flag.
    struct Record
    {
        uint32_t magic;
        uint32_t format;
        uint32_t savedId; // the firmware in the copy
        uint32_t trialId; // the one that replaces it
        uint32_t copySize;
        uint32_t copyCrc;
        uint32_t headCrc; // of the words above
        uint32_t spare;

        uint32_t good;    // the trial is over, the new firmware stays
        uint32_t badCopy; // the copy does not match its checksum: no way back
        uint32_t ordered[kMaxOrders]; // the bootloader was told to copy back
        uint32_t spare2[3];
        uint32_t started[kMaxStarts];
        uint32_t survived[kMaxStarts]; // that start ran for long enough, or ended on purpose
    };
    constexpr uint32_t kHeadWords = offsetof(Record, headCrc) / 4;
    static_assert(sizeof(Record) == 80 * 4 && sizeof(Record) <= kSector, "the layout is shared between firmwares");

// The guard runs before the flash cache is on, and may not call anything that
// is not in RAM: its parts have to be inlined into it, not merely may.
#define ROLLBACK_INLINE __attribute__((always_inline)) inline

    // CRC-32, zlib's, a word at a time.
    ROLLBACK_INLINE uint32_t crcAdd(uint32_t crc, uint32_t word)
    {
        crc ^= word;
        for (uint32_t i = 0; i < 32; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
        return crc;
    }

    ROLLBACK_INLINE uint32_t firmwareId(uint32_t length, uint32_t crc)
    {
        const uint32_t id = crc ^ length;
        return id == kErased ? 0 : id; // an erased word stands for "none"
    }

    ROLLBACK_INLINE uint32_t headCrc(const Record& r)
    {
        const uint32_t* w = &r.magic;
        uint32_t crc = kErased;
        for (uint32_t i = 0; i < kHeadWords; ++i) crc = crcAdd(crc, w[i]);
        return ~crc;
    }

    ROLLBACK_INLINE bool valid(const Record& r)
    {
        return r.magic == kMagic && r.format == kFormat && r.copySize == kImageSize && r.headCrc == headCrc(r);
    }

    ROLLBACK_INLINE uint32_t orders(const Record& r)
    {
        uint32_t n = 0;
        for (uint32_t i = 0; i < kMaxOrders; ++i) n += r.ordered[i] != kErased;
        return n;
    }

    enum class Next : uint8_t
    {
        Run,    // nothing to do with us
        Count,  // on trial: mark this start, run
        Settle, // on trial for ever without a verdict: it works, note it, run
        Return, // too many failures: order the copy back
    };

    struct Decision
    {
        Next next;
        uint32_t slot; // the flag to set: of started[] or ordered[]
    };

    // On trial means exactly the build the record names. Anything else that is
    // running came another way (USB, a build without this code) and is not ours
    // to replace.
    ROLLBACK_INLINE bool onTrial(const Record& r, uint32_t running)
    {
        return valid(r) && running == r.trialId && running != r.savedId && r.good == kErased;
    }

    ROLLBACK_INLINE Decision decide(const Record& r, uint32_t running)
    {
        if (!onTrial(r, running)) return {Next::Run, 0};
        uint32_t starts = 0, failed = 0;
        for (uint32_t i = 0; i < kMaxStarts; ++i)
        {
            if (r.started[i] == kErased) continue;
            starts = i + 1;
            failed += r.survived[i] == kErased;
        }
        if (failed >= kMaxFailed)
        {
            const uint32_t n = orders(r);
            if (r.badCopy != kErased || n >= kMaxOrders) return {Next::Run, 0};
            return {Next::Return, n};
        }
        if (starts == kMaxStarts) return {Next::Settle, 0};
        return {Next::Count, starts};
    }
}
