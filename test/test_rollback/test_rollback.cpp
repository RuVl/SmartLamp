// Host tests for the return to the previous firmware (src/rollback): a flash
// that loses power at any chosen operation, a bootloader that does what eboot
// does, and firmwares that crash. The question is always the same - what does
// the next start find, and which firmware runs.

#pragma GCC optimize("O2") // a megabyte is checked at hundreds of starts

#include <unity.h>

#include <string.h>

#include <vector>

#include "rollback/Flow.h"

using namespace rollback;

void setUp() {}
void tearDown() {}

namespace
{
    struct PowerCut
    {
    };

    struct Flash
    {
        std::vector<uint32_t> words = std::vector<uint32_t>(0x400000 / 4, kErased);
        std::vector<bool> written = std::vector<bool>(0x400000 / 4, false); // since the last erase
        long ops = 0, cutAt = 0; // 0: never
        bool torn = false;       // the operation is half done, not merely not begun
        bool broken = false;     // takes no writes

        bool read(uint32_t at, uint32_t* to, uint32_t bytes)
        {
            memcpy(to, &words[at / 4], bytes);
            return true;
        }

        bool write(uint32_t at, const uint32_t* from, uint32_t bytes)
        {
            if (broken) return false;
            const bool cut = ++ops == cutAt;
            for (uint32_t i = 0; i < bytes / 4; ++i)
            {
                if (cut && (!torn || i > bytes / 8)) throw PowerCut{};
                uint32_t v = from[i];
                if (cut && i == bytes / 8) v |= 0xFFFF0000; // the word the power went in
                if (v != kErased)
                {
                    TEST_ASSERT_FALSE_MESSAGE(written[at / 4 + i], "a word written twice without an erase");
                    written[at / 4 + i] = true;
                }
                words[at / 4 + i] &= v;
            }
            if (cut) throw PowerCut{};
            return true;
        }

        bool erase(uint32_t at)
        {
            if (broken) return false;
            const bool cut = ++ops == cutAt;
            if (cut && !torn) throw PowerCut{};
            const uint32_t n = cut ? kSector / 8 : kSector / 4;
            for (uint32_t i = 0; i < n; ++i) words[at / 4 + i] = kErased, written[at / 4 + i] = false;
            if (cut) throw PowerCut{};
            return true;
        }

        void pause() {}
    };

    // A first megabyte: `sectors` of firmware from the bottom, one module at the top.
    std::vector<uint32_t> firmware(uint32_t seed, uint32_t sectors)
    {
        std::vector<uint32_t> w(kImageSize / 4, kErased);
        for (uint32_t i = 0; i < sectors * kSector / 4; ++i) w[i] = (i * 2654435761u) ^ (seed * 40503u);
        for (uint32_t i = 0; i < kSector / 4; ++i) w[i] = i; // the same bootloader in all
        w[kIdOffset / 4] = sectors * kSector;
        w[kIdOffset / 4 + 1] = 0xC0DE0000 + seed;
        for (uint32_t i = 0; i < kSector / 4; ++i) w[(kImageSize - kSector) / 4 + i] = 0x4D4F4400 + i;
        return w;
    }

    const std::vector<uint32_t> A = firmware(1, 3), B = firmware(2, 4), C = firmware(3, 3);
    uint32_t idOf(const std::vector<uint32_t>& f) { return firmwareId(f[kIdOffset / 4], f[kIdOffset / 4 + 1]); }

    struct Lamp
    {
        Flash flash;
        bool resuming = false; // the bootloader of PR 9354, which goes on after a power cut
        uint32_t rtc[kCommandWords] = {};
        bool kept = false; // the guard's word in RTC memory
        uint32_t journal[kCommandWords] = {}; // ... and what it keeps in flash

        explicit Lamp(const std::vector<uint32_t>& f) { put(f); }

        void put(const std::vector<uint32_t>& f)
        {
            for (size_t i = 0; i < f.size(); ++i) flash.words[i] = f[i], flash.written[i] = f[i] != kErased;
        }

        void powerLoss() { memset(rtc, 0, sizeof(rtc)), kept = false; }

        bool holds(const std::vector<uint32_t>& f, uint32_t at = 0)
        {
            return memcmp(&flash.words[at / 4], f.data(), f.size() * 4) == 0;
        }

        // The new image over the old, modules left alone - or the copy over all.
        void bootloader()
        {
            uint32_t* cmd = rtc[0] == kCommandMagic ? rtc : resuming && journal[0] == kCommandMagic ? journal : nullptr;
            if (cmd == nullptr) return;
            TEST_ASSERT_EQUAL_HEX32(commandCrc(cmd), cmd[kCommandWords - 1]);
            if (resuming && cmd == rtc) memcpy(journal, rtc, sizeof(rtc));
            uint32_t sector[kSector / 4];
            for (uint32_t at = 0; at < cmd[4]; at += kSector)
            {
                flash.read(cmd[2] + at, sector, kSector);
                if (at == 0 && memcmp(sector, flash.words.data(), kSector) == 0) continue;
                flash.erase(cmd[3] + at);
                flash.write(cmd[3] + at, sector, kSector);
            }
            memset(rtc, 0, sizeof(rtc));
            memset(journal, 0, sizeof(journal));
        }

        // From reset to the firmware's own code. True if it is being reset
        // again, by the guard.
        bool start()
        {
            bootloader();
            Record r;
            uint32_t piece[kPiece / 4];
            const bool powerLost = !kept;
            kept = true;
            if (!startUp(flash, r, piece, powerLost)) return false;
            returnCommand(rtc);
            return true;
        }

        // What Update leaves behind: the image below the file system, the command.
        void stage(const std::vector<uint32_t>& f)
        {
            const uint32_t size = f[kIdOffset / 4], at = 0x300000 - size;
            for (uint32_t i = 0; i < size / 4; ++i) flash.words[at / 4 + i] = f[i];
            memset(rtc, 0, sizeof(rtc));
            rtc[0] = kCommandMagic, rtc[1] = kCommandCopy, rtc[2] = at, rtc[3] = 0, rtc[4] = size;
            rtc[kCommandWords - 1] = commandCrc(rtc);
        }

        bool save(const std::vector<uint32_t>& next)
        {
            Record r;
            uint32_t pieces[2 * kPiece / 4];
            return setAside(flash, idOf(next), r, pieces);
        }

        Record record()
        {
            Record r;
            flash.read(kJournal, &r.magic, sizeof(r));
            return r;
        }

        uint32_t running()
        {
            uint32_t id = 0;
            readId(flash, kImage, id);
            return id;
        }

        // One start, running for so long, and what ends it.
        enum End { Crash, Plug };
        bool run(uint32_t ms, End end)
        {
            const bool returning = start();
            if (!returning)
            {
                const uint32_t slot = starts() - 1;
                if (ms != 0) flag(offsetof(Record, reached), slot);
                if (ms >= 8000) flag(offsetof(Record, late), slot);
            }
            if (end == Plug) powerLoss();
            return returning;
        }

        // The app's part (Rollback.cpp): the last started slot is this start's.
        void flag(uint32_t offset, uint32_t slot) { setFlag(flash, offset, slot); }
        uint32_t starts()
        {
            const Record r = record();
            uint32_t n = 0;
            while (n < kMaxStarts && r.started[n] != kErased) ++n;
            return n;
        }
    };

    // What B leaves of A's megabyte: B's image and A's module.
    bool isB(Lamp& l) { return l.holds(B); }

    Lamp updated()
    {
        Lamp l(A);
        l.stage(B);
        TEST_ASSERT_TRUE(l.save(B));
        TEST_ASSERT_FALSE(l.start());
        TEST_ASSERT_TRUE(isB(l));
        return l;
    }

    Record onTrialRecord()
    {
        Record r;
        memset(static_cast<void*>(&r), 0xFF, sizeof(r));
        r.magic = kMagic, r.format = kFormat, r.savedId = 1, r.trialId = 2, r.copySize = kImageSize, r.copyCrc = 7;
        r.headCrc = headCrc(r);
        return r;
    }
}

// --- what is agreed with others ---

void test_layout_is_frozen()
{
    TEST_ASSERT_EQUAL(28, offsetof(Record, spare));
    TEST_ASSERT_EQUAL(32, offsetof(Record, good));
    TEST_ASSERT_EQUAL(36, offsetof(Record, badCopy));
    TEST_ASSERT_EQUAL(40, offsetof(Record, ordered));
    TEST_ASSERT_EQUAL(64, offsetof(Record, started));
    TEST_ASSERT_EQUAL(192, offsetof(Record, survived));
    TEST_ASSERT_EQUAL(320, offsetof(Record, reached));
    TEST_ASSERT_EQUAL(448, offsetof(Record, late));
    TEST_ASSERT_EQUAL(576, offsetof(Record, excused));
}

void test_checksums()
{
    const uint32_t digits[2] = {0x34333231, 0x38373635}; // "12345678"
    TEST_ASSERT_EQUAL_HEX32(0x9AE0DAAF, ~crcAdd(crcAdd(kErased, digits[0]), digits[1]));

    // bootloaders/eboot/eboot_command.c, as it is
    const auto eboot = [](const uint8_t* data, size_t length)
    {
        uint32_t crc = 0xffffffff;
        while (length--)
        {
            const uint8_t c = *data++;
            for (uint32_t i = 0x80; i > 0; i >>= 1)
            {
                bool bit = crc & 0x80000000;
                if (c & i) bit = !bit;
                crc <<= 1;
                if (bit) crc ^= 0x04c11db7;
            }
        }
        return crc;
    };
    uint32_t w[kCommandWords];
    returnCommand(w);
    TEST_ASSERT_EQUAL_HEX32(eboot(reinterpret_cast<const uint8_t*>(w), sizeof(w) - 4), w[kCommandWords - 1]);
    TEST_ASSERT_EQUAL_HEX32(kCopy, w[2]);
    TEST_ASSERT_EQUAL_HEX32(0, w[3]);
    TEST_ASSERT_EQUAL_HEX32(0xFF000, w[4]);
}

// --- the table of states (docs/rollback.md) ---

void test_state_table()
{
    struct Row
    {
        const char* what;
        uint32_t running;
        int started, survived;
        bool good, badCopy;
        int ordered;
        Next next;
        uint32_t slot;
    };
    const Row rows[] = {
        {"update recorded, not installed", 1, 0, 0, false, false, 0, Next::Run, 0},
        {"first start of the new one", 2, 0, 0, false, false, 0, Next::Count, 0},
        {"after four failures", 2, 4, 0, false, false, 0, Next::Count, 4},
        {"after five", 2, 5, 0, false, false, 0, Next::Return, 0},
        {"five, but one of them ran well", 2, 5, 1, false, false, 0, Next::Count, 5},
        {"confirmed", 2, 5, 0, true, false, 0, Next::Run, 0},
        {"power lost between the order and the copy", 2, 5, 0, false, false, 1, Next::Return, 1},
        {"copying back never works", 2, 5, 0, false, false, 3, Next::Run, 0},
        {"the copy is damaged", 2, 5, 0, false, true, 0, Next::Run, 0},
        {"the previous one is back", 1, 5, 0, false, false, 1, Next::Run, 0},
        {"a third one, by USB", 3, 5, 0, false, false, 0, Next::Run, 0},
        {"no verdict for 32 starts", 2, 32, 28, false, false, 0, Next::Settle, 0},
    };
    for (const Row& row : rows)
    {
        Record r = onTrialRecord();
        for (int i = 0; i < row.started; ++i) r.started[i] = 0;
        for (int i = 0; i < row.survived; ++i) r.survived[i] = 0;
        for (int i = 0; i < row.ordered; ++i) r.ordered[i] = 0;
        if (row.good) r.good = 0;
        if (row.badCopy) r.badCopy = 0;
        const Decision d = decide(r, row.running, false);
        TEST_ASSERT_EQUAL_MESSAGE(int(row.next), int(d.next), row.what);
        TEST_ASSERT_EQUAL_MESSAGE(row.slot, d.slot, row.what);
    }
}

void test_no_record_no_action()
{
    Record r = onTrialRecord();
    for (int i = 0; i < 9; ++i) r.started[i] = 0;
    for (uint32_t word = 0; word <= kHeadWords; ++word) // any word of the head damaged
        for (uint32_t bit = 0; bit < 32; ++bit)
        {
            Record broken = r;
            (&broken.magic)[word] ^= 1u << bit;
            TEST_ASSERT_TRUE(decide(broken, 2, false).next == Next::Run);
        }
    memset(static_cast<void*>(&r), 0xFF, sizeof(r));
    TEST_ASSERT_TRUE(decide(r, 2, false).next == Next::Run);
    memset(static_cast<void*>(&r), 0, sizeof(r));
    TEST_ASSERT_TRUE(decide(r, 2, false).next == Next::Run);
}

// --- whole updates ---

void test_a_crashing_firmware_is_replaced_once()
{
    Lamp l = updated();
    for (uint32_t i = 1; i < kMaxFailed; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_TRUE(isB(l));
    TEST_ASSERT_TRUE(l.start()); // the sixth: ordered
    TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_TRUE(l.holds(A)); // modules included

    // And that is the end of it, even if the previous one crashes as well.
    const long ops = l.flash.ops;
    for (int i = 0; i < 50; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_EQUAL(ops, l.flash.ops);
    TEST_ASSERT_TRUE(l.holds(A));
}

void test_a_good_firmware_stays()
{
    Lamp l = updated();
    l.flag(offsetof(Record, survived), 0);
    l.flag(offsetof(Record, good), 0);
    const long ops = l.flash.ops;
    for (int i = 0; i < 50; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_TRUE(isB(l));
    TEST_ASSERT_EQUAL(ops, l.flash.ops); // a settled lamp wears nothing
}

void test_no_wifi_is_no_failure()
{
    Lamp l = updated();
    for (int i = 0; i < 60; ++i)
    {
        if (l.starts() <= kMaxStarts && l.record().survived[l.starts() - 1] == kErased)
            l.flag(offsetof(Record, survived), l.starts() - 1);
        TEST_ASSERT_FALSE(l.start());
    }
    TEST_ASSERT_TRUE(isB(l));
    TEST_ASSERT_TRUE(l.record().good != kErased);
}

void test_damaged_copy_is_not_used()
{
    Lamp l = updated();
    l.flash.words[(kCopy + 0x5000) / 4] ^= 0x100;
    for (int i = 0; i < 20; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_TRUE(isB(l));
    TEST_ASSERT_TRUE(l.record().badCopy != kErased);
}

void test_orders_that_never_arrive_end()
{
    Lamp l = updated();
    int ordered = 0;
    for (int i = 0; i < 50; ++i)
    {
        ordered += l.start();
        l.powerLoss();
    }
    TEST_ASSERT_EQUAL(kMaxOrders, ordered);
    TEST_ASSERT_TRUE(isB(l));
}

void test_flash_that_takes_no_writes_runs()
{
    Lamp l = updated();
    for (uint32_t i = 1; i < kMaxFailed; ++i) l.start();
    l.flash.broken = true;
    for (int i = 0; i < 10; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_FALSE(l.save(C));
}

void test_update_of_an_unproven_firmware_keeps_the_proven_copy()
{
    Lamp l = updated();
    l.stage(C);
    TEST_ASSERT_TRUE(l.save(C));
    TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_EQUAL_HEX32(idOf(C), l.running());
    for (uint32_t i = 1; i < kMaxFailed; ++i) l.start();
    TEST_ASSERT_TRUE(l.start());
    l.start();
    TEST_ASSERT_TRUE(l.holds(A));
}

void test_update_of_a_proven_firmware_replaces_the_copy()
{
    Lamp l = updated();
    l.flag(offsetof(Record, good), 0);
    l.stage(C);
    TEST_ASSERT_TRUE(l.save(C));
    TEST_ASSERT_TRUE(l.holds(B, kCopy));
    for (uint32_t i = 0; i < kMaxFailed; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_TRUE(l.start());
    l.start();
    TEST_ASSERT_TRUE(l.holds(B));
}

void test_the_same_build_again_is_no_trial()
{
    Lamp l(A);
    l.stage(A);
    TEST_ASSERT_TRUE(l.save(A));
    for (int i = 0; i < 20; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_TRUE(l.holds(A));
    TEST_ASSERT_EQUAL_HEX32(kErased, l.record().magic);
}

// --- the plug, and five short power-ons in a row (docs/first-start.md) ---

void test_short_power_ons_are_no_failures()
{
    Lamp l = updated();
    for (uint32_t i = 0; i < kMaxExcused; ++i) // the first of them right after the update
    {
        const uint32_t slot = l.starts() - 1;
        l.flag(offsetof(Record, reached), slot);
        l.powerLoss();
        TEST_ASSERT_FALSE(l.start());
        TEST_ASSERT_TRUE(l.record().excused[slot] != kErased);
    }
    TEST_ASSERT_TRUE(isB(l));
    // ... and take nothing from what crashes are allowed.
    for (uint32_t i = 1; i < kMaxFailed; ++i) TEST_ASSERT_FALSE(l.start());
    TEST_ASSERT_TRUE(l.start());
}

void test_a_firmware_that_dies_within_seconds_is_returned()
{
    // By a reset: the reason given to the next start tells it from the plug.
    for (const uint32_t ms : {0u, 1u, 7999u, 8000u, 200000u})
    {
        Lamp l(A);
        l.stage(B);
        l.save(B);
        for (uint32_t i = 0; i < kMaxFailed; ++i) TEST_ASSERT_FALSE(l.run(ms, Lamp::Crash));
        TEST_ASSERT_TRUE(l.start());
        l.start();
        TEST_ASSERT_TRUE(l.holds(A));
    }
    // Hung before loop() where no watchdog looks, or on for a while and of no
    // use: all the owner can do is to switch it off and on.
    for (const uint32_t ms : {0u, 8000u, 200000u})
    {
        Lamp l(A);
        l.stage(B);
        l.save(B);
        for (uint32_t i = 0; i < kMaxFailed; ++i) TEST_ASSERT_FALSE(l.run(ms, Lamp::Plug));
        TEST_ASSERT_TRUE(l.start());
        l.start();
        TEST_ASSERT_TRUE(l.holds(A));
    }
}

void test_crashes_between_short_power_ons_count()
{
    Lamp l(A);
    l.stage(B);
    l.save(B);
    for (uint32_t i = 0; i < kMaxFailed; ++i)
    {
        TEST_ASSERT_FALSE(l.run(1000, Lamp::Plug));
        TEST_ASSERT_FALSE(l.run(1000, Lamp::Crash));
    }
    TEST_ASSERT_TRUE(l.start());
}

void test_endless_switching_returns_in_the_end()
{
    Lamp l(A);
    l.stage(B);
    l.save(B);
    uint32_t n = 0;
    while (!l.run(1000, Lamp::Plug)) TEST_ASSERT_LESS_THAN(kMaxStarts, ++n);
    TEST_ASSERT_EQUAL(kMaxExcused + kMaxFailed, n);
}

// --- power lost at every flash operation ---

namespace
{
    // Runs `act` on copies of `from`, losing power in the first, second, ...
    // operation, both ways; `after` sees what is left.
    template <class Act, class After>
    long everyCut(const Lamp& from, Act act, After after)
    {
        long n = 1;
        for (;; ++n)
        {
            bool cut = false;
            for (bool torn : {false, true})
            {
                Lamp l = from;
                l.flash.ops = 0, l.flash.cutAt = n, l.flash.torn = torn;
                cut = false;
                try { act(l); }
                catch (PowerCut&) { cut = true; }
                if (!cut) break;
                l.powerLoss();
                l.flash.cutAt = 0;
                after(l);
            }
            if (!cut) return n - 1;
        }
    }

    void crashUntilReturned(Lamp& l, const std::vector<uint32_t>& back)
    {
        int starts = 0;
        while (!l.start()) TEST_ASSERT_LESS_OR_EQUAL(int(kMaxFailed), ++starts);
        TEST_ASSERT_FALSE(l.start());
        TEST_ASSERT_TRUE(l.holds(back));
    }
}

void test_power_cut_while_saving()
{
    Lamp first(A); // nothing saved yet
    Lamp again = updated(); // an old copy and an old record are in the way
    again.flag(offsetof(Record, good), 0);
    for (const Lamp& from : {first, again})
    {
        Lamp probe = from;
        const std::vector<uint32_t> now(probe.flash.words.begin(), probe.flash.words.begin() + kImageSize / 4);
        const long cuts = everyCut(
            from, [](Lamp& l) { l.stage(C); l.save(C); },
            [&](Lamp& l)
            {
                // The update is lost and the lamp runs what it ran.
                for (int i = 0; i < 8; ++i) TEST_ASSERT_FALSE(l.start());
                TEST_ASSERT_TRUE(l.holds(now));
                // The next attempt goes through, with a way back.
                l.stage(C);
                TEST_ASSERT_TRUE(l.save(C));
                l.start();
                TEST_ASSERT_EQUAL_HEX32(idOf(C), l.running());
                for (uint32_t i = 1; i < kMaxFailed; ++i) l.start();
                TEST_ASSERT_TRUE(l.start());
                l.start();
                TEST_ASSERT_TRUE(l.holds(now));
            });
        TEST_ASSERT_GREATER_THAN(50, cuts);
    }
}

void test_power_cut_during_a_trial_start()
{
    // The guard's own writes: a start's mark, the order's, the verdict's.
    for (uint32_t before = 0; before <= kMaxFailed; ++before)
    {
        Lamp l = updated();
        for (uint32_t i = 0; i < before; ++i) l.start();
        everyCut(l, [](Lamp& x) { Record r; uint32_t p[kPiece / 4]; startUp(x.flash, r, p, false); },
                 [](Lamp& x) { crashUntilReturned(x, A); });
    }
    Lamp l = updated();
    const auto confirm = [](Lamp& x)
    {
        x.flag(offsetof(Record, survived), 0);
        x.flag(offsetof(Record, good), 0);
    };
    // An excuse noted, or not, or half: the start is still one the plug ended.
    Lamp brief = updated();
    brief.flag(offsetof(Record, reached), 0);
    everyCut(brief, [](Lamp& x) { x.powerLoss(); x.start(); }, [](Lamp& x)
    {
        TEST_ASSERT_FALSE(x.start());
        TEST_ASSERT_TRUE(x.record().excused[0] != kErased);
    });
    everyCut(l, confirm, [](Lamp& x)
    {
        for (uint32_t i = 0; i < 3; ++i) TEST_ASSERT_FALSE(x.start());
        TEST_ASSERT_TRUE(isB(x));
    });
}

// The known hole: eboot of core 3.1.2 forgets what it was copying. Written down
// as a test so that nobody takes the opposite for granted.
void test_power_cut_while_the_bootloader_copies()
{
    Lamp l(A);
    l.stage(B);
    l.save(B);
    long mixed = 0;
    const auto boot = [](Lamp& x) { x.bootloader(); };
    const long cuts = everyCut(l, boot, [&](Lamp& x) { x.bootloader(); mixed += !x.holds(A) && !isB(x); });
    TEST_ASSERT_EQUAL(2 * 3, cuts); // three sectors: an erase and a write each
    TEST_ASSERT_EQUAL(2 * cuts - 1, mixed); // all but the cut before the first erase

    // The one of PR 9354 finishes, there and back.
    l.resuming = true;
    everyCut(l, boot, [](Lamp& x) { x.bootloader(); TEST_ASSERT_TRUE(isB(x)); });
    Lamp back = updated();
    back.resuming = true;
    while (!back.start()) {}
    everyCut(back, boot, [](Lamp& x) { x.start(); TEST_ASSERT_TRUE(x.holds(A)); });
}

int main(int, char**)
{
    UNITY_BEGIN();
    RUN_TEST(test_layout_is_frozen);
    RUN_TEST(test_checksums);
    RUN_TEST(test_state_table);
    RUN_TEST(test_no_record_no_action);
    RUN_TEST(test_a_crashing_firmware_is_replaced_once);
    RUN_TEST(test_a_good_firmware_stays);
    RUN_TEST(test_no_wifi_is_no_failure);
    RUN_TEST(test_damaged_copy_is_not_used);
    RUN_TEST(test_orders_that_never_arrive_end);
    RUN_TEST(test_flash_that_takes_no_writes_runs);
    RUN_TEST(test_update_of_an_unproven_firmware_keeps_the_proven_copy);
    RUN_TEST(test_update_of_a_proven_firmware_replaces_the_copy);
    RUN_TEST(test_the_same_build_again_is_no_trial);
    RUN_TEST(test_short_power_ons_are_no_failures);
    RUN_TEST(test_a_firmware_that_dies_within_seconds_is_returned);
    RUN_TEST(test_crashes_between_short_power_ons_count);
    RUN_TEST(test_endless_switching_returns_in_the_end);
    RUN_TEST(test_power_cut_while_saving);
    RUN_TEST(test_power_cut_during_a_trial_start);
    RUN_TEST(test_power_cut_while_the_bootloader_copies);
    return UNITY_END();
}
