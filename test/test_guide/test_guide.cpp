// Host tests for the pictures of the first start (app/Guide.h): which scene
// follows which, and that nothing leaves the frame whatever the network is
// called.

#include <unity.h>

#include <initializer_list>
#include <vector>

#include "app/Guide.h"

using app::Guide;
using app::Scene;

void setUp() {}
void tearDown() {}

namespace
{
    struct Screen
    {
        static constexpr uint16_t kCount = 256;
        // Guard pixels on both ends.
        std::vector<CRGB> px = std::vector<CRGB>(kCount + 16, CRGB(1, 2, 3));
        core::Geometry geometry{};
        uint16_t map[kCount];
        core::Frame frame{px.data() + 8, map, geometry};

        Screen() { core::buildIndexMap(map, geometry); }

        [[nodiscard]] bool dark() const
        {
            for (size_t i = 8; i < px.size() - 8; ++i)
                if (px[i]) return false;
            return true;
        }

        void check() const
        {
            for (size_t i = 0; i < 8; ++i)
            {
                TEST_ASSERT_TRUE(px[i] == CRGB(1, 2, 3));
                TEST_ASSERT_TRUE(px[px.size() - 1 - i] == CRGB(1, 2, 3));
            }
        }
    };

    // Renders up to `ms`; returns the time until it was over, 0 if it is not.
    uint32_t play(Guide& g, Screen& s, uint32_t ms)
    {
        for (uint32_t t = 16; t <= ms; t += 16)
        {
            if (!g.render(s.frame, 16)) return t;
            s.check();
        }
        return 0;
    }
}

void test_the_password_stays_until_replaced()
{
    Guide g;
    Screen s;
    g.show(Scene::Setup, "k7mt ax3w hdfk");
    TEST_ASSERT_EQUAL_UINT32(0, play(g, s, 10 * 60 * 1000));
    TEST_ASSERT_TRUE(g.scene() == Scene::Setup);
}

// The network's name is not on the matrix: whatever is lit while a new lamp
// waits comes from the password alone, in its own colour.
void test_only_the_password_is_shown()
{
    Guide g;
    Screen s;
    g.show(Scene::Setup, "k7mt ax3w hdfk");
    for (uint32_t t = 0; t < 60000; t += 16)
    {
        g.render(s.frame, 16);
        for (size_t i = 8; i < s.px.size() - 8; ++i) TEST_ASSERT_TRUE(s.px[i].b >= s.px[i].r);
    }
}

void test_after_a_mistake_the_password_comes_back()
{
    for (Scene bad : {Scene::BadPassword, Scene::NotFound, Scene::NoAnswer})
    {
        Guide g;
        Screen s;
        g.show(Scene::Setup, "k7mt ax3w hdfk");
        play(g, s, 3000);
        g.show(Scene::Connecting);
        TEST_ASSERT_EQUAL_UINT32(0, play(g, s, 60000));
        TEST_ASSERT_TRUE(g.scene() == Scene::Connecting);
        g.show(bad);
        TEST_ASSERT_EQUAL_UINT32(0, play(g, s, 60000));
        TEST_ASSERT_TRUE(g.scene() == Scene::Setup);
    }
}

void test_the_address_is_shown_and_then_the_lamp_shines()
{
    Guide g;
    Screen s;
    g.show(Scene::Setup, "k7mt ax3w hdfk");
    g.show(Scene::Connected, "lamp-a4f2.local", "192.168.100.157");
    const uint32_t over = play(g, s, 10 * 60 * 1000);
    TEST_ASSERT_GREATER_THAN(20000, over); // long enough to be written down
    TEST_ASSERT_LESS_THAN(120000, over);
}

void test_a_lone_message_ends()
{
    Guide g;
    Screen s;
    g.show(Scene::NoAnswer);
    TEST_ASSERT_GREATER_THAN(0, play(g, s, 120000));
}

void test_any_name_stays_in_the_frame()
{
    Guide g;
    Screen s;
    char name[32 + 7], pass[64];
    memset(name, 'W', 32), strcpy(name + 32, ".local");
    memset(pass, 'W', 63), pass[63] = 0;
    g.show(Scene::Connected, name, "192.168.100.157");
    play(g, s, 200000);
    g.show(Scene::Setup, pass);
    play(g, s, 200000);
    g.show(Scene::Setup, "\xD0\x9B\xD0\xFF\xFE"); // cut and broken UTF-8
    play(g, s, 60000);
    g.show(Scene::Setup, "");
    play(g, s, 60000);
    TEST_ASSERT_FALSE(s.dark());
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_the_password_stays_until_replaced);
    RUN_TEST(test_only_the_password_is_shown);
    RUN_TEST(test_after_a_mistake_the_password_comes_back);
    RUN_TEST(test_the_address_is_shown_and_then_the_lamp_shines);
    RUN_TEST(test_a_lone_message_ends);
    RUN_TEST(test_any_name_stays_in_the_frame);
    return UNITY_END();
}
