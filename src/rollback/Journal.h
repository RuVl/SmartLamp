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

    // Five short power-ons in a row are how the owner asks for the lamp's
    // password (hal/PowerLog.h): a start ended by the plug within seconds says
    // nothing about the firmware. Two such gestures are let pass. Whoever goes
    // on switching has a lamp that does not do what it should, although it
    // neither crashes nor trips the watchdog, and gets the previous firmware.
    constexpr uint32_t kMaxExcused = 10;

    // A word of RTC memory (its number among the user's 128): there after any
    // reset, gone with the power. The guard leaves it at every start. Past the
    // bootloader's command, the module guard's words and the self-update's.
    constexpr uint32_t kPowerSlot = 52;
    constexpr uint32_t kPowerKept = 0x4B455054;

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
        uint32_t reached[kMaxStarts];  // it got through setup() and into loop()
        uint32_t late[kMaxStarts];     // it was on for longer than a short power-on
        uint32_t excused[kMaxStarts];  // the plug ended it before that: no failure
    };
    constexpr uint32_t kHeadWords = offsetof(Record, headCrc) / 4;
    static_assert(sizeof(Record) == 176 * 4 && sizeof(Record) <= kSector, "the layout is shared between firmwares");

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
        bool excuse;   // set excused[] of the start before this one first
    };

    // On trial means exactly the build the record names. Anything else that is
    // running came another way (USB, a build without this code) and is not ours
    // to replace.
    ROLLBACK_INLINE bool onTrial(const Record& r, uint32_t running)
    {
        return valid(r) && running == r.trialId && running != r.savedId && r.good == kErased;
    }

    // `powerLost`: what ended the previous start was the plug, not a crash, the
    // watchdog or a restart. That is known only now, by the start after it. A
    // firmware that dies in its first seconds comes back by a reset, with the
    // power on, so each of its deaths counts however early it is; one that
    // hangs before loop() where no watchdog looks is counted by reached[].
    ROLLBACK_INLINE Decision decide(const Record& r, uint32_t running, bool powerLost)
    {
        if (!onTrial(r, running)) return {Next::Run, 0, false};
        uint32_t starts = 0, failed = 0, excused = 0;
        for (uint32_t i = 0; i < kMaxStarts; ++i)
        {
            if (r.started[i] == kErased) continue;
            starts = i + 1;
            if (r.survived[i] != kErased) continue;
            if (r.excused[i] != kErased) ++excused;
            else ++failed;
        }
        bool excuse = false;
        if (starts != 0 && powerLost && excused < kMaxExcused)
        {
            const uint32_t last = starts - 1;
            excuse = r.survived[last] == kErased && r.excused[last] == kErased &&
                     r.reached[last] != kErased && r.late[last] == kErased;
            failed -= excuse;
        }
        if (failed >= kMaxFailed)
        {
            const uint32_t n = orders(r);
            if (r.badCopy != kErased || n >= kMaxOrders) return {Next::Run, 0, false};
            return {Next::Return, n, false};
        }
        if (starts == kMaxStarts) return {Next::Settle, 0, excuse};
        return {Next::Count, starts, excuse};
    }
}
