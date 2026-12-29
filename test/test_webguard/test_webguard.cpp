// Host tests for the rules that keep other sites' requests away from the lamp
// (src/net/WebGuard.h).

#include <unity.h>

#include "net/WebGuard.h"

using namespace net::guard;

void setUp() {}
void tearDown() {}

void test_the_lamp_by_address_or_home_name()
{
    TEST_ASSERT_TRUE(homeHost("192.168.31.219"));
    TEST_ASSERT_TRUE(homeHost("192.168.31.219:8080"));
    TEST_ASSERT_TRUE(homeHost("localhost:8266"));
    TEST_ASSERT_TRUE(homeHost("lamp"));
    TEST_ASSERT_TRUE(homeHost("lamp.local"));
    TEST_ASSERT_TRUE(homeHost("Lamp.LAN"));
    TEST_ASSERT_TRUE(homeHost("lamp.home.arpa."));
}

void test_a_name_from_the_internet_is_refused()
{
    TEST_ASSERT_FALSE(homeHost("evil.example"));
    TEST_ASSERT_FALSE(homeHost("192.168.31.219.evil.example"));
    TEST_ASSERT_FALSE(homeHost("lamp.local.evil.example"));
    TEST_ASSERT_FALSE(homeHost("evil.example:80"));
    TEST_ASSERT_FALSE(homeHost("notlocal.xlan"));
    TEST_ASSERT_FALSE(homeHost(".lan"));
    TEST_ASSERT_FALSE(homeHost(""));
}

void test_same_site()
{
    TEST_ASSERT_TRUE(sameSite("http://192.168.31.219", "192.168.31.219"));
    TEST_ASSERT_TRUE(sameSite("http://192.168.31.219/store?url=x", "192.168.31.219"));
    TEST_ASSERT_TRUE(sameSite("http://Lamp.local:8080/", "lamp.local:8080"));
}

void test_other_sites()
{
    TEST_ASSERT_FALSE(sameSite("https://ruvl.github.io", "192.168.31.219"));
    TEST_ASSERT_FALSE(sameSite("http://192.168.31.21", "192.168.31.219"));
    TEST_ASSERT_FALSE(sameSite("http://192.168.31.219:81", "192.168.31.219"));
    TEST_ASSERT_FALSE(sameSite("http://192.168.31.219.evil.example/", "192.168.31.219"));
    TEST_ASSERT_FALSE(sameSite("http://evil.example/http://192.168.31.219/", "192.168.31.219"));
    TEST_ASSERT_FALSE(sameSite("null", "192.168.31.219"));
    TEST_ASSERT_FALSE(sameSite("", "192.168.31.219"));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_the_lamp_by_address_or_home_name);
    RUN_TEST(test_a_name_from_the_internet_is_refused);
    RUN_TEST(test_same_site);
    RUN_TEST(test_other_sites);
    return UNITY_END();
}
