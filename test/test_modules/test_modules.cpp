// Host tests for the module file format (src/modules/Format.h): what the lamp
// accepts, and that a chunk is relocated the way tools/module.py marks it.

#include <unity.h>

#include <string.h>

#include "modules/Format.h"

using namespace modules;

void setUp() {}
void tearDown() {}

namespace
{
    Header good()
    {
        Header h{};
        h.magic = kMagic;
        h.formatTarget = uint32_t(kFormat) << 16 | kTargetEsp8266;
        h.abi = kAbi;
        h.size = 3232;
        h.descOffset = 64;
        h.arena = 184;
        h.exports = 60;
        h.matrix = 0x00011010; // the 16x16 cylinder
        h.toggles = kErased;
        return h;
    }

    Verdict judged(const Header& h) { return judge(h, 77, 768); }
}

void test_a_good_header_is_accepted() { TEST_ASSERT_TRUE(judged(good()) == Verdict::Ok); }

void test_headers_that_must_not_run()
{
    Header h = good();
    h.magic = kErased;
    TEST_ASSERT_TRUE(judged(h) == Verdict::NotModule);

    h = good();
    h.formatTarget = uint32_t(kFormat) << 16 | 2; // the ESP32-S3 lamp's
    TEST_ASSERT_TRUE(judged(h) == Verdict::WrongLamp);

    h = good();
    h.formatTarget = 1u << 16 | kTargetEsp8266; // the trial's, without a signature
    TEST_ASSERT_TRUE(judged(h) == Verdict::OtherAbi);

    h = good();
    h.matrix = 0x00010810; // eight rows
    TEST_ASSERT_TRUE(judged(h) == Verdict::WrongLamp);

    h = good();
    h.matrix = 0x00001010; // a flat panel
    TEST_ASSERT_TRUE(judged(h) == Verdict::WrongLamp);

    h = good();
    h.abi = kAbi + 1;
    TEST_ASSERT_TRUE(judged(h) == Verdict::OtherAbi);

    h = good();
    h.exports = 78; // calls a function this firmware does not have yet
    TEST_ASSERT_TRUE(judged(h) == Verdict::OtherAbi);

    h = good();
    h.arena = 769;
    TEST_ASSERT_TRUE(judged(h) == Verdict::TooLarge);

    h = good();
    h.size = kErased;
    TEST_ASSERT_TRUE(judged(h) == Verdict::TooLarge);

    h = good();
    h.size = 3233;
    TEST_ASSERT_TRUE(judged(h) == Verdict::Broken);

    h = good();
    h.size = kHeaderSize;
    TEST_ASSERT_TRUE(judged(h) == Verdict::Broken);

    h = good();
    h.descOffset = h.size - 16; // the descriptor would run past the end
    TEST_ASSERT_TRUE(judged(h) == Verdict::Broken);
}

void test_only_marked_words_are_relocated()
{
    uint32_t words[kChunkData / 4] = {};
    uint8_t map[kChunkMap] = {};
    words[0] = 100;
    words[9] = 200;
    words[255] = 300;
    map[1] = 1 << 1;   // word 9
    map[31] = 1 << 7;  // word 255
    TEST_ASSERT_TRUE(relocate(words, kChunkData, map, 0x402F0000, 1000));
    TEST_ASSERT_EQUAL_UINT32(100, words[0]);
    TEST_ASSERT_EQUAL_UINT32(0x402F0000 + 200, words[9]);
    TEST_ASSERT_EQUAL_UINT32(0x402F0000 + 300, words[255]);
}

void test_an_address_outside_the_module_is_refused()
{
    uint32_t words[2] = {0, 1000};
    uint8_t map[kChunkMap] = {2};
    TEST_ASSERT_FALSE(relocate(words, 8, map, 0x402F0000, 1000));
}

void test_chunks_cover_the_image()
{
    TEST_ASSERT_EQUAL_UINT32(1, chunkCount(68));
    TEST_ASSERT_EQUAL_UINT32(1, chunkCount(1024));
    TEST_ASSERT_EQUAL_UINT32(2, chunkCount(1028));
    TEST_ASSERT_EQUAL_UINT32(4, chunkCount(3232));
    TEST_ASSERT_EQUAL_UINT32(160, chunkBytes(3232, 3));
    TEST_ASSERT_EQUAL_UINT32(3232 + 4 * 32, trailerAt(3232));
    TEST_ASSERT_EQUAL_UINT32(3232 + 4 * 32 + 384, fileSize(3232));
}

void test_crc_is_zlibs()
{
    // zlib.crc32(b"12345678"), which tools/module.py puts in the header.
    uint32_t bytewise = kCrcStart;
    for (const char* p = "12345678"; *p != 0; ++p) bytewise = crcByte(bytewise, uint8_t(*p));
    TEST_ASSERT_EQUAL_HEX32(0x9AE0DAAF, crcEnd(bytewise));
    TEST_ASSERT_EQUAL_HEX32(0x9AE0DAAF, crcEnd(crcWord(crcWord(kCrcStart, 0x34333231), 0x38373635)));
}

void test_switching_off_and_on_only_clears_bits()
{
    // Flash bits go from 1 to 0 without an erase, never back.
    uint32_t w = kErased;
    TEST_ASSERT_FALSE(switchedOff(w));
    for (uint8_t i = 0; i < 16; ++i)
    {
        const uint32_t off = toggled(w);
        TEST_ASSERT_TRUE(switchedOff(off));
        TEST_ASSERT_EQUAL_HEX32(off, off & w);
        w = toggled(off);
        TEST_ASSERT_FALSE(switchedOff(w));
        TEST_ASSERT_EQUAL_HEX32(w, w & off);
    }
    TEST_ASSERT_EQUAL_HEX32(0, w); // used up: a fresh install starts over
}

void test_of_two_copies_the_sound_and_newer_one_stays()
{
    Header first = good(), second = good();
    first.version = 2;
    second.version = 3;
    TEST_ASSERT_TRUE(betterCopy(second, true, first, true));
    TEST_ASSERT_FALSE(betterCopy(first, true, second, true));
    TEST_ASSERT_TRUE(betterCopy(first, true, second, false)); // the newer one is damaged

    // Reinstalled because the crash guard had switched it off.
    second.version = 2;
    first.toggles = toggled(kErased);
    TEST_ASSERT_TRUE(betterCopy(second, true, first, true));
    TEST_ASSERT_FALSE(betterCopy(first, true, second, true));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_good_header_is_accepted);
    RUN_TEST(test_headers_that_must_not_run);
    RUN_TEST(test_only_marked_words_are_relocated);
    RUN_TEST(test_an_address_outside_the_module_is_refused);
    RUN_TEST(test_chunks_cover_the_image);
    RUN_TEST(test_crc_is_zlibs);
    RUN_TEST(test_switching_off_and_on_only_clears_bits);
    RUN_TEST(test_of_two_copies_the_sound_and_newer_one_stays);
    return UNITY_END();
}
