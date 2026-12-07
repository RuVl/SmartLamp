// The carousel's choice of the next effect, against the real catalogue: the
// marked effects in catalogue order, wrapping; the current category when
// nothing is marked; nothing when there is nothing else to show.

#include <unity.h>

#include "core/Carousel.h"
#include "core/Registry.h"

using core::EffectInfo;
using core::Registry;

void setUp() {}
void tearDown() {}

static void test_marked_effects_in_catalogue_order_wrapping() {
    const EffectInfo* a = Registry::at(3);
    const EffectInfo* b = Registry::at(10);
    const EffectInfo* c = Registry::at(uint16_t(Registry::count() - 1));
    auto marked = [&](const EffectInfo* e) { return e == a || e == b || e == c; };
    TEST_ASSERT_EQUAL_PTR(b, core::carouselNext(a, marked));
    TEST_ASSERT_EQUAL_PTR(c, core::carouselNext(b, marked));
    TEST_ASSERT_EQUAL_PTR(a, core::carouselNext(c, marked)); // wraps past the end
    // From an effect the owner picked by hand, outside the set.
    TEST_ASSERT_EQUAL_PTR(b, core::carouselNext(Registry::at(5), marked));
}

static void test_nothing_marked_walks_the_current_category() {
    auto none = [](const EffectInfo*) { return false; };
    const core::Category cat = Registry::at(0)->category();
    const uint16_t n = Registry::count(cat);
    TEST_ASSERT_GREATER_THAN_UINT16(1, n);
    const EffectInfo* e = Registry::first(cat);
    for (uint16_t i = 0; i < n; ++i) {
        e = core::carouselNext(e, none);
        TEST_ASSERT_NOT_NULL(e);
        TEST_ASSERT_EQUAL_UINT8(uint8_t(cat), uint8_t(e->category()));
    }
    TEST_ASSERT_EQUAL_PTR(Registry::first(cat), e); // a full lap
}

static void test_only_the_current_effect_marked_stays() {
    const EffectInfo* only = Registry::at(7);
    auto marked = [&](const EffectInfo* e) { return e == only; };
    TEST_ASSERT_NULL(core::carouselNext(only, marked));
    TEST_ASSERT_EQUAL_PTR(only, core::carouselNext(Registry::at(2), marked));
}

static void test_periods() {
    TEST_ASSERT_EQUAL_UINT32(0, core::carouselPeriodMs(0));
    TEST_ASSERT_EQUAL_UINT32(30000, core::carouselPeriodMs(1));
    TEST_ASSERT_EQUAL_UINT32(3600000, core::carouselPeriodMs(core::kCarouselSteps - 1));
    TEST_ASSERT_EQUAL_UINT32(0, core::carouselPeriodMs(core::kCarouselSteps)); // a stale index is "off"
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_marked_effects_in_catalogue_order_wrapping);
    RUN_TEST(test_nothing_marked_walks_the_current_category);
    RUN_TEST(test_only_the_current_effect_marked_stays);
    RUN_TEST(test_periods);
    return UNITY_END();
}
