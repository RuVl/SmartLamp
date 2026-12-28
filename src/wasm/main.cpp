// The effects in a browser: the storefront's live previews (tools/wasm.py,
// store/site/preview.js). The same core/ and effects/ as the lamp, driven the
// way src/preview/main.cpp drives them, so the same seed, params and time give
// the same frames.
//
// A page shows many effects at once, and what they share on the lamp - the
// random generator, the clock, the text slot - is global there. Each preview
// therefore keeps its own copy, put in place around every call into the
// effect: a card then plays the same whatever its neighbours do.
//
// No imports and no heap: the module cannot reach anything outside itself, its
// memory never grows, and the views JavaScript holds into it stay valid.
//
// Other builds compile everything under src/, hence the guard.
#if defined(__wasm__)

#include <stddef.h>
#include <stdint.h>

#include <FastLED.h>

#include "core/Env.h"
#include "core/Frame.h"
#include "core/Matrix.h"
#include "core/PostFX.h"
#include "core/Registry.h"

// Effects do not allocate and are placed into slots, but a virtual destructor
// names operator delete and a vtable names __cxa_pure_virtual. The library's
// versions bring malloc, a console and calls to an operating system with them.
void* operator new(size_t) { __builtin_trap(); }
void operator delete(void*) noexcept {}
void operator delete(void*, size_t) noexcept {}
extern "C" void __cxa_pure_virtual() { __builtin_trap(); }

#define EXPORT(name) extern "C" __attribute__((export_name(#name)))

namespace
{
    constexpr uint16_t kCount = MATRIX_WIDTH * MATRIX_HEIGHT;

    // The lamp's own wiring (app/Lamp.cpp): an effect that writes f[i]
    // linearly must look here as it does there.
    constexpr core::Geometry kGeometry{MATRIX_WIDTH, MATRIX_HEIGHT, core::MatrixType::Serpentine,
                                       core::Corner::BottomLeft, core::Direction::Right};

    // As app::Lamp: a longer gap - a tab brought back - is not caught up with.
    constexpr uint32_t kMaxStepMs = 1000;

    // Pixels as the effect drew them, without PostFX.
    constexpr int32_t kRaw = -1;

    // Room for a page of cards and then some; 2.4 KB each.
    constexpr int32_t kSlots = 96;

    struct Slot
    {
        alignas(8) uint8_t arena[EFFECT_ARENA_SIZE];
        CRGB pixels[kCount];      // what the effect reads back, in strip order
        uint8_t out[kCount * 3];  // what the page gets: row 0 at the bottom, x to the right
        char text[core::kTextMax + 1];
        core::Effect* effect;     // nullptr = free
        uint16_t seed;
        uint16_t textVersion;
        int16_t brightness;       // percent, or kRaw
    };

    Slot slots[kSlots];
    uint16_t indexMap[kCount];

    // Strings go in and out through here. The longest catalogue entry is ~2 KB.
    char shared[8192];

    // --------------------------------------------------------------- json --
    // Into `shared`, cut short rather than overrun: a truncated entry does not
    // parse, and JavaScript says so.
    struct Json
    {
        size_t n = 0;

        void put(char c)
        {
            if (n + 1 < sizeof(shared)) shared[n++] = c;
            shared[n] = 0;
        }

        void raw(const char* s)
        {
            while (*s != 0) put(*s++);
        }

        void quoted(core::Flash s)
        {
            put('"');
            for (size_t i = 0, len = s.length(); i < len; ++i)
            {
                const char c = char(s.at(i));
                if (c == '"' || c == '\\') put('\\');
                put(c);
            }
            put('"');
        }

        void number(int64_t v)
        {
            if (v < 0)
            {
                put('-');
                v = -v;
            }
            char digits[20];
            int k = 0;
            do digits[k++] = char('0' + v % 10);
            while ((v /= 10) != 0);
            while (k > 0) put(digits[--k]);
        }
    };

    const char* kindName(core::Param::Kind k)
    {
        switch (k)
        {
        case core::Param::Kind::Slider: return "slider";
        case core::Param::Kind::Hue: return "hue";
        case core::Param::Kind::Switch: return "switch";
        case core::Param::Kind::Select: return "select";
        case core::Param::Kind::Color: return "color";
        case core::Param::Kind::Range: return "range";
        case core::Param::Kind::Button: return "button";
        case core::Param::Kind::Joystick: return "joystick";
        case core::Param::Kind::Text: return "text";
        }
        return "?";
    }

    // The default in the form Param::parse() takes back, as `preview --list`
    // prints it.
    void defaultValue(Json& j, const core::Param& p)
    {
        const uint16_t u = uint16_t(p.def());
        switch (p.kind())
        {
        case core::Param::Kind::Color:
            {
                const uint32_t rgb = core::fromRgb565(u);
                j.raw("\"#");
                for (int shift = 20; shift >= 0; shift -= 4) j.put("0123456789abcdef"[rgb >> shift & 15]);
                j.put('"');
                return;
            }
        case core::Param::Kind::Range:
            j.put('"');
            j.number(u & 0xFF);
            j.raw("..");
            j.number(u >> 8);
            j.put('"');
            return;
        case core::Param::Kind::Joystick:
            j.put('"');
            j.number(int8_t(u >> 8));
            j.put(',');
            j.number(int8_t(u & 0xFF));
            j.put('"');
            return;
        case core::Param::Kind::Button:
        case core::Param::Kind::Text: j.raw("null"); return;
        default: j.number(p.def());
        }
    }

    // ---------------------------------------------------------- the effect --
    // Puts a preview's share of the globals in place for as long as it lives.
    class Turn
    {
    public:
        Turn(Slot& s, double localMs) : slot_(s)
        {
            random16_set_seed(s.seed);
            core::Env& env = core::envWritable();
            env.text = s.text;
            env.textVersion = s.textVersion;
            env.clock = core::Clock{};
            // NaN compares false: the clock is not known, as before NTP.
            if (localMs >= 0)
            {
                const int64_t ms = int64_t(localMs);
                env.clock = core::civilTime(ms / 1000, 0, uint16_t(ms % 1000));
            }
        }

        ~Turn() { slot_.seed = random16_get_seed(); }

        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;

    private:
        Slot& slot_;
    };

    Slot* live(int32_t i) { return i >= 0 && i < kSlots && slots[i].effect != nullptr ? &slots[i] : nullptr; }

    core::Param* findParam(const Slot& s, const char* key)
    {
        core::Param* p = s.effect->params();
        while (p != nullptr && !p->key().equals(key)) p = p->next();
        return p;
    }

    void present(Slot& s)
    {
        const core::Frame f(s.pixels, indexMap, kGeometry);
        uint8_t* o = s.out;
        const auto emit = [&](auto&& pixel)
        {
            for (uint8_t y = 0; y < MATRIX_HEIGHT; ++y)
                for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                {
                    const CRGB c = pixel(f.at(x, y));
                    *o++ = c.r;
                    *o++ = c.g;
                    *o++ = c.b;
                }
        };
        if (s.brightness == kRaw)
        {
            emit([](const CRGB& c) { return c; });
            return;
        }
        const uint8_t b = core::limitBrightness(s.pixels, kCount, core::gammaCorrect(uint8_t(s.brightness)),
                                                LED_CURRENT_LIMIT_MA);
        core::StripCache strip;
        emit([&](const CRGB& c) { return strip(c, b); });
    }
}

EXPORT(buffer) char* lampBuffer() { return shared; }
EXPORT(buffer_size) int32_t lampBufferSize() { return int32_t(sizeof(shared)); }
EXPORT(effect_count) int32_t effectCount() { return core::Registry::count(); }

// Entry i of the catalogue as JSON, in the buffer.
EXPORT(describe) void describe(int32_t i)
{
    Json j;
    const core::EffectInfo* info = core::Registry::at(uint16_t(i));
    if (info == nullptr)
    {
        j.raw("null");
        return;
    }
    // Parameters exist only in a built effect. Building one draws random
    // numbers, which belong to nobody here: every preview brings its own seed.
    alignas(8) static uint8_t arena[EFFECT_ARENA_SIZE];
    core::Effect* e = info->construct(arena);
    j.raw("{\"id\":");
    j.number(info->id());
    j.raw(",\"name\":");
    j.quoted(info->name());
    j.raw(",\"category\":");
    j.quoted(core::categoryName(info->category()));
    j.raw(",\"params\":[");
    for (const core::Param* p = e->params(); p != nullptr; p = p->next())
    {
        if (p != e->params()) j.put(',');
        j.raw("{\"key\":");
        j.quoted(p->key());
        j.raw(",\"label\":");
        j.quoted(p->label());
        j.raw(",\"kind\":\"");
        j.raw(kindName(p->kind()));
        j.raw("\",\"min\":");
        j.number(p->min());
        j.raw(",\"max\":");
        j.number(p->max());
        j.raw(",\"def\":");
        defaultValue(j, *p);
        if (p->kind() == core::Param::Kind::Select)
        {
            j.raw(",\"options\":");
            j.quoted(p->options());
        }
        if (p->kind() == core::Param::Kind::Joystick) j.raw(p->spring() ? ",\"spring\":true" : ",\"spring\":false");
        j.put('}');
    }
    j.raw("]}");
    e->~Effect();
}

// Builds an effect; the lamp's text is taken from the buffer. Returns its slot,
// -1 for an unknown id, -2 when every slot is taken. begin() waits for the
// first render(), so parameters set before it are what the effect starts with,
// as they are on the lamp.
EXPORT(create) int32_t create(uint32_t id, uint32_t seed, int32_t brightness, double localMs)
{
    const core::EffectInfo* info = core::Registry::byId(id);
    if (info == nullptr) return -1;
    for (int32_t i = 0; i < kSlots; ++i)
    {
        Slot& s = slots[i];
        if (s.effect != nullptr) continue;
        random16_set_seed(uint16_t(seed));
        random16_add_entropy(uint16_t(seed >> 16));
        s.seed = random16_get_seed();
        s.brightness = int16_t(brightness < 0 ? kRaw : brightness > 100 ? 100 : brightness);
        s.textVersion = 0;
        core::copyUtf8(s.text, sizeof(s.text), shared);
        fill_solid(s.pixels, kCount, CRGB::Black);
        for (uint8_t& b : s.out) b = 0;
        const Turn turn(s, localMs);
        s.effect = info->construct(s.arena);
        return i;
    }
    return -2;
}

EXPORT(begin) void begin(int32_t i, double localMs)
{
    Slot* s = live(i);
    if (s == nullptr) return;
    const Turn turn(*s, localMs);
    core::Frame f(s->pixels, indexMap, kGeometry);
    s->effect->begin(f);
}

EXPORT(render) void render(int32_t i, uint32_t dtMs, double localMs)
{
    Slot* s = live(i);
    if (s == nullptr) return;
    const Turn turn(*s, localMs);
    core::Frame f(s->pixels, indexMap, kGeometry);
    s->effect->render(f, uint16_t(dtMs > kMaxStepMs ? kMaxStepMs : dtMs));
}

// The current frame into the slot's `pixels`: apart from render(), so that
// skipping ahead does not pay for frames nobody sees.
EXPORT(present) void presentSlot(int32_t i)
{
    if (Slot* s = live(i)) present(*s);
}

EXPORT(pixels) uint8_t* pixelsOf(int32_t i) { return live(i) != nullptr ? slots[i].out : nullptr; }

EXPORT(set_brightness) void setBrightness(int32_t i, int32_t percent)
{
    if (Slot* s = live(i)) s->brightness = int16_t(percent < 0 ? kRaw : percent > 100 ? 100 : percent);
}

// "key\0value\0" in the buffer, the value as MQTT takes it. For a Text the
// value is the lamp's text, which on the lamp is not the effect's to keep; here
// every preview has its own. 0 = no such parameter or a bad value.
EXPORT(set_param) int32_t setParam(int32_t i)
{
    Slot* s = live(i);
    if (s == nullptr) return 0;
    core::Param* p = findParam(*s, shared);
    if (p == nullptr) return 0;
    const char* value = shared;
    while (*value++ != 0) {}
    if (p->kind() == core::Param::Kind::Text)
    {
        core::copyUtf8(s->text, sizeof(s->text), value);
        ++s->textVersion;
        return 1;
    }
    int16_t v = 0;
    if (!p->parse(value, v)) return 0;
    p->set(v);
    return 1;
}

EXPORT(destroy) void destroy(int32_t i)
{
    Slot* s = live(i);
    if (s == nullptr) return;
    s->effect->~Effect();
    s->effect = nullptr;
}

__attribute__((constructor)) static void start() { core::buildIndexMap(indexMap, kGeometry); }

#endif // __wasm__
