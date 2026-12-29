#pragma once
// The steps that touch flash, over any flash: the lamp's ROM calls at the start
// (Entry.cpp), the SDK's while it runs (Rollback.cpp), a simulated one that
// loses power on request (test/test_rollback). F has
//   bool read(uint32_t at, uint32_t* words, uint32_t bytes);
//   bool write(uint32_t at, const uint32_t* words, uint32_t bytes);
//   bool erase(uint32_t at);   // the sector at this address
// and pause(), called often during what takes seconds.

#include "Journal.h"

namespace rollback
{
    constexpr uint32_t kPiece = 256; // a flash page; two of them fit the loop() stack

    // --- the bootloader's command (eboot_command.h) ---
    // It lies in RTC memory: a reset keeps it, power loss does not.
    constexpr uint32_t kCommandWords = 32;
    constexpr uint32_t kCommandMagic = 0xEB001000;
    constexpr uint32_t kCommandCopy = 1;

    // eboot's CRC: most significant bit first, over the bytes in memory order.
    ROLLBACK_INLINE uint32_t commandCrc(const uint32_t* w)
    {
        uint32_t crc = kErased;
        for (uint32_t i = 0; i < (kCommandWords - 1) * 4; ++i)
        {
            const uint32_t byte = (w[i / 4] >> (8 * (i % 4))) & 0xFF;
            crc ^= byte << 24;
            for (uint32_t b = 0; b < 8; ++b) crc = (crc << 1) ^ (0x04C11DB7u & (0u - (crc >> 31)));
        }
        return crc;
    }

    ROLLBACK_INLINE void returnCommand(uint32_t* w)
    {
        for (uint32_t i = 0; i < kCommandWords; ++i) w[i] = 0;
        w[0] = kCommandMagic;
        w[1] = kCommandCopy;
        w[2] = kCopy;
        w[3] = kImage;
        w[4] = kImageSize;
        w[kCommandWords - 1] = commandCrc(w);
    }

    template <class F>
    ROLLBACK_INLINE bool readId(F& f, uint32_t image, uint32_t& id)
    {
        uint32_t w[2];
        if (!f.read(image + kIdOffset, w, sizeof(w))) return false;
        id = firmwareId(w[0], w[1]);
        return true;
    }

    ROLLBACK_INLINE uint32_t flagAt(uint32_t offset, uint32_t slot) { return kJournal + offset + slot * 4; }

    template <class F>
    ROLLBACK_INLINE bool setFlag(F& f, uint32_t offset, uint32_t slot)
    {
        const uint32_t zero = 0;
        return f.write(flagAt(offset, slot), &zero, 4);
    }

    template <class F>
    ROLLBACK_INLINE bool copyIntact(F& f, uint32_t crcWanted, uint32_t* piece)
    {
        uint32_t crc = kErased;
        for (uint32_t at = 0; at < kImageSize; at += kPiece)
        {
            if (!f.read(kCopy + at, piece, kPiece)) return false;
            for (uint32_t i = 0; i < kPiece / 4; ++i) crc = crcAdd(crc, piece[i]);
            f.pause();
        }
        return ~crc == crcWanted;
    }

    // The whole of a start. True: the caller gives the bootloader the command
    // from returnCommand() and resets. False: go on and run.
    // A flash that fails to answer or to write ends in "run": that is what the
    // lamp did before there was a guard.
    template <class F>
    ROLLBACK_INLINE bool startUp(F& f, Record& r, uint32_t* piece, bool powerLost)
    {
        uint32_t running;
        if (!f.read(kJournal, &r.magic, sizeof(r)) || !readId(f, kImage, running)) return false;
        const Decision d = decide(r, running, powerLost);
        // Before this start is noted: from then on it is the one judged.
        if (d.excuse) setFlag(f, offsetof(Record, excused), d.slot - 1);
        switch (d.next)
        {
        case Next::Run: return false;
        case Next::Count: setFlag(f, offsetof(Record, started), d.slot); return false;
        case Next::Settle: setFlag(f, offsetof(Record, good), 0); return false;
        case Next::Return: break;
        }
        // Copying back something else than what was set aside would turn a bad
        // firmware into none.
        if (!copyIntact(f, r.copyCrc, piece))
        {
            setFlag(f, offsetof(Record, badCopy), 0);
            return false;
        }
        // Noted before it is done, and not done unnoted: this count is what
        // ends the circle if the copy never arrives.
        return setFlag(f, offsetof(Record, ordered), d.slot);
    }

    // Sets the running firmware aside and writes the record that puts `trialId`
    // on trial. Power may go at any point: the first megabyte is only read here.
    // `pieces` is room for two of them.
    template <class F>
    bool setAside(F& f, uint32_t trialId, Record& r, uint32_t* pieces)
    {
        uint32_t running;
        if (!f.read(kJournal, &r.magic, sizeof(r)) || !readId(f, kImage, running)) return false;
        if (running == trialId) return true; // the same build again: nothing to come back from

        uint32_t* const from = pieces;
        uint32_t* const to = pieces + kPiece / 4;
        uint32_t savedId, copyCrc;

        if (onTrial(r, running) && copyIntact(f, r.copyCrc, from))
        {
            // The running firmware has not proved itself yet. The copy holds
            // the last one that did, and stays.
            savedId = r.savedId;
            copyCrc = r.copyCrc;
            if (!f.erase(kJournal)) return false;
        }
        else
        {
            // Before the copy changes, no record may vouch for it any more.
            bool blank = true;
            for (uint32_t i = 0; i < sizeof(r) / 4; ++i) blank = blank && (&r.magic)[i] == kErased;
            if (!blank && !f.erase(kJournal)) return false;

            uint32_t crc = kErased;
            for (uint32_t sector = 0; sector < kImageSize; sector += kSector)
            {
                bool same = true;
                for (uint32_t at = sector; same && at < sector + kSector; at += kPiece)
                {
                    if (!f.read(kImage + at, from, kPiece) || !f.read(kCopy + at, to, kPiece)) return false;
                    for (uint32_t i = 0; same && i < kPiece / 4; ++i) same = from[i] == to[i];
                }
                f.pause();
                // Most of an update leaves most of the copy as it is: free
                // space, modules. Those sectors cost neither time nor wear.
                if (!same && !f.erase(kCopy + sector)) return false;
                for (uint32_t at = sector; at < sector + kSector; at += kPiece)
                {
                    if (!f.read(kImage + at, from, kPiece)) return false;
                    if (!same && !f.write(kCopy + at, from, kPiece)) return false;
                    for (uint32_t i = 0; i < kPiece / 4; ++i) crc = crcAdd(crc, from[i]);
                }
                f.pause();
            }
            copyCrc = ~crc;
            if (!copyIntact(f, copyCrc, from)) return false;
            savedId = running;
        }
        // In the caller's record: two of them are too much for the loop() stack.
        r.magic = kMagic;
        r.format = kFormat;
        r.savedId = savedId;
        r.trialId = trialId;
        r.copySize = kImageSize;
        r.copyCrc = copyCrc;
        r.headCrc = headCrc(r);
        if (!f.write(kJournal, &r.magic, (kHeadWords + 1) * 4)) return false;
        return f.read(kJournal, &r.magic, sizeof(r)) && valid(r) && r.trialId == trialId;
    }
}
