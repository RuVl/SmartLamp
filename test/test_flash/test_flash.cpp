// Host tests for flash strings (core/Flash.h). On the host they are plain
// pointers, so what is checked here is the logic every board-side reader goes
// through - and the parameter key, which must not change across firmware.

#include <unity.h>

#include "core/Flash.h"
#include "hal/Storage.h"

using namespace core;

namespace {
    void test_flash_string_helpers() {
        const Flash s = FSTR("Скорость");
        TEST_ASSERT_EQUAL_UINT(16, s.length()); // UTF-8: two bytes per letter
        TEST_ASSERT_TRUE(s.equals("Скорость"));
        TEST_ASSERT_FALSE(s.equals("Скорост"));
        TEST_ASSERT_FALSE(s.equals("Скорость!"));
        TEST_ASSERT_FALSE(Flash().equals("x"));
        TEST_ASSERT_TRUE(FSTR("Огонь").compare(FSTR("Шум 3D")) < 0);
        TEST_ASSERT_TRUE(FSTR("b").compare(FSTR("a")) > 0);
        TEST_ASSERT_EQUAL(0, FSTR("ab").compare(FSTR("ab")));
        TEST_ASSERT_TRUE(FSTR("ab").compare(FSTR("abc")) < 0);
    }

    void test_copy_truncates_and_terminates() {
        char buf[6];
        TEST_ASSERT_EQUAL_UINT(5, FSTR("abcdefgh").copyTo(buf, sizeof(buf)));
        TEST_ASSERT_EQUAL_STRING("abcde", buf);
        TEST_ASSERT_EQUAL_UINT(2, FSTR("ab").copyTo(buf, sizeof(buf)));
        TEST_ASSERT_EQUAL_STRING("ab", buf);
        TEST_ASSERT_EQUAL_UINT(0, Flash().copyTo(buf, sizeof(buf)));
        TEST_ASSERT_EQUAL_STRING("", buf);
    }

    // Parameters saved before effects had ids were keyed by the hash of the
    // joined "<effect>.<param>". The streamed key must be bit-for-bit that.
    void test_param_key_is_unchanged() {
        TEST_ASSERT_EQUAL_HEX32(fnv1a("Огонь.speed"), hal::paramKey(fnv1a("Огонь"), FSTR("speed")));
        TEST_ASSERT_EQUAL_HEX32(fnv1a("Шум 3D.palette"), hal::paramKey(fnv1a("Шум 3D"), FSTR("palette")));
        TEST_ASSERT_EQUAL_HEX32(fnv1a("Тест"), fnv1a(FSTR("Тест")));
        // The standard 32-bit FNV-1a, as tools/stress/lampkeys.py computes it.
        TEST_ASSERT_EQUAL_HEX32(0xE40C292Cu, fnv1a("a"));
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_flash_string_helpers);
    RUN_TEST(test_copy_truncates_and_terminates);
    RUN_TEST(test_param_key_is_unchanged);
    return UNITY_END();
}
