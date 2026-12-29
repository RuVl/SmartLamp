// Host tests for the pictures of the first start (app/Guide.h): which scene
// follows which, and that nothing leaves the frame whatever the network is
// called.

#include <unity.h>

#include <initializer_list>
#include <vector>

#include "app/Guide.cpp" // the native build compiles core/ and effects/ only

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
    g.show(Scene::Setup, "lamp-a4f2", "k7mtax3w");
    TEST_ASSERT_EQUAL_UINT32(0, play(g, s, 10 * 60 * 1000));
    TEST_ASSERT_TRUE(g.scene() == Scene::Setup);
}

void test_after_a_mistake_the_password_comes_back()
{
    for (Scene bad : {Scene::BadPassword, Scene::NotFound, Scene::NoAnswer})
    {
        Guide g;
        Screen s;
        g.show(Scene::Setup, "lamp-a4f2", "k7mtax3w");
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
    g.show(Scene::Setup, "lamp-a4f2", "k7mtax3w");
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
    char ssid[33], pass[64];
    memset(ssid, 'W', 32), ssid[32] = 0;
    memset(pass, 'W', 63), pass[63] = 0;
    g.show(Scene::Setup, ssid, pass);
    play(g, s, 200000);
    g.show(Scene::Setup, "\xD0\x9B\xD0", "\xFF\xFE"); // cut and broken UTF-8
    play(g, s, 60000);
    g.show(Scene::Setup, "", "");
    play(g, s, 60000);
    TEST_ASSERT_FALSE(s.dark());
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_the_password_stays_until_replaced);
    RUN_TEST(test_after_a_mistake_the_password_comes_back);
    RUN_TEST(test_the_address_is_shown_and_then_the_lamp_shines);
    RUN_TEST(test_a_lone_message_ends);
    RUN_TEST(test_any_name_stays_in_the_frame);
    return UNITY_END();
}
