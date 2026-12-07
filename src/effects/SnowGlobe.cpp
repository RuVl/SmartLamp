// Snow globe: a tiny winter scene - a house with a warm flickering window, a
// decorated spruce, or a lighthouse - in a globe of liquid. Snow drifts down
// in slow, swirling motion and settles on the roofs, branches and ground;
// a few flakes keep falling, and every so often (or on «Встряхнуть») the
// globe is shaken and it all whirls up again.
//
// The lamp is a cylinder: the scene stands on the front, and the liquid and
// the snow go all the way round - no glass at the sides, a swirl that is a
// noise ring, piles that settle across the joint.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kMaxFlakes = 40;
    constexpr uint8_t kPerFlake = 2;   // quarter pixels of snow one settled flake adds
    constexpr uint8_t kMaxDepth = 4 * 6;

    // Scenes as pictures, top row first. Parsed at compile time into flash.
    //   # ground   w wall   r roof   o window   d door   t spruce   k trunk
    //   b bauble   y light (star, lamp)   L R lighthouse white/red   g gallery   s rock
    constexpr char kHouse[] =
        "................"
        "................"
        "................"
        "................"
        "............t..."
        "............t..."
        ".....r.....ttt.."
        "....rrrr...ttt.."
        "...rrrrrr..ttt.."
        ".rrrrrrrrr.ttt.."
        "..wwwwwww.ttttt."
        "..woowwww.ttttt."
        "..woowdd..ttttt."
        "..wwwwdd....k..."
        "################"
        "################";
    constexpr char kTree[] =
        "................"
        ".......yy......."
        ".......tt......."
        "......tttt......"
        ".....tbttbt....."
        "......tttt......"
        ".....tttbtt....."
        "....tbttttbt...."
        ".....ttbtttt...."
        "....ttttttbt...."
        "...tbtttbtttt..."
        "..ttttbtttttbt.."
        ".......kk......."
        ".......kk......."
        "################"
        "################";
    constexpr char kLighthouse[] =
        "................"
        ".......RR......."
        "......RRRR......"
        "......yyyy......"
        ".....gggggg....."
        "......LLLL......"
        "......RRRR......"
        "......LLLL......"
        "......RRRR......"
        "......LLLL......"
        ".....RRRRRR....."
        ".....LLLLLL....."
        "...ssssssssss..."
        "..ssssssssssss.."
        "################"
        "################";

    enum Part : uint8_t { Empty, Ground, Wall, Roof, Window, Door, Spruce, Trunk, Bauble, Light, White, Red, Gallery, Rock };

    constexpr uint8_t partOf(char c)
    {
        switch (c)
        {
        case '#': return Ground;
        case 'w': return Wall;
        case 'r': return Roof;
        case 'o': return Window;
        case 'd': return Door;
        case 't': return Spruce;
        case 'k': return Trunk;
        case 'b': return Bauble;
        case 'y': return Light;
        case 'L': return White;
        case 'R': return Red;
        case 'g': return Gallery;
        case 's': return Rock;
        default: return Empty;
        }
    }

    struct Scenes
    {
        uint8_t cell[3][kW * kH]; // bottom row first, as the frame counts rows
    };

    constexpr Scenes makeScenes()
    {
        Scenes s{};
        const char* src[3] = {kHouse, kTree, kLighthouse};
        for (int k = 0; k < 3; ++k)
            for (int y = 0; y < kH; ++y)
                for (int x = 0; x < kW; ++x) s.cell[k][(y * kW) + x] = partOf(src[k][((kH - 1 - y) * kW) + x]);
        return s;
    }

    alignas(4) const Scenes kScenes CORE_PROGMEM = makeScenes();

    struct Flake
    {
        int16_t x, y;   // Q8 px, pixel centres on whole numbers
        int16_t vx, vy; // Q8 px/s
        bool active;
    };

    struct SnowGlobe final : core::Effect
    {
        PARAM(flakes, "Снега", 10, kMaxFlakes, 30);
        PARAM(drag, "Вязкость", 1, 100, 50);
        PARAM(scene, "Сцена", core::Select{FSTR("Домик;Ёлка;Маяк"), 0});
        PARAM(shakes, "Встряхивать", 1, 100, 60);
        PARAM(shakeNow, "Встряхнуть", core::Button{});

        void begin(core::Frame& f) override
        {
            setScene(uint8_t(scene));
            (void)f;
        }

        // Shakes the globe: settled snow whirls up and the liquid swirls for
        // a few seconds. Only the flakes in play: lifting snow into flakes the
        // slider leaves out would make it vanish.
        void shake(uint8_t n)
        {
            energy_ = 255;
            for (uint8_t i = 0; i < n && i < kMaxFlakes; ++i)
            {
                Flake& p = flakes_[i];
                if (!p.active)
                {
                    // Lift a flake's worth of snow from a random pile.
                    uint8_t col = random8(kW);
                    for (uint8_t k = 0; k < kW && depth_[col] < kPerFlake; ++k) col = uint8_t((col + 1) % kW);
                    if (depth_[col] >= kPerFlake) depth_[col] = uint8_t(depth_[col] - kPerFlake);
                    p.x = int16_t(col * 256);
                    p.y = int16_t(pileTop(col) + 128);
                    p.active = true;
                }
                p.vx = int16_t(int(random16(0, 2048)) - 1024);
                p.vy = int16_t(random16(768, 2560)); // 3..10 px/s up
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(scene) != sceneSeen_) setScene(uint8_t(scene));
            const auto n = uint8_t(flakes);
            // Next shake: every 3 min at 1, every 12 s at 100.
            if (shakeNow.pressed()) untilShake_ = 0;
            if (untilShake_ > dtMs) untilShake_ -= dtMs;
            else
            {
                shake(n);
                untilShake_ = shakeInterval();
            }
            // The swirl dies away over about five seconds: exponential, plus
            // a small constant so the tail ends. Remainders carry over, so
            // the decay does not depend on the frame rate.
            if (energy_ > 0)
            {
                lossAcc_ += (uint32_t(energy_) + 15) * dtMs;
                const uint32_t loss = lossAcc_ / 1300;
                lossAcc_ %= 1300;
                energy_ = loss >= energy_ ? 0 : uint8_t(energy_ - loss);
            }
            else lossAcc_ = 0;
            t_ += uint32_t(dtMs) * (6 + (energy_ >> 3));
            snowfall(n, dtMs);

            drawScene(f, dtMs);
            for (uint8_t i = 0; i < n && i < kMaxFlakes; ++i) move(flakes_[i], dtMs);
            settleSlopes(dtMs);
            drawSnow(f);
            for (uint8_t i = 0; i < n && i < kMaxFlakes; ++i)
                if (flakes_[i].active) core::pointWu(f, flakes_[i].x, flakes_[i].y, CRGB(210, 215, 230), core::Blend::Max);
        }

    private:
        void setScene(uint8_t s)
        {
            sceneSeen_ = s;
            const uint8_t k = s < 3 ? s : 0;
            for (uint8_t x = 0; x < kW; ++x)
            {
                uint8_t top = 0;
                for (uint8_t y = 0; y < kH; ++y)
                    if (CORE_READ_BYTE(&kScenes.cell[k][(y * kW) + x]) != Empty) top = uint8_t(y + 1);
                surface_[x] = top;
                depth_[x] = 0;
            }
            // Start in mid-swirl: the globe has just been shaken.
            for (uint8_t i = 0; i < kMaxFlakes; ++i)
            {
                Flake& p = flakes_[i];
                p.x = int16_t(random16(kW * 256));
                p.y = int16_t(random16(4 * 256, 15 * 256));
                p.vx = p.vy = 0;
                p.active = true;
            }
            energy_ = 200;
            untilShake_ = shakeInterval();
        }

        [[nodiscard]] uint32_t shakeInterval() const { return uint32_t(core::sliderMapF(shakes, 180.0f, 12.0f) * 1000.0f); }

        // Between shakes a few flakes keep falling, so the globe is never a
        // still picture: once most of the snow has settled, a flake's worth
        // is taken off the deepest pile and let fall from the top every
        // 0.6-1 s. The snow stays conserved.
        void snowfall(uint8_t n, uint16_t dtMs)
        {
            if (energy_ > 0) return;
            uint8_t airborne = 0;
            for (uint8_t i = 0; i < n && i < kMaxFlakes; ++i) airborne = uint8_t(airborne + flakes_[i].active);
            if (airborne * 4 >= n) return;
            if (untilFlake_ > dtMs)
            {
                untilFlake_ = uint16_t(untilFlake_ - dtMs);
                return;
            }
            untilFlake_ = uint16_t(600 + random16(400));
            uint8_t deepest = 0;
            for (uint8_t x = 1; x < kW; ++x)
                if (depth_[x] > depth_[deepest]) deepest = x;
            if (depth_[deepest] < kPerFlake) return;
            for (uint8_t i = 0; i < n && i < kMaxFlakes; ++i)
            {
                Flake& p = flakes_[i];
                if (p.active) continue;
                depth_[deepest] = uint8_t(depth_[deepest] - kPerFlake);
                p.x = int16_t(random16(kW * 256));
                p.y = int16_t(15 * 256);
                p.vx = p.vy = 0;
                p.active = true;
                return;
            }
        }

        // Top of the snow pile in column x: the lowest y a flake can occupy,
        // Q8 at pixel centres.
        [[nodiscard]] int32_t pileTop(uint8_t x) const { return (int32_t(surface_[x]) * 4 + depth_[x]) * 64 - 128; }

        // The liquid's velocity at a point: the curl of a slowly changing noise
        // field, which swirls without sources or sinks - flakes circle and
        // eddy instead of bunching up. Q8 px/s per unit of `amp`.
        //
        // The field is a ring round the lamp, like core::CylNoise but at a
        // subpixel x (the derivative needs x +- a fraction of a column): the
        // column angle goes round a circle in the noise plane, the height is
        // the third axis, and time moves the circle's centre.
        // TODO(helpers): replace with a shared curl-noise helper if one lands.
        static constexpr int32_t kCurlStep = 40;                               // noise units a column
        static constexpr int32_t kCurlR = kCurlStep * kW * 10430 / 65536;    // ring radius
        static constexpr int32_t kCurlDx = 12 * 256 / kCurlStep;              // 12 noise units, Q8 px

        uint8_t curlNoise(int32_t x, uint16_t ny, uint16_t c) const
        {
            const auto a = uint16_t(x * (65536 / (kW * 256)));
            return inoise8(uint16_t(32768 + c + ((kCurlR * core::icos16(a)) >> 15)),
                           uint16_t(32768 + (c >> 1) + ((kCurlR * core::isin16(a)) >> 15)), ny);
        }

        void curl(int16_t x, int16_t y, int32_t amp, int32_t& u, int32_t& v) const
        {
            const auto ny = uint16_t((y * kCurlStep) >> 8), c = uint16_t(t_ >> 8);
            const int32_t dPdy = int32_t(curlNoise(x, uint16_t(ny + 12), c)) - curlNoise(x, uint16_t(ny - 12), c);
            const int32_t dPdx = int32_t(curlNoise(x + kCurlDx, ny, c)) - curlNoise(x - kCurlDx, ny, c);
            u = dPdy * amp;
            v = -dPdx * amp;
        }

        void move(Flake& p, uint16_t dtMs)
        {
            if (!p.active) return;
            // «Вязкость»: 1 is nearly air (flakes fall fast, follow the swirl
            // loosely), 100 is glycerine (slow motion).
            const int32_t visc = 77 + (int32_t(drag) - 1) * 691 / 99; // 0.3..3, Q8
            const int32_t k = (visc * 3) >> 1;                         // relaxation to the liquid, 1/s Q8
            // The liquid: a gentle drift always, a storm right after a shake.
            int32_t u = 0, v = 0;
            curl(p.x, p.y, 6 + (energy_ >> 1), u, v);
            // The liquid slides along the glass at the top, it does not flow
            // into it - otherwise flakes collect in a stripe there. There is
            // no glass at the sides: the globe goes round the lamp.
            if (v > 0 && p.y > 13 * 256) v = v * (15 * 256 - p.y) / 512;
            // Gravity minus buoyancy: terminal speed 0.9 / visc px/s, so at
            // the default a flake takes half a minute from top to bottom.
            const int32_t g = 346; // 1.35 px/s^2, Q8
            // Relaxation towards the liquid by k*dt, capped at all the way:
            // past that explicit Euler overshoots (dt > ~220 ms at the
            // thickest setting). Q8 fraction; int32 throughout.
            const int32_t kdt = k * dtMs;
            const int32_t follow = kdt >= 256000 ? 256 : kdt / 1000;
            int32_t vx = p.vx + (((u - p.vx) * follow) >> 8);
            int32_t vy = p.vy + (((v - p.vy) * follow) >> 8) - (g * dtMs) / 1000;
            vx = vx > 8000 ? 8000 : (vx < -8000 ? -8000 : vx);
            vy = vy > 8000 ? 8000 : (vy < -8000 ? -8000 : vy);
            int32_t x = p.x + (vx * dtMs) / 1000;
            int32_t y = p.y + (vy * dtMs) / 1000;
            // Round the lamp sideways; the glass only on top.
            x = core::wrapQ8(x);
            if (y > 15 * 256) { y = 15 * 256; vy = -vy / 2; }
            p.vx = int16_t(vx);
            p.vy = int16_t(vy);
            p.x = int16_t(x);
            p.y = int16_t(y);
            // Landed on the pile in its column (or swirled into the scene).
            const auto col = uint8_t(core::wrapX((x + 128) >> 8));
            if (vy <= 0 && y <= pileTop(col) && energy_ < 60)
            {
                p.active = false;
                // A flake landing on a heap rolls down to the lower side.
                uint8_t to = col;
                for (int dir = -1; dir <= 1; dir += 2)
                {
                    const auto n = uint8_t(core::wrapX(col + dir));
                    if (surface_[n] == surface_[col] && depth_[n] + 2 < depth_[to]) to = n;
                }
                if (depth_[to] < kMaxDepth) depth_[to] = uint8_t(depth_[to] + kPerFlake);
            }
            else if (y < pileTop(col) - 256)
            {
                p.y = int16_t(pileTop(col)); // pushed out of the scene, not through it
                if (p.vy < 0) p.vy = 0;
            }
        }

        // Snow slides off a heap onto a lower neighbour of the same footing,
        // so piles spread out instead of growing into columns.
        void settleSlopes(uint16_t dtMs)
        {
            slideAcc_ += dtMs;
            if (slideAcc_ < 120) return;
            slideAcc_ = 0;
            for (uint8_t x = 0; x < kW; ++x)
                for (int8_t dir = -1; dir <= 1; dir += 2)
                {
                    const auto n = uint8_t(core::wrapX(x + dir));
                    if (surface_[n] != surface_[x]) continue;
                    if (depth_[x] > depth_[n] + 3)
                    {
                        --depth_[x];
                        ++depth_[n];
                    }
                }
        }

        void drawScene(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t k = sceneSeen_ < 3 ? sceneSeen_ : 0;
            flicker_ += uint32_t(dtMs) * 3;
            const uint16_t beam = beam_.advance(dtMs, 300); // lighthouse: one turn in 3.3 s
            const uint8_t window = qadd8(170, scale8(inoise8(uint16_t(flicker_ >> 2), 100), 110));
            for (uint8_t y = 0; y < kH; ++y)
            {
                // Night inside the glass, a little lighter near the ground.
                const CRGB sky(1, 2, uint8_t(16 - y * 3 / 4));
                for (uint8_t x = 0; x < kW; ++x)
                {
                    CRGB c = sky;
                    switch (CORE_READ_BYTE(&kScenes.cell[k][(y * kW) + x]))
                    {
                    case Ground: c = CRGB(50, 55, 75); break; // darker than snow, so drifts show
                    case Wall: c = CRGB(70, 34, 14); break;
                    case Roof: c = CRGB(90, 16, 10); break;
                    case Window: c = CRGB(window, scale8(window, 140), scale8(window, 40)); break;
                    case Door: c = CRGB(30, 14, 6); break;
                    case Spruce: c = CRGB(4, 45, 14); break;
                    case Trunk: c = CRGB(40, 20, 6); break;
                    case Bauble:
                    {
                        // Tree lights: each its own colour, gently twinkling.
                        const uint8_t tw = qadd8(120, scale8(core::isin8(uint8_t((flicker_ >> 6) + x * 50 + y * 30)), 135));
                        c = CHSV(uint8_t(x * 47 + y * 23), 200, tw);
                        break;
                    }
                    case Light:
                        if (k == 2)
                        {
                            // The lamp is brightest when its lens faces us.
                            const int32_t facing = core::icos16(uint16_t(beam + x * 3000));
                            const uint8_t l = uint8_t(60 + (facing > 0 ? (facing * 195) >> 15 : 0));
                            c = CRGB(l, scale8(l, 215), scale8(l, 110));
                        }
                        else
                        {
                            c = CRGB(window, scale8(window, 210), 30); // the star
                        }
                        break;
                    case White: c = CRGB(150, 150, 140); break;
                    case Red: c = CRGB(130, 8, 8); break;
                    case Gallery: c = CRGB(25, 25, 30); break;
                    case Rock: c = CRGB(38, 38, 44); break;
                    default: break;
                    }
                    f.at(x, y) = c;
                }
            }
            if (k == 2)
            {
                // The beam sweeping round, seen side-on: a soft ray to the left
                // or right of the lamp.
                const int32_t side = core::isin16(beam);
                const int32_t reach = (side < 0 ? -side : side) >> 7; // 0..255
                if (reach > 40)
                {
                    const core::Q8 from = side > 0 ? core::q8(10) : core::q8(5);
                    const core::Q8 to = side > 0 ? core::q8(15) : core::q8(0);
                    // The scene's signature: a bright two-pixel fan.
                    const auto a = uint8_t((reach - 40) * 3 / 4);
                    const CRGB ray(a, scale8(a, 220), scale8(a, 120));
                    core::lineWu(f, from, core::q8(12), to, core::q8(12) + 192, ray);
                    core::lineWu(f, from, core::q8(12), to, core::q8(12) - 192, ray);
                }
            }
        }

        void drawSnow(core::Frame& f) const
        {
            const CRGB snow(200, 205, 225);
            for (uint8_t x = 0; x < kW; ++x)
            {
                const uint8_t d = depth_[x];
                for (uint8_t q = 0; q < d; q += 4)
                {
                    const uint8_t y = uint8_t(surface_[x] + q / 4);
                    if (y >= kH) break;
                    const uint8_t part = uint8_t(d - q >= 4 ? 4 : d - q);
                    nblend(f.at(x, y), snow, uint8_t(part * 64 - 1));
                }
            }
        }

        Flake flakes_[kMaxFlakes] = {};
        uint8_t surface_[kW] = {};
        uint8_t depth_[kW] = {};
        uint32_t untilShake_ = 0;
        uint32_t t_ = 0;
        uint32_t flicker_ = 0;
        core::Phase beam_;
        uint32_t lossAcc_ = 0;
        uint16_t slideAcc_ = 0;
        uint16_t untilFlake_ = 0;
        uint8_t energy_ = 0;
        uint8_t sceneSeen_ = 255;
    };
}

REGISTER_EFFECT(SnowGlobe, "Снежный шар", Sky)
