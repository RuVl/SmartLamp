// Offline effect renderer: runs one registered effect for a fixed span of
// simulated time and dumps every frame as raw RGB, for tools/preview.py to
// turn into contact sheets, sweeps and metrics.
//
// No Arduino, no app::Lamp, no clock: time is whatever --fps says, so two runs
// with the same arguments produce the same bytes. The effect is driven the way
// the lamp drives it - placement new into an arena, begin() on a cleared
// frame, render() into a buffer that persists between frames.

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <FastLED.h>

#include "core/Frame.h"
#include "core/Matrix.h"
#include "core/PostFX.h"
#include "core/Registry.h"

#include "Catalog.h"

namespace
{
    constexpr uint16_t kCount = MATRIX_WIDTH * MATRIX_HEIGHT;

    // The lamp's own wiring (app/Lamp.cpp). Pixels are read back through the
    // same map, so the image does not depend on it - except for an effect that
    // writes f[i] linearly, which then looks exactly as it would on the lamp.
    constexpr core::Geometry kGeometry{MATRIX_WIDTH, MATRIX_HEIGHT, core::MatrixType::Serpentine,
                                       core::Corner::BottomLeft, core::Direction::Right};

    alignas(8) uint8_t arena[EFFECT_ARENA_SIZE];

    struct Options
    {
        bool list = false;
        std::string effect;
        std::vector<std::pair<std::string, long>> sets;
        double seconds = 6.0;
        double warmup = 0.0;
        double fps = 60.0;
        unsigned seed = 1;
        bool jitter = false;
        int brightness = -1; // percent; -1 = raw effect colours, PostFX off
        std::string out;
    };

    [[noreturn]] void usage(const char* msg)
    {
        if (msg != nullptr) fprintf(stderr, "preview: %s\n", msg);
        fprintf(stderr,
                "usage: program --list\n"
                "       program --effect NAME [--set key=value ...] [--seconds 6] [--warmup 0]\n"
                "               [--fps 60] [--seed 1] [--jitter] [--brightness PERCENT] --out FILE.rgb\n"
                "Writes FILE.rgb (frames of HEIGHT rows top-down, WIDTH RGB triplets each)\n"
                "and FILE.rgb.json describing it.\n");
        exit(2);
    }

    double toNumber(const char* s, const char* what)
    {
        char* end = nullptr;
        errno = 0;
        const double v = strtod(s, &end);
        if (errno != 0 || end == s || *end != 0) usage((std::string("bad number for ") + what).c_str());
        return v;
    }

    Options parse(int argc, char** argv)
    {
        Options o;
        for (int i = 1; i < argc; ++i)
        {
            const std::string a = argv[i];
            auto value = [&]() -> const char*
            {
                if (i + 1 >= argc) usage((a + " needs a value").c_str());
                return argv[++i];
            };
            if (a == "--list") o.list = true;
            else if (a == "--effect") o.effect = value();
            else if (a == "--set")
            {
                const std::string kv = value();
                const size_t eq = kv.find('=');
                if (eq == std::string::npos || eq == 0) usage("--set wants key=value");
                o.sets.emplace_back(kv.substr(0, eq), lround(toNumber(kv.c_str() + eq + 1, "--set")));
            }
            else if (a == "--seconds") o.seconds = toNumber(value(), "--seconds");
            else if (a == "--warmup") o.warmup = toNumber(value(), "--warmup");
            else if (a == "--fps") o.fps = toNumber(value(), "--fps");
            else if (a == "--seed") o.seed = unsigned(toNumber(value(), "--seed"));
            else if (a == "--jitter") o.jitter = true;
            else if (a == "--brightness") o.brightness = int(toNumber(value(), "--brightness"));
            else if (a == "--out") o.out = value();
            else if (a == "-h" || a == "--help") usage(nullptr);
            else usage(("unknown argument " + a).c_str());
        }
        if (!o.list && (o.effect.empty() || o.out.empty())) usage("--effect and --out are required");
        if (o.fps < 1 || o.fps > 1000) usage("--fps out of 1..1000");
        if (o.seconds <= 0 || o.warmup < 0) usage("--seconds must be > 0, --warmup >= 0");
        if (o.brightness > 100) usage("--brightness is a percent, 0..100");
        return o;
    }

    std::string jsonString(const std::string& s)
    {
        std::string r = "\"";
        for (const char c : s)
        {
            if (c == '"' || c == '\\') r += '\\';
            if (static_cast<unsigned char>(c) < 0x20) continue;
            r += c;
        }
        return r + "\"";
    }

    const char* kindName(core::Param::Kind k)
    {
        switch (k)
        {
        case core::Param::Kind::Slider: return "slider";
        case core::Param::Kind::Hue: return "hue";
        case core::Param::Kind::Switch: return "switch";
        case core::Param::Kind::Select: return "select";
        }
        return "?";
    }

    std::string paramsJson(const core::Effect& e, bool withValues)
    {
        std::string r = "[";
        for (core::Param* p = e.params(); p != nullptr; p = p->next())
        {
            if (r.size() > 1) r += ",";
            r += "{\"key\":" + jsonString(preview::paramKey(*p)) +
                ",\"label\":" + jsonString(preview::paramLabel(*p)) +
                ",\"kind\":\"" + kindName(p->kind()) + "\"" +
                ",\"min\":" + std::to_string(p->min()) +
                ",\"max\":" + std::to_string(p->max()) +
                ",\"def\":" + std::to_string(p->def());
            if (p->kind() == core::Param::Kind::Select)
                r += ",\"options\":" + jsonString(preview::paramOptions(*p));
            if (withValues) r += ",\"value\":" + std::to_string(p->get());
            r += "}";
        }
        return r + "]";
    }

    std::string effectJson(const core::EffectInfo& info, const core::Effect& e, bool withValues)
    {
        return "{\"name\":" + jsonString(preview::effectName(info)) +
            ",\"tag\":" + jsonString(preview::effectTag(info)) +
            ",\"size\":" + std::to_string(info.size()) +
            ",\"params\":" + paramsJson(e, withValues) + "}";
    }

    // One JSON object per line: readable by eye, and by a script line by line.
    int listEffects()
    {
        for (const core::EffectInfo* info = core::Registry::head(); info != nullptr; info = info->next())
        {
            core::Effect* e = info->construct(arena);
            printf("%s\n", effectJson(*info, *e, false).c_str());
            e->~Effect();
        }
        return 0;
    }

    int render(const Options& o)
    {
        const core::EffectInfo* info = preview::findEffect(o.effect);
        if (info == nullptr)
        {
            fprintf(stderr, "preview: no effect named \"%s\"; known:\n", o.effect.c_str());
            for (const core::EffectInfo* e = core::Registry::head(); e != nullptr; e = e->next())
                fprintf(stderr, "  %s\n", preview::effectName(*e).c_str());
            return 2;
        }

        // Before construction: an effect may draw random state in its constructor.
        random16_set_seed(uint16_t(o.seed));
        random16_add_entropy(uint16_t(o.seed >> 16));

        static uint16_t map[kCount];
        static CRGB pixels[kCount];
        core::buildIndexMap(map, kGeometry);
        core::Frame f(pixels, map, kGeometry);

        core::Effect* e = info->construct(arena);
        for (const auto& [key, value] : o.sets)
        {
            core::Param* p = e->params();
            while (p != nullptr && preview::paramKey(*p) != key) p = p->next();
            if (p == nullptr)
            {
                fprintf(stderr, "preview: %s has no param \"%s\"\n", o.effect.c_str(), key.c_str());
                e->~Effect();
                return 2;
            }
            const long clamped = value < -32768 ? -32768 : (value > 32767 ? 32767 : value);
            p->set(int16_t(clamped));
        }

        f.clear();
        e->begin(f);

        FILE* out = fopen(o.out.c_str(), "wb");
        if (out == nullptr)
        {
            fprintf(stderr, "preview: cannot write %s: %s\n", o.out.c_str(), strerror(errno));
            e->~Effect();
            return 1;
        }

        // Timestamps are kept in double and rounded per frame, so 60 fps gives
        // the lamp's own 17/17/16 ms cadence rather than a drifting 16.
        std::mt19937 jitterRng(o.seed);
        std::uniform_real_distribution<double> jitterDist(0.5, 1.5);
        const double frameMs = 1000.0 / o.fps;
        const long warmupFrames = lround(o.warmup * o.fps);
        const long frames = lround(o.seconds * o.fps);
        double clockMs = 0;
        long lastMs = 0;

        uint8_t row[MATRIX_WIDTH * 3];
        for (long i = 0; i < warmupFrames + frames; ++i)
        {
            // Jitter: ±50 % per frame, and a 200 ms stall now and then, like a
            // lamp busy with a flash write. The average rate stays the same.
            double step = frameMs;
            if (o.jitter) step = (i % 97 == 50) ? 200.0 : frameMs * jitterDist(jitterRng);
            clockMs += step;
            const long nowMs = lround(clockMs);
            const long dt = nowMs - lastMs;
            lastMs = nowMs;
            e->render(f, uint16_t(dt > 1000 ? 1000 : dt));
            if (i < warmupFrames) continue;

            // PostFX scales what goes to the strip, not the effect's own buffer:
            // effects read their previous frame back (fade, blur).
            uint8_t brightness = 255;
            if (o.brightness >= 0)
            {
                brightness = core::gammaCorrect(uint8_t(o.brightness));
                brightness = core::limitBrightness(pixels, kCount, brightness, LED_CURRENT_LIMIT_MA);
            }

            // Top row first: y = 0 is the bottom of the lamp (core/Matrix.h).
            for (int y = MATRIX_HEIGHT - 1; y >= 0; --y)
            {
                for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                {
                    const CRGB c = f.at(x, uint8_t(y));
                    row[x * 3 + 0] = scale8(c.r, brightness);
                    row[x * 3 + 1] = scale8(c.g, brightness);
                    row[x * 3 + 2] = scale8(c.b, brightness);
                }
                fwrite(row, 1, sizeof(row), out);
            }
        }
        const bool written = fclose(out) == 0;

        const std::string metaPath = o.out + ".json";
        FILE* meta = fopen(metaPath.c_str(), "w");
        if (!written || meta == nullptr)
        {
            fprintf(stderr, "preview: cannot write output: %s\n", strerror(errno));
            e->~Effect();
            return 1;
        }
        fprintf(meta,
                "{\"effect\":%s,\"width\":%d,\"height\":%d,\"frames\":%ld,\"fps\":%g,"
                "\"seconds\":%g,\"warmup\":%g,\"seed\":%u,\"jitter\":%s,\"brightness\":%d,"
                "\"params\":{",
                effectJson(*info, *e, true).c_str(), MATRIX_WIDTH, MATRIX_HEIGHT, frames, o.fps,
                o.seconds, o.warmup, o.seed, o.jitter ? "true" : "false", o.brightness);
        bool first = true;
        for (core::Param* p = e->params(); p != nullptr; p = p->next(), first = false)
            fprintf(meta, "%s%s:%d", first ? "" : ",", jsonString(preview::paramKey(*p)).c_str(), p->get());
        fprintf(meta, "}}\n");
        fclose(meta);

        e->~Effect();
        return 0;
    }
}

int main(int argc, char** argv)
{
    const Options o = parse(argc, argv);
    return o.list ? listEffects() : render(o);
}
