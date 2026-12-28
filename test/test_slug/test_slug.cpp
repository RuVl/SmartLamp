// Host tests for the lamp's address (core/Slug.h): what a name typed by the
// owner becomes in topics, in the network name and in the host name.

#include <unity.h>

#include <string.h>

#include "core/Slug.h"

using namespace core;

namespace {
    void expect(const char* address, const char* name) {
        char out[kAddressMax + 1];
        const size_t n = slug(out, sizeof(out), name);
        TEST_ASSERT_EQUAL_STRING(address, out);
        TEST_ASSERT_EQUAL(strlen(address), n);
    }

    void test_a_good_name_is_its_own_address() {
        expect("lamp-a4f2", "lamp-a4f2");
        expect("Bedroom_2", "Bedroom_2");
        expect("-odd-", "-odd-"); // worked before, so it stays
        expect("abcdefghijklmnopqrstuvwxyz012345", "abcdefghijklmnopqrstuvwxyz012345"); // 32
    }

    void test_russian_is_transliterated() {
        expect("Lampa-Mashi", "Лампа Маши");
        expect("Schuka-i-ezh", "Щука и ёж");
        expect("Ezh", "Ёж");
        expect("podezd", "подъезд");
        expect("Zhenya", "Женя");
    }

    void test_the_rest_separates() {
        expect("a-b-c", "  a / b +#c!  ");
        expect("Lampa-2", "Лампа №2");
        expect("lamp", "lamp \xF0\x9F\x92\xA1"); // an emoji
        expect("x-y", "x\xD0\xD0y");               // broken UTF-8
        expect("x", "x\xD0");
    }

    void test_nothing_left() {
        expect("", "");
        expect("", "★ ★");
        expect("", "ь");
        expect("", nullptr);
    }

    void test_length() {
        // Cut between letters: "щ" is three and does not fit whole.
        expect("aaaaaaaaaaaaaaaaaaaaaaa", "ааааааааааааааааааааааащ");
        expect("abcdefghijklmnopqrstuvwx", "abcdefghijklmnopqrstuvwxyz0123456"); // 33
        // No '-' left hanging where the next letter did not fit.
        expect("aaaaaaaaaaaaaaaaaaaaaaa", "ааааааааааааааааааааааа б");
        char out[5];
        TEST_ASSERT_EQUAL(4, slug(out, sizeof(out), "lamp-1"));
        TEST_ASSERT_EQUAL_STRING("lamp", out);
        TEST_ASSERT_EQUAL(0, slug(out, 0, "lamp"));
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_a_good_name_is_its_own_address);
    RUN_TEST(test_russian_is_transliterated);
    RUN_TEST(test_the_rest_separates);
    RUN_TEST(test_nothing_left);
    RUN_TEST(test_length);
    return UNITY_END();
}
