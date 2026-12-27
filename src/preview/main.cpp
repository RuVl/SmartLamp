// Offline effect renderer: runs one registered effect for a fixed span of
// simulated time and dumps every frame as raw RGB, for tools/preview.py to
// turn into contact sheets, sweeps and metrics.
//
// No Arduino, no app::Lamp, no clock: time is whatever --fps says, so two runs
// with the same arguments produce the same bytes. The effect is driven the way
// the lamp drives it - placement new into an arena, begin() on a cleared
// frame, render() into a buffer that persists between frames.
//
// --bench times render() instead of writing frames, and --calibrate runs the
// micro-benchmarks that relate host time to the board's (Calibrate.cpp); both
// are for `preview.py perf`.

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <FastLED.h>

#include "core/Env.h"
#include "core/Frame.h"
#include "core/Matrix.h"
#include "core/PostFX.h"
#include "core/Registry.h"

#include "Calibrate.h"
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
        // key=value as text, parsed by the Param itself (core::Param::parse),
        // so "#ff8000", "20..80" and "30,-50" work as they do over MQTT.
        std::vector<std::pair<std::string, std::string>> sets;
        // A Button pressed at a moment of simulated time (warmup included).
        std::vector<std::pair<std::string, double>> presses;
        std::string text = "Привет!";
        bool timeSet = false;
        int64_t time = 0; // local wall-clock time at t = 0, as Unix seconds in UTC
        double seconds = 6.0;
        double warmup = 0.0;
        double fps = 60.0;
        unsigned seed = 1;
        bool jitter = false;
        int brightness = -1; // percent; -1 = raw effect colours, PostFX off
        std::string out;
        // Time render() over the recorded frames, split into this many blocks;
        // nothing is written. 0 = off.
        int bench = 0;
        bool calibrate = false;
    };

    [[noreturn]] void usage(const char* msg)
    {
        if (msg != nullptr) fprintf(stderr, "preview: %s\n", msg);
        fprintf(stderr,
                "usage: program --list\n"
                "       program --effect NAME [--set key=value ...] [--seconds 6] [--warmup 0]\n"
                "               [--fps 60] [--seed 1] [--jitter] [--brightness PERCENT]\n"
                "               [--text UTF8] [--time [YYYY-MM-DD ]HH:MM[:SS]] --out FILE.rgb\n"
                "       program --effect NAME [same options] --bench BLOCKS   (render() timing, JSON)\n"
                "       program --calibrate                                 (micro-benchmarks, JSON)\n"
                "--set takes what MQTT takes: a number, #rrggbb (colour), lo..hi (range),\n"
                "x,y (joystick); a button is pressed with key=press@SECONDS, repeatable.\n"
                "Without --time the clock is not valid, as on a lamp before NTP.\n"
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

    // "12:34[:56]" (on 2026-01-05, a Monday) or "2026-12-06 12:34[:56]": the
    // lamp's local time when the run starts. Taken as UTC with no offset, so
    // core::civilTime() gives back exactly what was typed.
    int64_t parseTime(const char* s)
    {
        int y = 2026, mo = 1, d = 5, h = 0, mi = 0, sec = 0;
        const int dated = sscanf(s, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &sec);
        if (dated < 5)
        {
            y = 2026, mo = 1, d = 5, sec = 0;
            if (sscanf(s, "%d:%d:%d", &h, &mi, &sec) < 2) usage("--time wants HH:MM[:SS] or YYYY-MM-DD HH:MM[:SS]");
        }
        if (mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 || sec < 0 || sec > 59)
            usage("--time out of range");
        tm t{};
        t.tm_year = y - 1900;
        t.tm_mon = mo - 1;
        t.tm_mday = d;
        t.tm_hour = h;
        t.tm_min = mi;
        t.tm_sec = sec;
        return int64_t(timegm(&t));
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
                const std::string key = kv.substr(0, eq);
                const std::string v = kv.substr(eq + 1);
                if (v.rfind("press@", 0) == 0)
                    o.presses.emplace_back(key, toNumber(v.c_str() + 6, "press@"));
                else
                    o.sets.emplace_back(key, v);
            }
            else if (a == "--text") o.text = value();
            else if (a == "--time")
            {
                o.time = parseTime(value());
                o.timeSet = true;
            }
            else if (a == "--seconds") o.seconds = toNumber(value(), "--seconds");
            else if (a == "--warmup") o.warmup = toNumber(value(), "--warmup");
            else if (a == "--fps") o.fps = toNumber(value(), "--fps");
            else if (a == "--seed") o.seed = unsigned(toNumber(value(), "--seed"));
            else if (a == "--jitter") o.jitter = true;
            else if (a == "--brightness") o.brightness = int(toNumber(value(), "--brightness"));
            else if (a == "--out") o.out = value();
            else if (a == "--bench") o.bench = int(toNumber(value(), "--bench"));
            else if (a == "--calibrate") o.calibrate = true;
            else if (a == "-h" || a == "--help") usage(nullptr);
            else usage(("unknown argument " + a).c_str());
        }
        if (o.bench < 0 || o.bench > 100) usage("--bench wants 1..100 blocks");
        if (!o.list && !o.calibrate && (o.effect.empty() || (o.out.empty() && o.bench == 0)))
            usage("--effect and --out are required");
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
        case core::Param::Kind::Color: return "color";
        case core::Param::Kind::Range: return "range";
        case core::Param::Kind::Button: return "button";
        case core::Param::Kind::Joystick: return "joystick";
        case core::Param::Kind::Text: return "text";
        }
        return "?";
    }

    // A value as JSON, in the form --set takes back: a number for the scalar
    // kinds, "#rrggbb", "lo..hi" or "x,y" for the packed ones, null for a
    // Button or a Text, which have no value to set.
    std::string valueJson(const core::Param& p, int16_t v)
    {
        char buf[24];
        const uint16_t u = uint16_t(v);
        switch (p.kind())
        {
        case core::Param::Kind::Color:
            snprintf(buf, sizeof(buf), "\"#%06x\"", unsigned(core::fromRgb565(u)));
            return buf;
        case core::Param::Kind::Range:
            snprintf(buf, sizeof(buf), "\"%u..%u\"", unsigned(u & 0xFF), unsigned(u >> 8));
            return buf;
        case core::Param::Kind::Joystick:
            snprintf(buf, sizeof(buf), "\"%d,%d\"", int(int8_t(u >> 8)), int(int8_t(u & 0xFF)));
            return buf;
        case core::Param::Kind::Button:
        case core::Param::Kind::Text: return "null";
        default: return std::to_string(v);
        }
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
                ",\"def\":" + valueJson(*p, p->def());
            if (p->kind() == core::Param::Kind::Select)
                r += ",\"options\":" + jsonString(preview::paramOptions(*p));
            if (p->kind() == core::Param::Kind::Joystick)
                r += std::string(",\"spring\":") + (p->spring() ? "true" : "false");
            if (withValues) r += ",\"value\":" + valueJson(*p, p->get());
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

    // Mean render() time of each block of frames; the best block is the
    // figure least disturbed by the rest of the machine. A frame the host
    // preempted (a timeslice is milliseconds, an effect's frame here is
    // microseconds) is dropped first: one such frame would otherwise outweigh
    // a whole block. The threshold is far above any real frame - 300 us here
    // is ~30 ms on the lamp. The slow tail (p99) is over the frames kept: an
    // effect that spawns or recomputes once a second shows there rather than
    // in a mean.
    int benchReport(const core::EffectInfo& info, const core::Effect& e, const std::vector<double>& ns, int blocks)
    {
        const size_t per = ns.size() / size_t(blocks);
        if (per == 0)
        {
            fprintf(stderr, "preview: %zu frames do not make %d blocks\n", ns.size(), blocks);
            return 2;
        }
        std::vector<double> sorted = ns;
        std::sort(sorted.begin(), sorted.end());
        const double median = sorted[sorted.size() / 2];
        const double cutoff = std::max(4 * median, median + 300e3);
        std::vector<double> means;
        std::vector<double> kept;
        for (int b = 0; b < blocks; ++b)
        {
            double sum = 0;
            size_t n = 0;
            for (size_t i = 0; i < per; ++i)
            {
                const double v = ns[size_t(b) * per + i];
                if (v > cutoff) continue;
                sum += v;
                ++n;
                kept.push_back(v);
            }
            if (n * 2 >= per) means.push_back(sum / double(n)); // a block mostly preempted says nothing
        }
        if (means.empty())
        {
            fprintf(stderr, "preview: the host preempted most frames; nothing to report\n");
            return 1;
        }
        std::sort(means.begin(), means.end());
        std::sort(kept.begin(), kept.end());
        const double p99 = kept[std::min(kept.size() - 1, size_t(double(kept.size()) * 0.99))];
        printf("{\"effect\":%s,\"frames\":%zu,\"dropped\":%zu,\"blocks\":%d,\"best_ns\":%.1f,"
               "\"median_ns\":%.1f,\"p99_ns\":%.1f,\"max_ns\":%.1f,\"params\":%s}\n",
               jsonString(preview::effectName(info)).c_str(), ns.size(), ns.size() - kept.size(), blocks,
               means.front(), means[means.size() / 2], p99, kept.back(), paramsJson(e, true).c_str());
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

        // What the lamp fills in before every frame (core/Env.h): the text
        // slot, and the clock - invalid without --time, as before NTP.
        static char text[core::kTextMax + 1];
        core::Env& env = core::envWritable();
        core::copyUtf8(text, sizeof(text), o.text.c_str());
        env.text = text;
        env.clock = o.timeSet ? core::civilTime(o.time, 0) : core::Clock{};

        core::Effect* e = info->construct(arena);
        const auto find = [&](const std::string& key) -> core::Param*
        {
            core::Param* p = e->params();
            while (p != nullptr && preview::paramKey(*p) != key) p = p->next();
            if (p == nullptr) fprintf(stderr, "preview: %s has no param \"%s\"\n", o.effect.c_str(), key.c_str());
            return p;
        };
        for (const auto& [key, value] : o.sets)
        {
            core::Param* p = find(key);
            int16_t v = 0;
            if (p != nullptr && !p->parse(value.c_str(), v))
            {
                fprintf(stderr, "preview: bad value \"%s\" for %s (%s)\n", value.c_str(), key.c_str(),
                        kindName(p->kind()));
                p = nullptr;
            }
            if (p == nullptr)
            {
                e->~Effect();
                return 2;
            }
            p->set(v);
        }
        // Presses in time order, each fired before the first frame at or after it.
        std::vector<std::pair<double, core::Param*>> presses;
        for (const auto& [key, at] : o.presses)
        {
            core::Param* p = find(key);
            if (p == nullptr || p->kind() != core::Param::Kind::Button)
            {
                if (p != nullptr) fprintf(stderr, "preview: %s is not a button; press@ is for buttons\n", key.c_str());
                e->~Effect();
                return 2;
            }
            presses.emplace_back(at * 1000.0, p);
        }
        std::sort(presses.begin(), presses.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        size_t nextPress = 0;

        f.clear();
        e->begin(f);

        FILE* out = o.bench != 0 ? nullptr : fopen(o.out.c_str(), "wb");
        if (out == nullptr && o.bench == 0)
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
        std::vector<double> renderNs;
        if (o.bench != 0) renderNs.reserve(size_t(frames));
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
            if (o.timeSet) env.clock = core::civilTime(o.time + nowMs / 1000, 0, uint16_t(nowMs % 1000));
            while (nextPress < presses.size() && presses[nextPress].first <= double(nowMs))
                presses[nextPress++].second->set(1);
            if (o.bench != 0)
            {
                // Only render() is timed: the lamp's own share of a frame
                // (PostFX, the driver) is the same for every effect.
                const auto t0 = std::chrono::steady_clock::now();
                e->render(f, uint16_t(dt > 1000 ? 1000 : dt));
                const auto t1 = std::chrono::steady_clock::now();
                if (i >= warmupFrames) renderNs.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count());
                continue;
            }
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
                    // The board's own conversion, so low brightness looks here
                    // as it does on the lamp; without --brightness the raw colours.
                    const CRGB c = o.brightness >= 0 ? core::toStrip(f.at(x, uint8_t(y)), brightness) : f.at(x, uint8_t(y));
                    row[x * 3 + 0] = c.r;
                    row[x * 3 + 1] = c.g;
                    row[x * 3 + 2] = c.b;
                }
                fwrite(row, 1, sizeof(row), out);
            }
        }
        if (o.bench != 0)
        {
            const int r = benchReport(*info, *e, renderNs, o.bench);
            e->~Effect();
            return r;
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
        std::string start = "null";
        if (o.timeSet)
        {
            const core::Clock c = core::civilTime(o.time, 0);
            char buf[32];
            snprintf(buf, sizeof(buf), "\"%04u-%02u-%02u %02u:%02u:%02u\"", c.year, c.month, c.day, c.hour,
                     c.minute, c.second);
            start = buf;
        }
        fprintf(meta,
                "{\"effect\":%s,\"width\":%d,\"height\":%d,\"frames\":%ld,\"fps\":%g,"
                "\"seconds\":%g,\"warmup\":%g,\"seed\":%u,\"jitter\":%s,\"brightness\":%d,"
                "\"text\":%s,\"time\":%s,\"presses\":%zu,\"params\":{",
                effectJson(*info, *e, true).c_str(), MATRIX_WIDTH, MATRIX_HEIGHT, frames, o.fps,
                o.seconds, o.warmup, o.seed, o.jitter ? "true" : "false", o.brightness,
                jsonString(text).c_str(), start.c_str(), presses.size());
        bool first = true;
        for (core::Param* p = e->params(); p != nullptr; p = p->next(), first = false)
            fprintf(meta, "%s%s:%s", first ? "" : ",", jsonString(preview::paramKey(*p)).c_str(),
                    valueJson(*p, p->get()).c_str());
        fprintf(meta, "}}\n");
        fclose(meta);

        e->~Effect();
        return 0;
    }
}

int main(int argc, char** argv)
{
    const Options o = parse(argc, argv);
    if (o.calibrate) return preview::calibrate();
    return o.list ? listEffects() : render(o);
}
