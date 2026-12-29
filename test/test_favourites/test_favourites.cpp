// Host tests for the favourites and the carousel (core/Favourites.h), on the
// real catalogue: the native build links every effect.

#include <unity.h>

#include "core/Favourites.h"

using namespace core;

void setUp() {}
void tearDown() {}

namespace
{
    // An effect that was on the lamp once: no such id in the registry.
    constexpr uint32_t kGone = fnv1a("Удалённый эффект");

    const EffectInfo* at(uint16_t i) { return Registry::at(i); }
}

void test_an_empty_list_offers_nothing()
{
    const Favourites f;
    TEST_ASSERT_EQUAL(0, f.present());
    TEST_ASSERT_TRUE(f.hasRoom());
    TEST_ASSERT_FALSE(f.has(0)); // a free place is not an effect
    TEST_ASSERT_NULL(f.next(at(0)));
    TEST_ASSERT_NULL(f.next(nullptr));
    TEST_ASSERT_NULL(f.shuffled(at(0), 7));
}

void test_next_follows_the_catalogue_and_wraps()
{
    Favourites f;
    TEST_ASSERT_TRUE(f.set(at(9)->id(), true)); // the order of marking does not matter
    TEST_ASSERT_TRUE(f.set(at(2)->id(), true));
    TEST_ASSERT_TRUE(f.set(at(5)->id(), true));
    TEST_ASSERT_EQUAL_PTR(at(5), f.next(at(2)));
    TEST_ASSERT_EQUAL_PTR(at(9), f.next(at(5)));
    TEST_ASSERT_EQUAL_PTR(at(2), f.next(at(9)));
    TEST_ASSERT_EQUAL_PTR(at(5), f.next(at(3))); // from an unmarked one
    TEST_ASSERT_EQUAL_PTR(at(2), f.next(nullptr));
}

void test_a_single_favourite()
{
    Favourites f;
    f.set(at(4)->id(), true);
    TEST_ASSERT_NULL(f.next(at(4)));
    TEST_ASSERT_NULL(f.shuffled(at(4), 1));
    TEST_ASSERT_EQUAL_PTR(at(4), f.next(at(1)));
    TEST_ASSERT_EQUAL_PTR(at(4), f.shuffled(at(1), 1));
}

void test_marking_twice_and_unmarking()
{
    Favourites f;
    const uint32_t id = at(3)->id();
    TEST_ASSERT_TRUE(f.set(id, true));
    TEST_ASSERT_TRUE(f.set(id, true));
    TEST_ASSERT_EQUAL(1, f.present());
    TEST_ASSERT_TRUE(f.set(id, false));
    TEST_ASSERT_TRUE(f.set(id, false));
    TEST_ASSERT_FALSE(f.has(id));
    TEST_ASSERT_EQUAL(0, f.present());
}

void test_a_removed_effect_is_skipped_and_remembered()
{
    Favourites f;
    f.set(at(1)->id(), true);
    f.set(kGone, true);
    f.set(at(6)->id(), true);
    TEST_ASSERT_EQUAL(2, f.present());
    TEST_ASSERT_EQUAL_PTR(at(6), f.next(at(1)));
    TEST_ASSERT_EQUAL_PTR(at(1), f.next(at(6)));
    for (uint32_t r = 0; r < 20; ++r) TEST_ASSERT_EQUAL_PTR(at(6), f.shuffled(at(1), r));
    TEST_ASSERT_TRUE(f.has(kGone));
}

void test_a_full_list()
{
    Favourites f;
    for (uint8_t i = 0; i < Favourites::kMax; ++i) TEST_ASSERT_TRUE(f.set(at(i)->id(), true));
    TEST_ASSERT_FALSE(f.hasRoom());
    TEST_ASSERT_FALSE(f.set(at(Favourites::kMax)->id(), true));
    TEST_ASSERT_EQUAL(Favourites::kMax, f.present());
    TEST_ASSERT_TRUE(f.set(at(3)->id(), true)); // already in
    TEST_ASSERT_TRUE(f.set(at(3)->id(), false));
    TEST_ASSERT_TRUE(f.set(at(Favourites::kMax)->id(), true));
}

void test_a_full_list_gives_up_a_removed_effect()
{
    Favourites f;
    f.set(kGone, true);
    for (uint8_t i = 1; i < Favourites::kMax; ++i) f.set(at(i)->id(), true);
    TEST_ASSERT_TRUE(f.has(kGone));
    TEST_ASSERT_TRUE(f.hasRoom());
    TEST_ASSERT_TRUE(f.set(at(0)->id(), true));
    TEST_ASSERT_FALSE(f.has(kGone));
    TEST_ASSERT_FALSE(f.hasRoom());
}

void test_shuffled_reaches_everything_but_the_current()
{
    Favourites f;
    for (uint8_t i = 0; i < 6; ++i) f.set(at(uint16_t(i * 3))->id(), true);
    uint8_t seen[18] = {};
    for (uint32_t r = 0; r < 60; ++r)
    {
        const EffectInfo* e = f.shuffled(at(6), r);
        TEST_ASSERT_NOT_NULL(e);
        TEST_ASSERT_TRUE(e != at(6));
        TEST_ASSERT_TRUE(f.has(e->id()));
        for (uint16_t i = 0; i < 18; ++i) seen[i] += e == at(i);
    }
    for (uint16_t i = 0; i < 18; ++i) TEST_ASSERT_EQUAL(i % 3 == 0 && i != 6 ? 12 : 0, seen[i]);
}

void test_the_carousel_counts_only_while_it_runs()
{
    constexpr uint32_t kMinute = 60000;
    Carousel c;
    const uint32_t start = UINT32_MAX - kMinute; // over the wrap of millis()
    TEST_ASSERT_FALSE(c.due(start, 5, false));
    TEST_ASSERT_FALSE(c.due(start + 5 * kMinute - 1, 5, true));
    TEST_ASSERT_TRUE(c.due(start + 5 * kMinute, 5, true));
    TEST_ASSERT_FALSE(c.due(start + 5 * kMinute + 1, 5, true));
    // Held back in the middle: the whole time again.
    TEST_ASSERT_FALSE(c.due(start + 9 * kMinute, 5, false));
    TEST_ASSERT_FALSE(c.due(start + 13 * kMinute, 5, true));
    TEST_ASSERT_TRUE(c.due(start + 14 * kMinute, 5, true));
    // Off.
    TEST_ASSERT_FALSE(c.due(start + 100 * kMinute, 0, true));
    TEST_ASSERT_FALSE(c.due(start + 104 * kMinute, 5, true));
}

void test_minutes_are_brought_to_a_choice()
{
    TEST_ASSERT_EQUAL(0, Carousel::allowed(-3));
    TEST_ASSERT_EQUAL(0, Carousel::allowed(0));
    TEST_ASSERT_EQUAL(5, Carousel::allowed(1));
    TEST_ASSERT_EQUAL(15, Carousel::allowed(15));
    TEST_ASSERT_EQUAL(30, Carousel::allowed(16));
    TEST_ASSERT_EQUAL(60, Carousel::allowed(100000));
}

int main(int, char**)
{
    UNITY_BEGIN();
    RUN_TEST(test_an_empty_list_offers_nothing);
    RUN_TEST(test_next_follows_the_catalogue_and_wraps);
    RUN_TEST(test_a_single_favourite);
    RUN_TEST(test_marking_twice_and_unmarking);
    RUN_TEST(test_a_removed_effect_is_skipped_and_remembered);
    RUN_TEST(test_a_full_list);
    RUN_TEST(test_a_full_list_gives_up_a_removed_effect);
    RUN_TEST(test_shuffled_reaches_everything_but_the_current);
    RUN_TEST(test_the_carousel_counts_only_while_it_runs);
    RUN_TEST(test_minutes_are_brought_to_a_choice);
    return UNITY_END();
}
