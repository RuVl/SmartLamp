// Host tests for the shared effect helpers: oscillators, anti-aliased drawing,
// whole-frame operations, the polar table and the palette catalogue.
//
// These are building blocks for dozens of effects, so the properties that an
// effect silently relies on are pinned here: a phase does not jump when the
// rate changes, a Wu dot keeps its energy, nothing writes outside the buffer,
// the polar table is symmetric.

#include <unity.h>

#include <FastLED.h>

#include <math.h>
#include <string.h>

#include "core/Noise.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/FrameOps.h"
#include "core/Matrix.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Polar.h"

using namespace core;

namespace {
    constexpr uint16_t kCount = MATRIX_WIDTH * MATRIX_HEIGHT;
    constexpr uint16_t kGuard = 16;
    const CRGB kCanary(1, 2, 3);

    // A frame with canaries either side, wired like the lamp (serpentine), so
    // a helper that indexes the buffer by coordinates instead of through the
    // map gets caught by the mirror and shift tests.
    struct Canvas {
        CRGB pixels[kGuard + kCount + kGuard];
        uint16_t map[kCount];
        Geometry geometry{MATRIX_WIDTH, MATRIX_HEIGHT, MatrixType::Serpentine,
                          Corner::BottomLeft, Direction::Right};

        Canvas() {
            buildIndexMap(map, geometry);
            fill_solid(pixels, kGuard + kCount + kGuard, kCanary);
            frame().clear();
        }

        Frame frame() { return Frame(pixels + kGuard, map, geometry); }

        bool guardsIntact() const {
            for (uint16_t i = 0; i < kGuard; ++i)
                if (pixels[i] != kCanary || pixels[kGuard + kCount + i] != kCanary) return false;
            return true;
        }

        uint32_t sum(uint8_t ch) {
            uint32_t s = 0;
            Frame f = frame();
            for (uint16_t i = 0; i < kCount; ++i) s += f[i].raw[ch];
            return s;
        }

        uint16_t lit() {
            uint16_t n = 0;
            Frame f = frame();
            for (uint16_t i = 0; i < kCount; ++i)
                if (f[i] != CRGB(CRGB::Black)) ++n;
            return n;
        }
    };

    int angleDiff(int a, int b, int full) {
        int d = (a - b) % full;
        if (d > full / 2) d -= full;
        if (d < -full / 2) d += full;
        return d;
    }

    // ---- fixed point ------------------------------------------------------

    void test_isqrt_is_floor_sqrt() {
        const uint32_t samples[] = {0, 1, 2, 3, 4, 15, 16, 17, 99, 100, 65535, 65536,
                                    1000000, 0x3FFFFFFF, 0xFFFFFFFF};
        for (uint32_t v : samples) {
            const uint32_t r = isqrt32(v);
            TEST_ASSERT_TRUE(uint64_t(r) * r <= v);
            TEST_ASSERT_TRUE(uint64_t(r + 1) * (r + 1) > v);
        }
    }

    void test_angle16_tracks_atan2() {
        int worst = 0;
        for (int dy = -40; dy <= 40; dy += 3)
            for (int dx = -40; dx <= 40; dx += 3) {
                if (dx == 0 && dy == 0) continue;
                const double ref = atan2(double(dy), double(dx)) * 65536.0 / (2 * M_PI);
                const int d = angleDiff(angle16(dx, dy), int(lround(ref)) & 0xFFFF, 65536);
                if (abs(d) > worst) worst = abs(d);
            }
        // 0.3 degree is 55 units: a fifth of one step of an 8-bit angle.
        TEST_ASSERT_LESS_THAN_INT(56, worst);
        TEST_ASSERT_EQUAL_UINT16(0, angle16(5, 0));
        TEST_ASSERT_EQUAL_UINT16(16384, angle16(0, 5));
        TEST_ASSERT_EQUAL_UINT16(32768, angle16(-5, 0));
        TEST_ASSERT_EQUAL_UINT16(49152, angle16(0, -5));
        TEST_ASSERT_EQUAL_UINT16(8192, angle16(7, 7));
    }

    void test_hypot_survives_large_inputs() {
        TEST_ASSERT_EQUAL_UINT32(5, hypot32(3, -4));
        TEST_ASSERT_EQUAL_UINT32(q8(5), hypot32(q8(3), q8(4)));
        const uint32_t far = hypot32(3000000, 4000000);
        TEST_ASSERT_UINT32_WITHIN(5000000 / 1000, 5000000, far);
    }

    // ---- oscillators ------------------------------------------------------

    void test_phase_rate_change_does_not_jump() {
        Phase p;
        uint16_t prev = p.get();
        // Slow, then a speed slider yanked to fast and back: every frame moves
        // by exactly what this frame's rate allows, never by a rescale of all
        // the time that has passed.
        const int32_t rates[] = {100, 100, 5000, 5000, -3000, 100};
        for (int32_t rate : rates)
            for (int i = 0; i < 20; ++i) {
                const uint16_t now = p.advance(16, rate);
                const int step = angleDiff(now, prev, 65536);
                const int expected = int(lround(rate * 16 * 65.536 / 1000.0));
                TEST_ASSERT_INT_WITHIN(2, expected, step);
                prev = now;
            }
    }

    void test_phase_one_hz_is_one_cycle_per_second() {
        Phase p;
        for (int i = 0; i < 1000; ++i) p.advance(1, hz(1));
        TEST_ASSERT_INT_WITHIN(2, 0, angleDiff(p.get(), 0, 65536));
        p.set(0);
        for (int i = 0; i < 500; ++i) p.advance(1, hz(1));
        TEST_ASSERT_INT_WITHIN(2, 0, angleDiff(p.get(), 32768, 65536));
        // Uneven frames add up to the same place.
        Phase a, b;
        for (int i = 0; i < 60; ++i) a.advance(17, bpm(90));
        for (int i = 0; i < 30; ++i) { b.advance(5, bpm(90)); b.advance(29, bpm(90)); }
        TEST_ASSERT_INT_WITHIN(2, 0, angleDiff(a.get(), b.get(), 65536));
    }

    void test_wave_shapes() {
        TEST_ASSERT_UINT8_WITHIN(1, 128, wave8(0));
        TEST_ASSERT_UINT8_WITHIN(1, 255, wave8(16384));
        TEST_ASSERT_UINT8_WITHIN(1, 0, wave8(49152));
        TEST_ASSERT_EQUAL_UINT8(0, tri8(0));
        TEST_ASSERT_EQUAL_UINT8(255, tri8(32767));
        TEST_ASSERT_EQUAL_UINT8(0, tri8(65535));
        TEST_ASSERT_EQUAL_UINT8(10, osc8(49152, 10, 200));
        TEST_ASSERT_EQUAL_UINT8(200, osc8(16384, 10, 200));
        TEST_ASSERT_INT_WITHIN(2, q8(15), oscQ8(16384, q8(0), q8(15)));
        TEST_ASSERT_INT_WITHIN(2, q8(0), oscQ8(49152, q8(0), q8(15)));
        TEST_ASSERT_INT_WITHIN(2, q8(3), q8Cos(0, q8(3)));
        TEST_ASSERT_INT_WITHIN(2, q8(-3), q8Sin(49152, q8(3)));
    }

    void test_drift_is_smooth_and_wanders() {
        random16_set_seed(1234);
        Drift d;
        uint16_t prev = d.get();
        uint16_t lo = 65535, hi = 0;
        int worstStep = 0;
        for (int i = 0; i < 6000; ++i) { // 100 s at 60 fps, a new target each second
            const uint16_t v = d.advance(16, 1000);
            worstStep = abs(int(v) - int(prev)) > worstStep ? abs(int(v) - int(prev)) : worstStep;
            if (v < lo) lo = v;
            if (v > hi) hi = v;
            prev = v;
        }
        // A smoothstep over 60 frames never moves more than 1.5/60 of the
        // full range in a frame.
        TEST_ASSERT_LESS_THAN_INT(65536 * 15 / 600 + 64, worstStep);
        TEST_ASSERT_LESS_THAN_UINT16(16384, lo);
        TEST_ASSERT_GREATER_THAN_UINT16(49152, hi);
    }

    // ---- anti-aliased drawing --------------------------------------------

    void test_point_wu_conserves_energy() {
        const CRGB c(200, 100, 7);
        for (Q8 x = q8(3); x < q8(5); x += 37)
            for (Q8 y = q8(6); y < q8(8); y += 41) {
                Canvas cv;
                pointWu(cv.frame(), x, y, c);
                TEST_ASSERT_EQUAL_UINT32(200, cv.sum(0));
                TEST_ASSERT_EQUAL_UINT32(100, cv.sum(1));
                TEST_ASSERT_EQUAL_UINT32(7, cv.sum(2));
                TEST_ASSERT_LESS_OR_EQUAL_UINT16(4, cv.lit());
            }
        // Exactly on a pixel centre: one pixel, the whole colour.
        Canvas cv;
        pointWu(cv.frame(), q8(2), q8(9), c);
        TEST_ASSERT_TRUE(cv.frame().at(2, 9) == c);
        TEST_ASSERT_EQUAL_UINT16(1, cv.lit());
    }

    void test_point_wu_splits_by_distance() {
        Canvas cv;
        pointWu(cv.frame(), q8(4) + 64, q8(4), CRGB(255, 0, 0)); // a quarter to the right
        TEST_ASSERT_UINT8_WITHIN(1, 191, cv.frame().at(4, 4).r);
        TEST_ASSERT_UINT8_WITHIN(1, 64, cv.frame().at(5, 4).r);
    }

    void test_drawing_clips_at_every_edge() {
        Canvas cv;
        Frame f = cv.frame();
        const CRGB w = CRGB::White;
        const Q8 far = q8(1000);
        // Dots straddling and beyond each edge and corner.
        const Q8 coords[] = {-far, q8(-1), -100, -1, 0, 50, q8(15) + 200, q8(16), q8(17), far};
        for (Q8 x : coords)
            for (Q8 y : coords) {
                pointWu(f, x, y, w);
                pointWu(f, x, y, w, Blend::Over);
                discWu(f, x, y, q8(3), w);
                circleWu(f, x, y, q8(5), w, Blend::Max);
                lineWu(f, x, y, q8(7), q8(8), w);
                lineWu(f, x, y, -x, far - y, w);
            }
        plot(f, -1, 0, w);
        plot(f, 0, 16, w);
        plot(f, 16, 16, w);
        TEST_ASSERT_TRUE(cv.guardsIntact());

        // A dot across the joint of the cylinder: half on the last column,
        // half on column 0, none of the light lost.
        Canvas c2;
        pointWu(c2.frame(), q8(15) + 128, q8(3), CRGB(200, 0, 0));
        TEST_ASSERT_EQUAL_UINT32(200, c2.sum(0));
        TEST_ASSERT_EQUAL_UINT8(100, c2.frame().at(15, 3).r);
        TEST_ASSERT_EQUAL_UINT8(100, c2.frame().at(0, 3).r);
        // Nothing off the matrix ends up on the clamped corner pixel.
        Canvas c3;
        pointWu(c3.frame(), q8(40), q8(40), CRGB::White);
        plot(c3.frame(), 99, 99, CRGB::White);
        TEST_ASSERT_EQUAL_UINT16(0, c3.lit());
    }

    void test_line_wu_lights_its_length() {
        // A horizontal line 10 px long across pixel centres: 10 px of light.
        Canvas cv;
        lineWu(cv.frame(), q8(2), q8(5), q8(12), q8(5), CRGB(100, 0, 0));
        TEST_ASSERT_UINT32_WITHIN(3, 1000, cv.sum(0));
        TEST_ASSERT_EQUAL_UINT8(100, cv.frame().at(7, 5).r);
        TEST_ASSERT_EQUAL_UINT8(0, cv.frame().at(7, 6).r);

        // Steep line: one share of light per row, split between two columns.
        Canvas c2;
        lineWu(c2.frame(), q8(3) + 128, q8(1), q8(3) + 128, q8(11), CRGB(0, 200, 0));
        TEST_ASSERT_UINT8_WITHIN(1, 100, c2.frame().at(3, 6).g);
        TEST_ASSERT_UINT8_WITHIN(1, 100, c2.frame().at(4, 6).g);

        // Reversed endpoints draw the same.
        Canvas a, b;
        lineWu(a.frame(), q8(1), q8(2), q8(13) + 77, q8(9) + 31, CRGB::White);
        lineWu(b.frame(), q8(13) + 77, q8(9) + 31, q8(1), q8(2), CRGB::White);
        TEST_ASSERT_EQUAL_MEMORY(a.pixels, b.pixels, sizeof(a.pixels));

        // Zero length draws nothing.
        Canvas c3;
        lineWu(c3.frame(), q8(4), q8(4), q8(4), q8(4), CRGB::White);
        TEST_ASSERT_EQUAL_UINT16(0, c3.lit());
    }

    void test_disc_and_circle_shapes() {
        // A disc of radius 4: area 50 px, with a soft edge.
        Canvas cv;
        discWu(cv.frame(), q8(7.5), q8(7.5), q8(4), CRGB(100, 0, 0));
        TEST_ASSERT_UINT32_WITHIN(100 * 3, 100 * 50, cv.sum(0));
        TEST_ASSERT_EQUAL_UINT8(100, cv.frame().at(7, 7).r);
        TEST_ASSERT_EQUAL_UINT8(0, cv.frame().at(0, 0).r);

        // A ring of radius 5: about 2 * pi * 5 = 31 px, dark in the middle.
        Canvas c2;
        circleWu(c2.frame(), q8(7.5), q8(7.5), q8(5), CRGB(100, 0, 0));
        TEST_ASSERT_UINT32_WITHIN(100 * 4, 100 * 31, c2.sum(0));
        TEST_ASSERT_EQUAL_UINT8(0, c2.frame().at(7, 7).r);
        TEST_ASSERT_EQUAL_UINT8(0, c2.frame().at(0, 0).r);
        // Symmetric about the centre.
        Frame f = c2.frame();
        for (uint8_t y = 0; y < 16; ++y)
            for (uint8_t x = 0; x < 16; ++x) {
                TEST_ASSERT_TRUE(f.at(x, y) == f.at(uint8_t(15 - x), y));
                TEST_ASSERT_TRUE(f.at(x, y) == f.at(y, x));
            }
    }

    void test_leaf_turns_and_wraps() {
        for (const LeafTip tip : {LeafTip::Round, LeafTip::Pointed}) {
            // Lying flat it is longer than tall, stood up the other way round.
            Canvas cv;
            leafWu(cv.frame(), q8(7), q8(7), 0, q8(3), q8(1), CRGB(200, 0, 0), tip);
            TEST_ASSERT_EQUAL_UINT8(200, cv.frame().at(7, 7).r);
            TEST_ASSERT_GREATER_THAN_UINT8(0, cv.frame().at(9, 7).r);
            TEST_ASSERT_EQUAL_UINT8(0, cv.frame().at(7, 9).r);
            Canvas up;
            leafWu(up.frame(), q8(7), q8(7), 64, q8(3), q8(1), CRGB(200, 0, 0), tip);
            TEST_ASSERT_EQUAL_UINT8(0, up.frame().at(9, 7).r);
            TEST_ASSERT_GREATER_THAN_UINT8(0, up.frame().at(7, 9).r);

            // Across the joint it is the same leaf.
            Canvas joint;
            leafWu(joint.frame(), q8(16), q8(7), 0, q8(3), q8(1), CRGB(200, 0, 0), tip);
            for (uint8_t y = 0; y < 16; ++y)
                for (uint8_t x = 0; x < 16; ++x)
                    TEST_ASSERT_TRUE(joint.frame().at(uint8_t((x + 9) & 15), y) == cv.frame().at(x, y));

            // Faded out it leaves the picture alone; any size and place stays
            // in the buffer.
            Canvas wild;
            leafWu(wild.frame(), q8(7), q8(7), 0, q8(3), q8(1), CRGB::White, tip, Blend::Over, 0);
            TEST_ASSERT_EQUAL_UINT16(0, wild.lit());
            for (int v = -40; v <= 40; v += 5)
                leafWu(wild.frame(), q8(v), q8(-v), uint8_t(v * 3), q8(v), q8(40 - v), CRGB::White, tip);
            TEST_ASSERT_TRUE(wild.guardsIntact());
        }
    }

    void test_blend_modes() {
        Canvas cv;
        Frame f = cv.frame();
        f.at(1, 1) = CRGB(100, 100, 100);
        plot(f, 1, 1, CRGB(200, 50, 0), Blend::Add);
        TEST_ASSERT_TRUE(f.at(1, 1) == CRGB(255, 150, 100));
        f.at(1, 1) = CRGB(100, 100, 100);
        plot(f, 1, 1, CRGB(200, 50, 0), Blend::Max);
        TEST_ASSERT_TRUE(f.at(1, 1) == CRGB(200, 100, 100));
        f.at(1, 1) = CRGB(100, 100, 100);
        plot(f, 1, 1, CRGB(200, 50, 0), Blend::Over);
        TEST_ASSERT_TRUE(f.at(1, 1) == CRGB(200, 50, 0));
        f.at(1, 1) = CRGB(100, 100, 100);
        plot(f, 1, 1, CRGB(200, 0, 0), Blend::Over, 128);
        TEST_ASSERT_UINT8_WITHIN(1, 150, f.at(1, 1).r);
        TEST_ASSERT_UINT8_WITHIN(1, 50, f.at(1, 1).g);
    }

    // ---- frame operations -------------------------------------------------

    void test_blur_spreads_but_stays_in_buffer() {
        Canvas cv;
        Frame f = cv.frame();
        f.fill(CRGB::White); // worst case: everything at full scale
        for (int i = 0; i < 50; ++i) blur2d(f, 255);
        TEST_ASSERT_TRUE(cv.guardsIntact());

        Canvas c2;
        Frame g = c2.frame();
        g.at(8, 8) = CRGB(0, 0, 255);
        blur2d(g, 128);
        TEST_ASSERT_TRUE(g.at(8, 8).b < 255);
        TEST_ASSERT_TRUE(g.at(7, 8).b > 0);
        TEST_ASSERT_TRUE(g.at(8, 9).b > 0);
        TEST_ASSERT_TRUE(g.at(9, 9).b > 0);
        TEST_ASSERT_LESS_OR_EQUAL_UINT32(255, c2.sum(2));
        TEST_ASSERT_GREATER_THAN_UINT32(255 - 16, c2.sum(2));
        // Rows are rings round the lamp: light crosses the joint. Columns are
        // not: light that leaves over the bottom is lost, never wrapped to the top.
        Canvas c3;
        c3.frame().at(0, 0) = CRGB(0, 0, 255);
        blur2d(c3.frame(), 128);
        TEST_ASSERT_TRUE(c3.frame().at(15, 0).b > 0);
        TEST_ASSERT_EQUAL_UINT8(c3.frame().at(1, 0).b, c3.frame().at(15, 0).b);
        TEST_ASSERT_EQUAL_UINT8(0, c3.frame().at(0, 15).b);
        TEST_ASSERT_TRUE(cv.guardsIntact() && c2.guardsIntact() && c3.guardsIntact());
    }

    void test_shift_moves_and_wraps() {
        Canvas cv;
        Frame f = cv.frame();
        f.at(15, 3) = CRGB::Red;
        f.at(4, 0) = CRGB::Blue;
        shift(f, 1, 1, true);
        TEST_ASSERT_TRUE(f.at(0, 4) == CRGB(CRGB::Red));
        TEST_ASSERT_TRUE(f.at(5, 1) == CRGB(CRGB::Blue));
        TEST_ASSERT_EQUAL_UINT16(2, cv.lit());

        shift(f, -1, 0, false); // red at x=0 falls off the left edge
        TEST_ASSERT_TRUE(f.at(4, 1) == CRGB(CRGB::Blue));
        TEST_ASSERT_EQUAL_UINT16(1, cv.lit());

        shift(f, 0, -3, true); // y 1 -> -2 -> 14
        TEST_ASSERT_TRUE(f.at(4, 14) == CRGB(CRGB::Blue));
        TEST_ASSERT_TRUE(cv.guardsIntact());
    }

    void test_shift_row_subpixel() {
        Canvas cv;
        Frame f = cv.frame();
        f.at(5, 2) = CRGB(200, 0, 0);
        shiftRow(f, 2, 64); // a quarter pixel right
        TEST_ASSERT_EQUAL_UINT8(150, f.at(5, 2).r);
        TEST_ASSERT_EQUAL_UINT8(50, f.at(6, 2).r);
        shiftRow(f, 2, q8(-20)); // off the left, no wrap
        TEST_ASSERT_EQUAL_UINT16(0, cv.lit());
        f.at(3, 7) = CRGB(0, 100, 0);
        shiftColumn(f, 3, q8(-8) - 128, true); // 8.5 px down, wrapped
        TEST_ASSERT_EQUAL_UINT8(50, f.at(3, 14).g);
        TEST_ASSERT_EQUAL_UINT8(50, f.at(3, 15).g);
        TEST_ASSERT_TRUE(cv.guardsIntact());
    }

    void test_mirrors() {
        Canvas cv;
        Frame f = cv.frame();
        f.at(2, 3) = CRGB::Red;
        mirrorQuad(f);
        TEST_ASSERT_TRUE(f.at(13, 3) == CRGB(CRGB::Red));
        TEST_ASSERT_TRUE(f.at(2, 12) == CRGB(CRGB::Red));
        TEST_ASSERT_TRUE(f.at(13, 12) == CRGB(CRGB::Red));
        TEST_ASSERT_EQUAL_UINT16(4, cv.lit());

        Canvas c2;
        Frame g = c2.frame();
        g.at(5, 1) = CRGB::Green; // below the diagonal
        mirrorDiagonal(g);
        mirrorQuad(g);
        TEST_ASSERT_EQUAL_UINT16(8, c2.lit()); // eight-way kaleidoscope
        TEST_ASSERT_TRUE(g.at(1, 5) == CRGB(CRGB::Green));
        TEST_ASSERT_TRUE(g.at(14, 10) == CRGB(CRGB::Green));
        TEST_ASSERT_TRUE(cv.guardsIntact() && c2.guardsIntact());
    }

    void test_dt_fade_matches_frame_rate() {
        TEST_ASSERT_EQUAL_UINT8(0, dtFade(16, 0));
        TEST_ASSERT_UINT8_WITHIN(1, 32, dtFade(17, 32));
        TEST_ASSERT_UINT8_WITHIN(1, 1, dtFade(16, 1));
        // Two frames' worth at once fades like two frames in a row.
        const double keep = (256 - 40) / 256.0;
        TEST_ASSERT_UINT8_WITHIN(2, uint8_t(256 * (1 - keep * keep)), dtFade(33, 40));
        TEST_ASSERT_EQUAL_UINT8(255, dtFade(2000, 40));
        // Monotonic in dt.
        uint8_t prev = 0;
        for (uint16_t dt = 1; dt < 300; ++dt) {
            const uint8_t a = dtFade(dt, 20);
            TEST_ASSERT_TRUE(a >= prev);
            prev = a;
        }
    }

    // ---- polar ------------------------------------------------------------

    void test_polar_table_is_symmetric() {
        const uint8_t w = kPolarWidth;
        const uint8_t h = kPolarHeight;
        for (uint8_t y = 0; y < h; ++y)
            for (uint8_t x = 0; x < w; ++x) {
                const uint8_t a = polarAngle(x, y);
                const uint8_t r = polarRadius(x, y);
                const uint8_t mx = uint8_t(w - 1 - x);
                const uint8_t my = uint8_t(h - 1 - y);
                TEST_ASSERT_EQUAL_UINT8(r, polarRadius(mx, y));
                TEST_ASSERT_EQUAL_UINT8(r, polarRadius(x, my));
                TEST_ASSERT_EQUAL_UINT8(r, polarRadius(y, x));
                // Mirror left-right: a -> 128 - a; up-down: a -> -a.
                TEST_ASSERT_INT_WITHIN(1, 0, angleDiff(polarAngle(mx, y), uint8_t(128 - a), 256));
                TEST_ASSERT_INT_WITHIN(1, 0, angleDiff(polarAngle(x, my), uint8_t(-a), 256));
                // Against float atan2/hypot about (7.5, 7.5).
                const double dx = x - (w - 1) / 2.0;
                const double dy = y - (h - 1) / 2.0;
                const double ra = atan2(dy, dx) * 256 / (2 * M_PI);
                TEST_ASSERT_INT_WITHIN(1, 0, angleDiff(a, int(lround(ra)) & 0xFF, 256));
                TEST_ASSERT_INT_WITHIN(1, int(lround(sqrt(dx * dx + dy * dy) * 16)), r);
            }
        TEST_ASSERT_EQUAL_UINT8(11, polarRadius(7, 7));
        TEST_ASSERT_EQUAL_UINT8(170, polarRadius(0, 0));
        TEST_ASSERT_EQUAL_UINT8(32, polarAngle(15, 15)); // up-right diagonal
        TEST_ASSERT_EQUAL_UINT8(96, polarAngle(0, 15)); // up-left
    }

    // ---- palettes ---------------------------------------------------------

    void test_palette_catalogue_matches_options() {
        uint8_t names = 1;
        for (const char* p = kPaletteOptions; *p != 0; ++p)
            if (*p == ';') ++names;
        TEST_ASSERT_EQUAL_UINT8(kPaletteCount, names);
        // Rings of colours of much the same light: no hole and no flash from
        // one index to the next. Light as the strip gives it, per mille.
        for (uint8_t i = 0; i < kPaletteCount; ++i) {
            const PaletteRef p = palette(i);
            TEST_ASSERT_TRUE(p.cyclic);
            uint32_t lo = 1000, hi = 0;
            for (uint16_t k = 0; k < 256; ++k) {
                const CRGB c = p(uint8_t(k));
                const uint32_t light = (250u * c.r + 636u * c.g + 114u * c.b) / 255;
                if (light < lo) lo = light;
                if (light > hi) hi = light;
            }
            if (i == 1) continue; // «Вечеринка» is FastLED's, kept as it is
            TEST_ASSERT_GREATER_THAN_UINT32(110, lo);
            TEST_ASSERT_LESS_THAN_UINT32(5 * lo, hi);
        }
        // Out of range falls back to the first.
        TEST_ASSERT_EQUAL_PTR(palette(0).entries, palette(200).entries);
        for (uint8_t i = 0; i < kPaletteCount; ++i) TEST_ASSERT_NOT_NULL(palette(i).entries);
    }
}

// FastLED's own answer here is 255 between two neighbours at 0.
static void test_noise_does_not_wrap_at_its_darkest() {
    TEST_ASSERT_EQUAL_UINT8(0, core::noise8(7553, 2183));
    TEST_ASSERT_EQUAL_UINT8(0, core::noise8(7554, 2183));
    for (uint32_t i = 0; i < 200000; ++i) {
        const auto x = uint16_t(i * 7919), y = uint16_t(i * 104729 >> 3);
        const uint8_t a = core::noise8(x, y), b = core::noise8(uint16_t(x + 1), y);
        TEST_ASSERT_TRUE(a > b ? a - b < 40 : b - a < 40);
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_isqrt_is_floor_sqrt);
    RUN_TEST(test_angle16_tracks_atan2);
    RUN_TEST(test_hypot_survives_large_inputs);
    RUN_TEST(test_phase_rate_change_does_not_jump);
    RUN_TEST(test_phase_one_hz_is_one_cycle_per_second);
    RUN_TEST(test_wave_shapes);
    RUN_TEST(test_drift_is_smooth_and_wanders);
    RUN_TEST(test_point_wu_conserves_energy);
    RUN_TEST(test_point_wu_splits_by_distance);
    RUN_TEST(test_drawing_clips_at_every_edge);
    RUN_TEST(test_line_wu_lights_its_length);
    RUN_TEST(test_disc_and_circle_shapes);
    RUN_TEST(test_leaf_turns_and_wraps);
    RUN_TEST(test_blend_modes);
    RUN_TEST(test_blur_spreads_but_stays_in_buffer);
    RUN_TEST(test_shift_moves_and_wraps);
    RUN_TEST(test_shift_row_subpixel);
    RUN_TEST(test_mirrors);
    RUN_TEST(test_noise_does_not_wrap_at_its_darkest);
    RUN_TEST(test_dt_fade_matches_frame_rate);
    RUN_TEST(test_polar_table_is_symmetric);
    RUN_TEST(test_palette_catalogue_matches_options);
    return UNITY_END();
}
