// Host tests for the check of a new firmware (src/net/ImageCheck.h). The image
// is made up; its CRC was computed by elf2bin.py of the ESP8266 core, so the
// test does not agree with itself only.

#include <unity.h>

#include <string.h>

#include <initializer_list>

#include "net/ImageCheck.h"

using net::ImageCheck;
using Verdict = ImageCheck::Verdict;

void setUp() {}
void tearDown() {}

namespace
{
    constexpr uint32_t kSize = 0x1100, kStamp = 0x1010, kMark = 0x1040;
    constexpr uint32_t kCrc = 0x0D2EF788;

    struct Image
    {
        uint8_t bytes[kSize + 16];
        uint32_t size = kSize;

        Image()
        {
            for (uint32_t i = 0; i < sizeof(bytes); ++i) bytes[i] = uint8_t(i * 7 + (i >> 8));
            const uint8_t head[4] = {0xE9, 2, 2, 0x40};
            memcpy(bytes, head, sizeof(head));
            memcpy(bytes + kMark, "SmartLamp v2", 12);
            stamp(kSize, kCrc);
        }

        void stamp(uint32_t length, uint32_t crc)
        {
            memcpy(bytes + kStamp, &length, 4);
            memcpy(bytes + kStamp + 4, &crc, 4);
        }

        Verdict judged(size_t piece = 128) const
        {
            ImageCheck check;
            for (uint32_t at = 0; at < size; at += piece)
                check.add(bytes + at, size - at < piece ? size - at : piece);
            return check.verdict();
        }
    };
}

void test_a_whole_image_is_good_in_pieces_of_any_size()
{
    const Image image;
    for (size_t piece : {1, 7, 128, 4096}) TEST_ASSERT_TRUE(image.judged(piece) == Verdict::Good);
}

void test_the_flash_mode_may_have_been_set_by_the_lamp()
{
    Image image;
    for (uint8_t mode = 0; mode < 4; ++mode)
    {
        image.bytes[2] = mode;
        TEST_ASSERT_TRUE(image.judged() == Verdict::Good);
    }
    image.bytes[2] = 6;
    TEST_ASSERT_TRUE(image.judged() == Verdict::Broken);
}

void test_an_image_cut_short_is_broken()
{
    Image image;
    for (uint32_t size : {1u, 0x1000u, 0x1014u, kSize - 1})
    {
        image.size = size;
        TEST_ASSERT_TRUE(image.judged() == Verdict::Broken);
    }
    image.size = kSize + 16; // or with something after its end
    TEST_ASSERT_TRUE(image.judged() == Verdict::Broken);
}

void test_any_changed_byte_is_broken()
{
    for (uint32_t at : {1u, 3u, 100u, kStamp, kStamp + 4, kMark, kSize - 1})
    {
        Image image;
        image.bytes[at] ^= 0x10;
        TEST_ASSERT_TRUE(image.judged() == Verdict::Broken);
    }
}

void test_what_is_not_an_image_says_so()
{
    Image image;
    image.bytes[0] = 0x1F; // gzip
    TEST_ASSERT_TRUE(image.judged() == Verdict::NotFirmware);
    image.size = 0;
    TEST_ASSERT_TRUE(image.judged() == Verdict::NotFirmware);
}

void test_another_devices_firmware_is_foreign()
{
    Image image;
    image.bytes[kMark] = 's';
    image.stamp(kSize, 0xAF2234F5);
    TEST_ASSERT_TRUE(image.judged() == Verdict::Foreign);
}

// Letters of the mark just before it must not hide it.
void test_the_mark_is_found_after_a_false_start()
{
    Image image;
    memcpy(image.bytes + kMark - 4, "SmarSmartLamp v2", 16);
    image.stamp(kSize, 0xF77B2B37);
    TEST_ASSERT_TRUE(image.judged() == Verdict::Good);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_whole_image_is_good_in_pieces_of_any_size);
    RUN_TEST(test_the_flash_mode_may_have_been_set_by_the_lamp);
    RUN_TEST(test_an_image_cut_short_is_broken);
    RUN_TEST(test_any_changed_byte_is_broken);
    RUN_TEST(test_what_is_not_an_image_says_so);
    RUN_TEST(test_another_devices_firmware_is_foreign);
    RUN_TEST(test_the_mark_is_found_after_a_false_start);
    return UNITY_END();
}
