// Smoke test for every registered effect: build it in an arena of the real
// size, run it for a few seconds of simulated time at odd frame intervals, and
// check that it never writes outside the pixel buffer. This is what catches an
// off-by-one in a particle effect before it corrupts the lamp's heap.

#include <unity.h>

#include <FastLED.h>

#include <string.h>

#include "core/Frame.h"
#include "core/Matrix.h"
#include "app/Start.h"
#include "core/Registry.h"
#include "modules/Guard.h"

using namespace core;

namespace {
    constexpr uint16_t kCount = MATRIX_WIDTH * MATRIX_HEIGHT;
    constexpr uint16_t kGuard = 16; // pixels of canary on each side of the buffer

    struct Canvas {
        CRGB pixels[kGuard + kCount + kGuard];
        uint16_t map[kCount];
        Geometry geometry{MATRIX_WIDTH, MATRIX_HEIGHT, MatrixType::Serpentine,
                          Corner::BottomLeft, Direction::Right};

        Canvas() {
            buildIndexMap(map, geometry);
            fill_solid(pixels, kGuard + kCount + kGuard, CRGB(1, 2, 3)); // canary value
        }

        Frame frame() { return Frame(pixels + kGuard, map, geometry); }

        bool guardsIntact() const {
            for (uint16_t i = 0; i < kGuard; ++i) {
                if (pixels[i] != CRGB(1, 2, 3)) return false;
                if (pixels[kGuard + kCount + i] != CRGB(1, 2, 3)) return false;
            }
            return true;
        }
    };

    alignas(8) uint8_t arena[EFFECT_ARENA_SIZE];

    void runEffect(const EffectInfo* info) {
        Canvas canvas;
        Frame f = canvas.frame();
        f.clear();

        Effect* e = info->construct(arena);
        e->begin(f);

        // Uneven frame intervals, including a stall, over ~5 s of lamp time.
        const uint16_t dts[] = {16, 17, 16, 33, 5, 16, 200, 16, 1000, 16};
        for (int i = 0; i < 300; ++i) e->render(f, dts[i % 10]);

        // Every param at its extremes must be survivable too.
        for (Param* p = e->params(); p != nullptr; p = p->next()) {
            p->set(p->max());
            for (int i = 0; i < 30; ++i) e->render(f, 16);
            p->set(p->min());
            for (int i = 0; i < 30; ++i) e->render(f, 16);
            // min/max of a packed kind is one half; the corners are the other extremes.
            if (p->kind() == Param::Kind::Joystick) {
                for (const int8_t x : {int8_t(-100), int8_t(100)}) {
                    p->set(packStick(x, x));
                    for (int i = 0; i < 30; ++i) e->render(f, 16);
                    p->set(packStick(x, int8_t(-x)));
                    for (int i = 0; i < 30; ++i) e->render(f, 16);
                }
            }
            if (p->kind() == Param::Kind::Range) {
                p->set(packRange(uint8_t(p->min()), uint8_t(p->max())));
                for (int i = 0; i < 30; ++i) e->render(f, 16);
            }
            p->set(p->def());
        }
        e->~Effect();

        TEST_ASSERT_TRUE_MESSAGE(canvas.guardsIntact(), info->name().ptr());
    }

    void test_every_effect_stays_in_bounds() {
        uint16_t n = 0;
        for (const EffectInfo* e = Registry::head(); e != nullptr; e = e->next(), ++n) runEffect(e);
        runEffect(Registry::service(fnv1a("Тест")));
        TEST_ASSERT_GREATER_THAN_UINT16(1, n);
    }

    void test_registry_has_expected_effects() {
        TEST_ASSERT_NOT_NULL(Registry::find("Огонь"));
        TEST_ASSERT_NOT_NULL(Registry::find("Шум 3D"));
        TEST_ASSERT_NULL(Registry::find("Нет такого"));
    }

    // The lamp persists an effect by id: two effects with one id would make a
    // saved choice come back as the wrong one.
    void test_ids_are_name_hashes_and_unique() {
        for (const EffectInfo* a = Registry::head(); a != nullptr; a = a->next()) {
            TEST_ASSERT_EQUAL_HEX32(fnv1a(a->name().ptr()), a->id());
            TEST_ASSERT_EQUAL_PTR(a, Registry::byId(a->id()));
            for (const EffectInfo* b = a->next(); b != nullptr; b = b->next())
                TEST_ASSERT_NOT_EQUAL_MESSAGE(a->id(), b->id(), b->name().ptr());
        }
        TEST_ASSERT_NULL(Registry::byId(0));
    }

    // Link order must not leak into the UI: the list is by category, then name.
    void test_catalogue_is_sorted_by_category_then_name() {
        const EffectInfo* prev = nullptr;
        for (const EffectInfo* e = Registry::head(); e != nullptr; prev = e, e = e->next()) {
            TEST_ASSERT_LESS_THAN(kCategoryCount, uint8_t(e->category()));
            if (prev == nullptr) continue;
            TEST_ASSERT_TRUE(prev->category() <= e->category());
            if (prev->category() == e->category())
                TEST_ASSERT_TRUE_MESSAGE(prev->name().compare(e->name()) < 0, e->name().ptr());
        }
    }

    void test_category_navigation() {
        uint16_t total = 0;
        for (uint8_t i = 0; i < kCategoryCount; ++i) {
            const Category c = Category(i);
            const uint16_t n = Registry::count(c);
            total = uint16_t(total + n);
            for (uint16_t k = 0; k < n; ++k) {
                const EffectInfo* e = Registry::at(c, k);
                TEST_ASSERT_NOT_NULL(e);
                TEST_ASSERT_EQUAL(int(c), int(e->category()));
                TEST_ASSERT_EQUAL_UINT16(k, Registry::indexInCategory(e));
            }
            TEST_ASSERT_NULL(Registry::at(c, n));
            if (n != 0) TEST_ASSERT_EQUAL_PTR(Registry::at(c, 0), Registry::first(c));

            Category back{};
            TEST_ASSERT_TRUE(Registry::categoryByName(categoryName(c).ptr(), back));
            TEST_ASSERT_EQUAL(int(c), int(back));
        }
        TEST_ASSERT_EQUAL_UINT16(Registry::count(), total);
        // Every effect fitted into the fixed registry table.
        TEST_ASSERT_FALSE(Registry::overflowed());

        Category none{};
        TEST_ASSERT_FALSE(Registry::categoryByName("Нет такой", none));
        TEST_ASSERT_EQUAL(int(Category::Flame), int(Registry::find("Огонь")->category()));
    }

    void test_next_and_prev_wrap() {
        const EffectInfo* head = Registry::head();
        const EffectInfo* tail = Registry::at(uint16_t(Registry::count() - 1));
        TEST_ASSERT_EQUAL_PTR(head, Registry::next(tail));
        TEST_ASSERT_EQUAL_PTR(tail, Registry::prev(head));
        TEST_ASSERT_EQUAL_PTR(head->next(), Registry::next(head));
        TEST_ASSERT_EQUAL_PTR(head, Registry::prev(head->next()));
    }

    // The matrix check belongs to the lamp, not to the catalogue: whatever
    // the panel, MQTT or the pad ask the registry for, it must not come up.
    void test_the_matrix_check_is_not_offered() {
        const uint32_t id = fnv1a("Тест");
        const EffectInfo* test = Registry::service(id);
        TEST_ASSERT_NOT_NULL(test);
        TEST_ASSERT_EQUAL(int(Category::System), int(test->category()));

        TEST_ASSERT_NULL(Registry::find("Тест"));
        TEST_ASSERT_NULL(Registry::byId(id));
        TEST_ASSERT_EQUAL_UINT16(0, Registry::count(Category::System));
        TEST_ASSERT_NULL(Registry::first(Category::System));
        for (const EffectInfo* e = Registry::head(); e != nullptr; e = e->next()) TEST_ASSERT_TRUE(e != test);
        const EffectInfo* e = Registry::head();
        for (uint16_t i = 0; i < Registry::count(); ++i) {
            TEST_ASSERT_TRUE(e != test);
            e = Registry::next(e);
        }
        TEST_ASSERT_EQUAL_PTR(Registry::head(), e); // once round, past the end
        // And an ordinary effect is not a service one.
        TEST_ASSERT_NULL(Registry::service(Registry::head()->id()));
    }

    void test_fallback_is_not_a_diagnostic() {
        TEST_ASSERT_NOT_NULL(Registry::fallback());
        TEST_ASSERT_NOT_EQUAL(int(Category::System), int(Registry::fallback()->category()));
    }
}

// The simulator hides the store's effects this way until they are installed.
void test_an_effect_can_leave_and_return()
{
    const uint16_t count = Registry::count();
    const uint32_t id = Registry::head()->id();
    const EffectInfo* second = Registry::at(1);
    const uint32_t secondId = second->id();
    const EffectDesc* desc = Registry::remove(id);
    TEST_ASSERT_NOT_NULL(desc);
    TEST_ASSERT_EQUAL_UINT16(count - 1, Registry::count());
    TEST_ASSERT_NULL(Registry::byId(id));
    TEST_ASSERT_EQUAL_UINT32(secondId, Registry::head()->id());
    TEST_ASSERT_NULL(Registry::remove(id));
    Registry::add(*desc);
    TEST_ASSERT_EQUAL_UINT16(count, Registry::count());
    TEST_ASSERT_EQUAL_UINT32(id, Registry::head()->id());
}

// A built-in effect that kills the lamp at once, saved as the owner's choice.
void test_after_repeated_crashes_the_culprit_is_not_drawn()
{
    using namespace modules;
    TEST_ASSERT_NOT_NULL(Registry::byId(app::kPlainEffect));
    const auto noModules = [](uint32_t) { return false; };
    for (const EffectInfo* culprit = Registry::head(); culprit != nullptr; culprit = culprit->next())
    {
        if (culprit->id() == app::kPlainEffect) continue;
        GuardRecord memory{};
        guardBoot(memory, 0, false, noModules);
        for (uint8_t crashes = 0; crashes < kMaxCrashes; ++crashes)
        {
            const EffectInfo* drawn = app::startingEffect(culprit->id(), false);
            TEST_ASSERT_TRUE(drawn == culprit);
            guardActive(memory, drawn->id());
            const bool plain = guardBoot(memory, 0, true, noModules).kind == GuardAction::SkipAll;
            TEST_ASSERT_EQUAL(crashes + 1 == kMaxCrashes, plain);
        }
        TEST_ASSERT_EQUAL_UINT32(app::kPlainEffect, app::startingEffect(culprit->id(), true)->id());
    }
}

void test_an_unknown_choice_starts_the_fallback()
{
    TEST_ASSERT_TRUE(app::startingEffect(0, false) == Registry::fallback());
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_registry_has_expected_effects);
    RUN_TEST(test_ids_are_name_hashes_and_unique);
    RUN_TEST(test_catalogue_is_sorted_by_category_then_name);
    RUN_TEST(test_category_navigation);
    RUN_TEST(test_next_and_prev_wrap);
    RUN_TEST(test_the_matrix_check_is_not_offered);
    RUN_TEST(test_fallback_is_not_a_diagnostic);
    RUN_TEST(test_an_effect_can_leave_and_return);
    RUN_TEST(test_after_repeated_crashes_the_culprit_is_not_drawn);
    RUN_TEST(test_an_unknown_choice_starts_the_fallback);
    RUN_TEST(test_every_effect_stays_in_bounds);
    return UNITY_END();
}
