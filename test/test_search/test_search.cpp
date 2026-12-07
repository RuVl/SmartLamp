// Finding an effect by part of its name, against the real catalogue.

#include <unity.h>

#include <string.h>

#include "core/Search.h"

using core::EffectInfo;

void setUp() {}
void tearDown() {}

static bool named(const EffectInfo* e, const char* name) { return e != nullptr && e->name().equals(name); }

static void test_contains_ignores_case_and_yo() {
    TEST_ASSERT_TRUE(core::nameContains("Огненный цветок", "огн"));
    TEST_ASSERT_TRUE(core::nameContains("Бенгальский огонь", "ОГОНЬ"));
    TEST_ASSERT_TRUE(core::nameContains("Звёзды", "звезды"));
    TEST_ASSERT_TRUE(core::nameContains("Звезды", "ЗВЁЗДЫ"));
    TEST_ASSERT_TRUE(core::nameContains("Nexus", "nex"));
    TEST_ASSERT_TRUE(core::nameContains("Шум 3D", "  3d "));
    TEST_ASSERT_FALSE(core::nameContains("Огонь", ""));
    TEST_ASSERT_FALSE(core::nameContains("Огонь", "   "));
    TEST_ASSERT_FALSE(core::nameContains("Огонь", "огонь!"));
    // Cut in the middle of «н» by the panel's 20-byte field.
    TEST_ASSERT_TRUE(core::nameContains("Огонь", "Огон\xD0"));
}

static void test_find_walks_all_matches_and_wraps() {
    const EffectInfo* first = core::findEffect("дым", nullptr);
    TEST_ASSERT_NOT_NULL(first);
    // Every match once, then back to the first.
    const EffectInfo* e = first;
    int seen = 0;
    do {
        TEST_ASSERT_TRUE(core::nameContains(reinterpret_cast<const char*>(e->name().ptr()), "дым"));
        e = core::findEffect("дым", e);
        ++seen;
    } while (e != first && seen < 10);
    TEST_ASSERT_EQUAL_PTR(first, e);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(2, seen); // «Дым» and «Дымовые шашки»
}

static void test_find_single_and_none() {
    const EffectInfo* g = core::findEffect("галакт", nullptr);
    TEST_ASSERT_TRUE(named(g, "Галактика"));
    TEST_ASSERT_EQUAL_PTR(g, core::findEffect("галакт", g)); // the only one: itself again
    TEST_ASSERT_NULL(core::findEffect("нетакого", nullptr));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_contains_ignores_case_and_yo);
    RUN_TEST(test_find_walks_all_matches_and_wraps);
    RUN_TEST(test_find_single_and_none);
    return UNITY_END();
}
