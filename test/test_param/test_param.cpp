// Host tests for Param kinds: the range each kind derives from its declaration
// and the clamping every write goes through.

#include <unity.h>

#include <string>

#include "core/Effect.h"

using namespace core;

namespace {
    struct Probe final : Effect {
        Param slider{*this, FSTR("s"), FSTR("S"), 1, 100, 40};
        Param hue{*this, FSTR("h"), FSTR("H"), Hue{300}};   // out-of-range default is clamped
        Param sw{*this, FSTR("w"), FSTR("W"), Switch{true}};
        Param sel{*this, FSTR("e"), FSTR("E"), Select{FSTR("A;B;C"), 1}};
        PARAM(o, "O", Select{FSTR("Only")}); // the macro: the member name is the key
        PARAM(color, "Цвет", Color{0xFF8000});
        PARAM(size, "Размер", Range{1, 8, 2, 5});
        PARAM(boom, "Бум", Button{});
        PARAM(steer, "Руль", Joystick{Joystick::Spring});
        PARAM(tilt, "Наклон", Joystick{Joystick::Hold, 30, -50});
        PARAM(text, "Текст", Text{});

        void render(Frame&, uint16_t) override {}
    };

    Probe probe;

    void test_kinds_and_ranges() {
        TEST_ASSERT_EQUAL(int(Param::Kind::Slider), int(probe.slider.kind()));
        TEST_ASSERT_EQUAL_INT16(1, probe.slider.min());
        TEST_ASSERT_EQUAL_INT16(100, probe.slider.max());

        TEST_ASSERT_EQUAL(int(Param::Kind::Hue), int(probe.hue.kind()));
        TEST_ASSERT_EQUAL_INT16(0, probe.hue.min());
        TEST_ASSERT_EQUAL_INT16(255, probe.hue.max());
        TEST_ASSERT_EQUAL_INT16(255, probe.hue.def());

        TEST_ASSERT_EQUAL(int(Param::Kind::Switch), int(probe.sw.kind()));
        TEST_ASSERT_EQUAL_INT16(1, probe.sw.max());
        TEST_ASSERT_TRUE(probe.sw.on());

        TEST_ASSERT_EQUAL(int(Param::Kind::Select), int(probe.sel.kind()));
        TEST_ASSERT_EQUAL_INT16(2, probe.sel.max());
        TEST_ASSERT_EQUAL_INT16(1, probe.sel.def());
        TEST_ASSERT_EQUAL_STRING("A;B;C", probe.sel.options().ptr());
        TEST_ASSERT_EQUAL_INT16(0, probe.o.max());
    }

    void test_set_clamps_per_kind() {
        TEST_ASSERT_FALSE(probe.sw.set(7)); // clamps to 1, which it already is
        TEST_ASSERT_EQUAL_INT16(1, probe.sw.get());
        TEST_ASSERT_TRUE(probe.sw.set(-3));
        TEST_ASSERT_FALSE(probe.sw.on());

        TEST_ASSERT_TRUE(probe.sel.set(9));
        TEST_ASSERT_EQUAL_INT16(2, probe.sel.get());
        TEST_ASSERT_FALSE(probe.sel.set(2)); // unchanged reports false

        TEST_ASSERT_TRUE(probe.hue.set(-1));
        TEST_ASSERT_EQUAL_INT16(0, probe.hue.get());
    }

    // Declaration order is what the panel and the JSON state rely on.
    void test_declaration_order() {
        Param* p = probe.params();
        TEST_ASSERT_EQUAL_STRING("s", p->key().ptr());
        p = p->next();
        TEST_ASSERT_EQUAL_STRING("h", p->key().ptr());
        p = p->next()->next()->next();
        TEST_ASSERT_EQUAL_STRING("o", p->key().ptr());
        p = p->next();
        TEST_ASSERT_EQUAL_STRING("color", p->key().ptr());
    }

    // A Param costs the arena 28 bytes on the board (Effect.cpp asserts it
    // there); the composite kinds' fields live in padding. The host has
    // 8-byte pointers, so the same layout is 48.
    void test_param_size() {
        TEST_ASSERT_EQUAL(sizeof(void*) == 8 ? 48 : 28, sizeof(Param));
    }

    void test_color_is_rgb565() {
        TEST_ASSERT_EQUAL(int(Param::Kind::Color), int(probe.color.kind()));
        TEST_ASSERT_EQUAL_HEX16(0xFC00, uint16_t(probe.color.get()));
        TEST_ASSERT_EQUAL_INT32(0xFC00, probe.color.wire()); // unsigned in the state
        const CRGB c = probe.color.rgb();
        TEST_ASSERT_EQUAL_UINT8(255, c.r);
        TEST_ASSERT_EQUAL_UINT8(130, c.g); // 0x80 -> 6 bits 0x20 -> 0x82
        TEST_ASSERT_EQUAL_UINT8(0, c.b);
        // Full scale survives the round trip, so white is white.
        TEST_ASSERT_EQUAL_HEX32(0xFFFFFF, fromRgb565(toRgb565(0xFFFFFF)));
        TEST_ASSERT_EQUAL_HEX32(0x000000, fromRgb565(toRgb565(0x000000)));
        // No clamping: every 16-bit word is a colour.
        TEST_ASSERT_TRUE(probe.color.set(int16_t(0xFFFF)));
        TEST_ASSERT_EQUAL_HEX16(0xFFFF, uint16_t(probe.color.get()));

        int16_t v = 0;
        TEST_ASSERT_TRUE(probe.color.parse("#00ff00", v));
        TEST_ASSERT_EQUAL_HEX16(0x07E0, uint16_t(v));
        TEST_ASSERT_TRUE(probe.color.parse("64512", v)); // the packed word, as the state shows it
        TEST_ASSERT_EQUAL_HEX16(0xFC00, uint16_t(v));
        TEST_ASSERT_FALSE(probe.color.parse("#12345", v));
        TEST_ASSERT_FALSE(probe.color.parse("#12345g", v));
        probe.color.set(probe.color.def());
    }

    void test_range_packs_two_handles() {
        TEST_ASSERT_EQUAL(int(Param::Kind::Range), int(probe.size.kind()));
        TEST_ASSERT_EQUAL_INT16(1, probe.size.min());
        TEST_ASSERT_EQUAL_INT16(8, probe.size.max());
        TEST_ASSERT_EQUAL_UINT8(2, probe.size.lo());
        TEST_ASSERT_EQUAL_UINT8(5, probe.size.hi());

        // Each half clamps into the bounds, and the pair is kept in order.
        probe.size.set(packRange(0, 200));
        TEST_ASSERT_EQUAL_UINT8(1, probe.size.lo());
        TEST_ASSERT_EQUAL_UINT8(8, probe.size.hi());
        probe.size.set(packRange(7, 3));
        TEST_ASSERT_EQUAL_UINT8(3, probe.size.lo());
        TEST_ASSERT_EQUAL_UINT8(7, probe.size.hi());

        int16_t v = 0;
        TEST_ASSERT_TRUE(probe.size.parse("2..6", v));
        TEST_ASSERT_EQUAL_INT16(packRange(2, 6), v);
        TEST_ASSERT_TRUE(probe.size.parse(" 4 .. 4", v));
        TEST_ASSERT_EQUAL_INT16(packRange(4, 4), v);
        TEST_ASSERT_FALSE(probe.size.parse("2..", v));
        TEST_ASSERT_FALSE(probe.size.parse("2..300", v));
        probe.size.set(probe.size.def());
    }

    // The effect sees every press exactly once, even two between frames, and
    // never one that happened before it existed.
    void test_button_presses_are_counted() {
        TEST_ASSERT_FALSE(probe.boom.persisted());
        TEST_ASSERT_FALSE(probe.boom.pressed());

        probe.boom.set(0); // any value is a press
        TEST_ASSERT_TRUE(probe.boom.pressed());
        TEST_ASSERT_FALSE(probe.boom.pressed());

        probe.boom.set(1);
        probe.boom.set(1);
        TEST_ASSERT_TRUE(probe.boom.pressed());
        TEST_ASSERT_TRUE(probe.boom.pressed());
        TEST_ASSERT_FALSE(probe.boom.pressed());

        // A flood is cut to a few, not replayed for seconds.
        for (int i = 0; i < 100; ++i) probe.boom.set(1);
        int n = 0;
        while (probe.boom.pressed()) ++n;
        TEST_ASSERT_EQUAL(4, n);

        int16_t v = 0;
        TEST_ASSERT_TRUE(probe.boom.parse("", v)); // a command needs no payload
    }

    void test_joystick_axes() {
        TEST_ASSERT_TRUE(probe.steer.spring());
        TEST_ASSERT_FALSE(probe.steer.persisted());
        TEST_ASSERT_EQUAL_INT8(0, probe.steer.x());
        TEST_ASSERT_EQUAL_INT8(0, probe.steer.y());

        TEST_ASSERT_FALSE(probe.tilt.spring());
        TEST_ASSERT_TRUE(probe.tilt.persisted());
        TEST_ASSERT_EQUAL_INT8(30, probe.tilt.x());
        TEST_ASSERT_EQUAL_INT8(-50, probe.tilt.y());

        probe.steer.set(packStick(-128, 127)); // each axis clamps to -100..100
        TEST_ASSERT_EQUAL_INT8(-100, probe.steer.x());
        TEST_ASSERT_EQUAL_INT8(100, probe.steer.y());

        int16_t v = 0;
        TEST_ASSERT_TRUE(probe.tilt.parse("30,-50", v));
        TEST_ASSERT_EQUAL_INT16(packStick(30, -50), v);
        TEST_ASSERT_TRUE(probe.tilt.parse("-500, 7", v)); // clamped while parsing
        TEST_ASSERT_EQUAL_INT16(packStick(-100, 7), v);
        TEST_ASSERT_FALSE(probe.tilt.parse("30;-50", v));
        TEST_ASSERT_TRUE(probe.tilt.parse(std::to_string(uint16_t(packStick(1, 2))).c_str(), v));
        TEST_ASSERT_EQUAL_INT16(packStick(1, 2), v);
        probe.steer.set(0);
    }

    void test_text_has_no_value() {
        TEST_ASSERT_FALSE(probe.text.persisted());
        TEST_ASSERT_FALSE(probe.text.set(5));
        int16_t v = 0;
        TEST_ASSERT_FALSE(probe.text.parse("5", v));
    }

    void test_parse_scalars() {
        int16_t v = 0;
        TEST_ASSERT_TRUE(probe.slider.parse("70", v));
        TEST_ASSERT_EQUAL_INT16(70, v);
        TEST_ASSERT_TRUE(probe.slider.parse("-3", v));
        TEST_ASSERT_EQUAL_INT16(-3, v); // parse reads, set() clamps
        TEST_ASSERT_FALSE(probe.slider.parse("7x", v));
        TEST_ASSERT_FALSE(probe.slider.parse("", v));
        TEST_ASSERT_FALSE(probe.slider.parse("99999", v));
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_kinds_and_ranges);
    RUN_TEST(test_set_clamps_per_kind);
    RUN_TEST(test_declaration_order);
    RUN_TEST(test_param_size);
    RUN_TEST(test_color_is_rgb565);
    RUN_TEST(test_range_packs_two_handles);
    RUN_TEST(test_button_presses_are_counted);
    RUN_TEST(test_joystick_axes);
    RUN_TEST(test_text_has_no_value);
    RUN_TEST(test_parse_scalars);
    return UNITY_END();
}
