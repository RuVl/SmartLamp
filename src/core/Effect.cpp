#include "Effect.h"

#include <algorithm>

#include "Env.h"

namespace core
{
    // Every effect pays this per parameter in the 768-byte arena; the fields
    // of the composite kinds were fitted into padding to keep it.
    static_assert(sizeof(void*) != 4 || sizeof(Param) == 28, "a Param grew on the board");

    namespace
    {
        // "A;B;C" -> 3. An empty string still counts as one (empty) option, so a
        // Select can never have a max below its min.
        int16_t countOptions(Flash options)
        {
            int16_t n = 1;
            for (size_t i = 0;; ++i)
            {
                const uint8_t c = options.at(i);
                if (c == 0) return n;
                if (c == ';') ++n;
            }
        }

        constexpr int8_t kStickMax = 100;
        // Presses a Button keeps for the effect; more than this between two
        // frames is a flood (an MQTT script), not a person.
        constexpr uint16_t kMaxQueuedPresses = 4;

        // Signed decimal at *s, advancing it. False if there are no digits.
        bool number(const char*& s, int32_t& out)
        {
            while (*s == ' ') ++s;
            bool negative = false;
            if (*s == '-' || *s == '+') negative = *s++ == '-';
            if (*s < '0' || *s > '9') return false;
            int32_t v = 0;
            while (*s >= '0' && *s <= '9')
            {
                v = v * 10 + (*s++ - '0');
                if (v > 0xFFFFF) return false; // far beyond any 16-bit value
            }
            while (*s == ' ') ++s;
            out = negative ? -v : v;
            return true;
        }

        // A whole integer that fits 16 bits, signed or unsigned: the packed
        // kinds report themselves unsigned in the state, and that must parse back.
        bool word(const char* s, int16_t& out)
        {
            int32_t v = 0;
            if (!number(s, v) || *s != 0 || v < -32768 || v > 65535) return false;
            out = int16_t(v);
            return true;
        }

        int hexDigit(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }
    }

    Param::Param(Effect& owner, Flash key, Flash label, Kind kind,
                 int16_t min, int16_t max, int16_t def, Flash options)
        : key_(key), label_(label), options_(options), min_(min), max_(max),
          def_(def), value_(def), kind_(kind)
    {
        // The default goes through the same normalisation as any write, so a
        // declaration cannot start outside its own range.
        def_ = normalise(def);
        value_.store(def_, std::memory_order_relaxed);
        owner.addParam(this);
    }

    Param::Param(Effect& owner, Flash key, Flash label,
                 int16_t min, int16_t max, int16_t def)
        : Param(owner, key, label, Kind::Slider, min, max, def, Flash())
    {
    }

    Param::Param(Effect& owner, Flash key, Flash label, core::Hue hue)
        : Param(owner, key, label, Kind::Hue, 0, 255, hue.def, Flash())
    {
    }

    Param::Param(Effect& owner, Flash key, Flash label, core::Switch sw)
        : Param(owner, key, label, Kind::Switch, 0, 1, sw.def ? 1 : 0, Flash())
    {
    }

    Param::Param(Effect& owner, Flash key, Flash label, core::Select sel)
        : Param(owner, key, label, Kind::Select, 0,
                int16_t(countOptions(sel.options) - 1), sel.def, sel.options)
    {
    }

    // The whole 16-bit space is a valid colour; min/max only tell a generic
    // reader (the smoke test, a sweep) that.
    Param::Param(Effect& owner, Flash key, Flash label, core::Color color)
        : Param(owner, key, label, Kind::Color, INT16_MIN, INT16_MAX,
                int16_t(toRgb565(color.def)), Flash())
    {
    }

    // min/max are the bounds of each handle.
    Param::Param(Effect& owner, Flash key, Flash label, core::Range range)
        : Param(owner, key, label, Kind::Range, range.min, std::max(range.min, range.max),
                packRange(range.lo, range.hi), Flash())
    {
    }

    Param::Param(Effect& owner, Flash key, Flash label, core::Button)
        : Param(owner, key, label, Kind::Button, 0, 0, 0, Flash())
    {
    }

    Param::Param(Effect& owner, Flash key, Flash label, core::Joystick stick)
        : Param(owner, key, label, Kind::Joystick, -kStickMax, kStickMax,
                stick.mode == core::Joystick::Hold ? packStick(stick.x, stick.y) : int16_t(0), Flash())
    {
        spring_ = stick.mode == core::Joystick::Spring;
    }

    Param::Param(Effect& owner, Flash key, Flash label, core::Text)
        : Param(owner, key, label, Kind::Text, 0, 0, 0, Flash())
    {
        seen_ = env().textVersion; // the text as it is now is not a change
    }

    int16_t Param::normalise(int16_t v) const
    {
        switch (kind_)
        {
        case Kind::Range:
            {
                uint8_t lo = uint8_t(std::clamp<int16_t>(int16_t(uint16_t(v) & 0xFF), min_, max_));
                uint8_t hi = uint8_t(std::clamp<int16_t>(int16_t(uint16_t(v) >> 8), min_, max_));
                if (lo > hi) std::swap(lo, hi);
                return packRange(lo, hi);
            }
        case Kind::Joystick:
            {
                const auto axis = [](int8_t a) { return int8_t(std::clamp<int8_t>(a, -kStickMax, kStickMax)); };
                return packStick(axis(int8_t(uint16_t(v) >> 8)), axis(int8_t(uint16_t(v) & 0xFF)));
            }
        case Kind::Color:
        case Kind::Button:
        case Kind::Text: return v;
        default: return std::clamp(v, min_, max_);
        }
    }

    bool Param::set(int16_t v)
    {
        if (kind_ == Kind::Text) return false;
        // A press is a counter step, written by the panel callback or MQTT,
        // read by render(). Two writers could in theory lose one press to
        // each other; losing a tap is harmless, a lock in sys context is not.
        v = kind_ == Kind::Button ? int16_t(uint16_t(get()) + 1) : normalise(v);

        // Deliberately a load followed by a store rather than exchange(): the
        // xtensa-lx106 toolchain has no 16-bit atomic read-modify-write and fails
        // to link __atomic_exchange_2. Nothing here needs read-modify-write
        // semantics - the only guarantee a reader needs is a value that is never
        // torn, and plain aligned load/store provides that on both targets.
        const bool changed = value_.load(std::memory_order_relaxed) != v;
        if (changed) value_.store(v, std::memory_order_relaxed);
        return changed;
    }

    bool Param::parse(const char* text, int16_t& out) const
    {
        if (text == nullptr) return false;
        while (*text == ' ') ++text;
        switch (kind_)
        {
        case Kind::Text: return false;
        case Kind::Button:
            out = 1;
            return true;
        case Kind::Color:
            if (*text == '#')
            {
                uint32_t rgb = 0;
                int n = 0;
                for (++text; hexDigit(*text) >= 0; ++text, ++n) rgb = rgb << 4 | uint32_t(hexDigit(*text));
                if (n != 6 || (*text != 0 && *text != ' ')) return false;
                out = int16_t(toRgb565(rgb));
                return true;
            }
            break;
        case Kind::Range:
            {
                const char* s = text;
                int32_t lo = 0;
                int32_t hi = 0;
                if (number(s, lo) && s[0] == '.' && s[1] == '.')
                {
                    s += 2;
                    if (!number(s, hi) || *s != 0 || lo < 0 || lo > 255 || hi < 0 || hi > 255) return false;
                    out = packRange(uint8_t(lo), uint8_t(hi));
                    return true;
                }
                break;
            }
        case Kind::Joystick:
            {
                const char* s = text;
                int32_t x = 0;
                int32_t y = 0;
                if (number(s, x) && *s == ',')
                {
                    ++s;
                    if (!number(s, y) || *s != 0) return false;
                    x = std::clamp<int32_t>(x, -kStickMax, kStickMax);
                    y = std::clamp<int32_t>(y, -kStickMax, kStickMax);
                    out = packStick(int8_t(x), int8_t(y));
                    return true;
                }
                break;
            }
        default: break;
        }
        return word(text, out);
    }

    bool Param::persisted() const
    {
        switch (kind_)
        {
        case Kind::Button:
        case Kind::Text: return false;
        case Kind::Joystick: return !spring_;
        default: return true;
        }
    }

    int32_t Param::wire() const
    {
        switch (kind_)
        {
        case Kind::Color:
        case Kind::Range:
        case Kind::Joystick: return int32_t(uint16_t(get()));
        default: return get();
        }
    }

    bool Param::pressed()
    {
        const uint16_t count = uint16_t(get());
        if (uint16_t(count - seen_) > kMaxQueuedPresses) seen_ = uint16_t(count - kMaxQueuedPresses);
        if (seen_ == count) return false;
        ++seen_;
        return true;
    }

    const char* Param::str() const { return env().text; }

    bool Param::changed()
    {
        const uint16_t version = env().textVersion;
        if (seen_ == version) return false;
        seen_ = version;
        return true;
    }

    void Effect::addParam(Param* p)
    {
        if (paramsTail_ == nullptr) params_ = p;
        else paramsTail_->next_ = p;
        paramsTail_ = p;
    }
}
