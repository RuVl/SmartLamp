#pragma once
// A tunable knob of an effect.
//
// One declaration produces five things: the widget in the web panel, the key
// in the settings database, the MQTT topic, the entry in the JSON state and
// the default value. Nothing about a parameter is written twice.
//
// Values are plain 16-bit integers held in an atomic. The render task reads
// them without locking; the network and UI tasks write them. A single 16-bit
// store is atomic on both targets, so a snapshot is never half-updated.
//
// The kind decides the widget and how the 16 bits are read. The key, the MQTT
// topic and the JSON field are the same integer for every kind: a Switch is
// 0/1, a Select the index of the chosen option, and the composite kinds pack
// two halves into the one word - a Color is RGB565, a Range is hi:lo, a
// Joystick is x:y. One word means the database, the atomic snapshot and the
// MQTT command stay exactly what they were for a slider; the accessors below
// unpack it for the effect.
//
// Two kinds are not values at all. A Button is a press counter that the
// effect polls; a Text marks that the effect shows the lamp's text slot
// (core/Env.h), which belongs to the lamp, not to the effect. Neither is
// persisted nor reported in the state.
//
// Key, label and options are flash strings (core/Flash.h): an effect declares
// its parameters with PARAM(), which puts them there.

#include <stdint.h>

#include <atomic>

#include <FastLED.h>

#include "Flash.h"

namespace core
{
    class Effect;

    // Declaration tags. `PARAM(x, "Label", core::Hue{20});` reads as what it
    // is, without a Kind argument that could disagree with the range.
    struct Hue { int16_t def; };           // 0..255 on the colour wheel
    struct Switch { bool def; };           // 0 or 1
    struct Select                          // index into ";"-separated options
    {
        Flash options;                     // FSTR("Вертикально;Горизонтально")
        int16_t def = 0;
    };
    struct Color { uint32_t def; };        // 0xRRGGBB; held as RGB565
    struct Range                           // two handles, min <= lo <= hi <= max <= 255
    {
        uint8_t min;
        uint8_t max;
        uint8_t lo;
        uint8_t hi;
    };
    struct Button {};                      // a press, polled with pressed()
    struct Joystick                        // x, y in -100..100, +y is up
    {
        // Spring: back to the centre on release, momentary like a button -
        // steering, a push. Hold: stays where it was left, persisted - a tilt,
        // a wind direction.
        enum Mode : uint8_t { Spring, Hold };
        Mode mode = Spring;
        int8_t x = 0;                      // default, Hold only
        int8_t y = 0;
    };
    struct Text {};                        // the effect shows the lamp's text

    // RGB565 <-> 0xRRGGBB. The strip has 8 bits per channel but the eye does
    // not tell 5-6 bits of a picked colour from 8 on a diffused LED, and 16
    // bits keep Color in the same atomic word as every other kind.
    constexpr uint16_t toRgb565(uint32_t rgb)
    {
        return uint16_t(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));
    }

    // Expands with the high bits repeated, so 0x1F is 255, not 248: white stays white.
    constexpr uint32_t fromRgb565(uint16_t c)
    {
        const uint32_t r = (c >> 11) & 0x1F;
        const uint32_t g = (c >> 5) & 0x3F;
        const uint32_t b = c & 0x1F;
        return (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
    }

    // The packed words of Range and Joystick, for whoever builds a value from
    // two halves: the panel, the tests.
    constexpr int16_t packRange(uint8_t lo, uint8_t hi) { return int16_t(uint16_t(hi) << 8 | lo); }
    constexpr int16_t packStick(int8_t x, int8_t y) { return int16_t(uint16_t(uint8_t(x)) << 8 | uint8_t(y)); }

    class Param
    {
    public:
        enum class Kind : uint8_t { Slider, Hue, Switch, Select, Color, Range, Button, Joystick, Text };

        Param(Effect& owner, Flash key, Flash label,
              int16_t min, int16_t max, int16_t def);
        Param(Effect& owner, Flash key, Flash label, core::Hue hue);
        Param(Effect& owner, Flash key, Flash label, core::Switch sw);
        Param(Effect& owner, Flash key, Flash label, core::Select sel);
        Param(Effect& owner, Flash key, Flash label, core::Color color);
        Param(Effect& owner, Flash key, Flash label, core::Range range);
        Param(Effect& owner, Flash key, Flash label, core::Button button);
        Param(Effect& owner, Flash key, Flash label, core::Joystick stick);
        Param(Effect& owner, Flash key, Flash label, core::Text text);

        // Reads as a number: `if (hue > 128)`, `f.fade(speed)`. The implicit
        // conversion is deliberate and is what makes effect code read like the
        // arithmetic it is; see docs/writing-effects.md. A Param is a value with
        // no ownership, so the usual danger of implicit conversion does not apply.
        // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions)
        [[nodiscard]] operator int16_t() const { return value_.load(std::memory_order_relaxed); }

        // Explicit spelling, for where the conversion would be ambiguous.
        [[nodiscard]] int16_t get() const { return value_.load(std::memory_order_relaxed); }

        // Normalises per kind: clamps a scalar into [min, max], each half of a
        // Range into the bounds (and in order), each axis of a Joystick into
        // -100..100; a Color is taken as it is. A Button counts a press,
        // whatever the value. Returns true when the value actually changed.
        // Not const, although the compiler would allow it: std::atomic::store is
        // const-qualified, but changing a parameter's value is not a const
        // operation on the parameter in any sense a reader would recognise.
        // NOLINTNEXTLINE(readability-make-member-function-const)
        bool set(int16_t v);

        // A value as text, the way MQTT, the simulator and the preview send it:
        // an integer for every kind (the packed word, as the JSON state shows
        // it), or the readable form - "#ff8000" for a Color, "20..80" for a
        // Range, "30,-50" for a Joystick. Anything goes for a Button (it is a
        // press); a Text has no value and fails. No allocation, no Arduino.
        bool parse(const char* text, int16_t& out) const;

        [[nodiscard]] Flash key() const { return key_; }
        [[nodiscard]] Flash label() const { return label_; }
        [[nodiscard]] int16_t min() const { return min_; }
        [[nodiscard]] int16_t max() const { return max_; }
        [[nodiscard]] int16_t def() const { return def_; }
        [[nodiscard]] Kind kind() const { return kind_; }

        // In the database and the JSON state. A Button, a Text and a spring
        // Joystick are momentary: nothing to restore after a reboot, nothing
        // to report.
        [[nodiscard]] bool persisted() const;

        // The value as the JSON state and the database show it: the packed
        // kinds unsigned (a colour is not a negative number), the rest as is.
        [[nodiscard]] int32_t wire() const;

        // ";"-separated option labels for Kind::Select, empty otherwise.
        [[nodiscard]] Flash options() const { return options_; }

        // Reads a Switch as a bool. Same as `x != 0`, spelled for the reader.
        [[nodiscard]] bool on() const { return get() != 0; }

        // --- Color ---
        [[nodiscard]] CRGB rgb() const
        {
            const uint32_t c = fromRgb565(uint16_t(get()));
            return CRGB(uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c));
        }

        // --- Range: lo() <= hi() within one value. Each call is its own read,
        // so a write landing between the two can pair an old lo with a new
        // hi for one frame; code that divides by hi - lo should not trust it ---
        [[nodiscard]] uint8_t lo() const { return uint8_t(uint16_t(get()) & 0xFF); }
        [[nodiscard]] uint8_t hi() const { return uint8_t(uint16_t(get()) >> 8); }

        // --- Joystick, -100..100; +x right, +y up ---
        [[nodiscard]] int8_t x() const { return int8_t(uint16_t(get()) >> 8); }
        [[nodiscard]] int8_t y() const { return int8_t(uint16_t(get()) & 0xFF); }
        [[nodiscard]] bool spring() const { return spring_; }

        // --- Button ---
        // True once per press, called from render(). Presses arriving between
        // two frames are handed out one per call, not merged, so two quick
        // taps are two bursts; a backlog beyond a few is dropped rather than
        // replayed for seconds.
        bool pressed();

        // --- Text: the lamp's text slot, see core/Env.h ---
        // UTF-8, NUL-terminated, at most kTextMax bytes; never null.
        [[nodiscard]] const char* str() const;

        // True once after the owner edited the text: re-measure, restart the
        // scroll. Read the text in begin() for the first layout.
        bool changed();

        [[nodiscard]] Param* next() const { return next_; }

    private:
        Param(Effect& owner, Flash key, Flash label, Kind kind,
              int16_t min, int16_t max, int16_t def, Flash options);

        // What set() stores for v: clamped, ordered, as the kind requires.
        [[nodiscard]] int16_t normalise(int16_t v) const;

        Flash key_;
        Flash label_;
        Flash options_;
        int16_t min_;
        int16_t max_;
        int16_t def_;
        std::atomic<int16_t> value_;
        Kind kind_;
        bool spring_ = false;
        // What the effect has consumed: presses for a Button, the text
        // version for a Text. Render side only. Fits the padding after kind_,
        // so a Param stays 28 bytes on the board.
        uint16_t seen_ = 0;
        Param* next_ = nullptr;

        friend class Effect;
    };
}

// Declares a parameter inside an effect: the member name is the key.
//
//     PARAM(speed, "Скорость", 1, 100, 40);                       // slider
//     PARAM(hue,   "Оттенок",  core::Hue{20});                    // colour wheel
//     PARAM(trace, "Шлейф",    core::Switch{true});               // switch
//     PARAM(dir,   "Направление", core::Select{FSTR("A;B"), 0});  // option index
//     PARAM(color, "Цвет",     core::Color{0xFF8000});            // RGB picker
//     PARAM(size,  "Размер",   core::Range{1, 8, 2, 5});          // two handles
//     PARAM(boom,  "Запустить", core::Button{});                  // press
//     PARAM(wind,  "Ветер",    core::Joystick{core::Joystick::Hold});
//     PARAM(text,  "Текст",    core::Text{});                     // lamp's text
//
// The key and the label go to flash; so must Select options, hence FSTR there.
#define PARAM(name, label, ...) \
    ::core::Param name { *this, FSTR(#name), FSTR(label), __VA_ARGS__ }
