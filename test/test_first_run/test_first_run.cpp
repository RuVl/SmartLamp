// Host tests for what decides whose password the lamp uses (net/FirstRun.h),
// the count of quick power-ons (hal/PowerLog.h), the list of networks
// (net/NetList.h) and the answer to "<name>.local" (net/MdnsAnswer.h).

#include <unity.h>

#include <initializer_list>

#include <string>
#include <vector>

#include "hal/PowerLog.h"
#include "net/FirstRun.h"
#include "net/MdnsAnswer.h"
#include "net/NetList.h"

using namespace net;

void setUp() {}
void tearDown() {}

namespace
{
    uint32_t g_seed = 1;
    uint32_t xorshift()
    {
        g_seed ^= g_seed << 13;
        g_seed ^= g_seed >> 17;
        g_seed ^= g_seed << 5;
        return g_seed;
    }

    struct Ram
    {
        std::vector<uint32_t> w = std::vector<uint32_t>(1024, 0x12345678); // somebody else's data
        int erased = 0;
        uint32_t read(uint16_t i) { return w.at(i); }
        void write(uint16_t i, uint32_t v)
        {
            TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, w.at(i)); // flash: once per erase
            w[i] = v;
        }
        void erase()
        {
            ++erased;
            w.assign(1024, 0xFFFFFFFF);
        }
    };

    // One time in the socket; stays on if `stays`.
    uint8_t plug(Ram& ram, bool stays, bool power = true)
    {
        hal::PowerLog<Ram> log(ram);
        const uint8_t n = log.started(power);
        if (stays) log.stayedOn();
        return n;
    }

    std::vector<uint8_t> question(std::initializer_list<const char*> labels, uint8_t type = 1)
    {
        std::vector<uint8_t> p = {0x12, 0x34, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
        for (const char* l : labels)
        {
            p.push_back(uint8_t(strlen(l)));
            p.insert(p.end(), l, l + strlen(l));
        }
        for (uint8_t b : {uint8_t(0), uint8_t(0), type, uint8_t(0), uint8_t(1)}) p.push_back(b);
        return p;
    }

    const char* const kHosts[] = {"lamp-a4f2", "smartlamp"};
    const uint8_t kIp[4] = {192, 168, 1, 50};

    size_t ask(const std::vector<uint8_t>& p, uint8_t* out, bool legacy = false)
    {
        return mdns::answer(p.data(), p.size(), kHosts, 2, kIp, legacy, out);
    }
}

// ---- the password ----

void test_a_lamp_in_use_never_gets_a_new_password()
{
    using firstrun::Lamp;
    TEST_ASSERT_TRUE(firstrun::judge(true, false) == Lamp::New);
    TEST_ASSERT_TRUE(firstrun::judge(false, false) == Lamp::Used);
    TEST_ASSERT_TRUE(firstrun::judge(false, true) == Lamp::Known);
    // Cannot happen, and must still not overwrite.
    TEST_ASSERT_TRUE(firstrun::judge(true, true) == Lamp::Known);
}

void test_a_used_lamp_keeps_what_its_old_firmware_used()
{
    TEST_ASSERT_EQUAL_STRING("owners-own", firstrun::keptPassword("owners-own", "smartlamp"));
    TEST_ASSERT_EQUAL_STRING("smartlamp", firstrun::keptPassword("", "smartlamp"));
    TEST_ASSERT_EQUAL_STRING("smartlamp", firstrun::keptPassword(nullptr, "smartlamp"));
    TEST_ASSERT_EQUAL_STRING("smartlamp", firstrun::keptPassword("short", "smartlamp"));
}

void test_made_passwords_are_typeable_and_differ()
{
    std::string seen;
    int used[256] = {};
    for (int i = 0; i < 3000; ++i)
    {
        char p[firstrun::kPasswordLength + 1];
        memset(p, 'Z', sizeof(p));
        firstrun::makePassword(p, xorshift);
        TEST_ASSERT_EQUAL(12, strlen(p));
        TEST_ASSERT_TRUE(firstrun::validPassword(p));
        for (const char* c = p; *c; ++c)
        {
            TEST_ASSERT_NOT_NULL(strchr(firstrun::kLetters, *c));
            TEST_ASSERT_NULL(strchr("0o1li5s6b8B9gqruvceznjOI", *c));
            ++used[uint8_t(*c)];
        }
        TEST_ASSERT_TRUE(seen != p);
        seen = p;
    }
    // Evenly: 36000 letters over 15.
    for (const char* c = firstrun::kLetters; *c; ++c)
    {
        TEST_ASSERT_GREATER_THAN(2200, used[uint8_t(*c)]);
        TEST_ASSERT_LESS_THAN(2600, used[uint8_t(*c)]);
    }
}

void test_a_stuck_generator_byte_is_skipped()
{
    int n = 0;
    char p[firstrun::kPasswordLength + 1];
    firstrun::makePassword(p, [&n] { return ++n < 5 ? 0xFFFFFFFFu : 0u; });
    TEST_ASSERT_EQUAL_STRING("aaaaaaaaaaaa", p);
}

void test_only_a_made_password_is_shown_in_groups()
{
    char out[64 + firstrun::kPasswordLength / firstrun::kGroup];
    const auto shown = [&out](const char* p) { firstrun::grouped(out, p); return out; };
    TEST_ASSERT_EQUAL_STRING("k7mt ax3w hdfk", shown("k7mtax3whdfk"));
    TEST_ASSERT_EQUAL_STRING("owners-owner", shown("owners-owner"));
    TEST_ASSERT_EQUAL_STRING("k7mtax3w", shown("k7mtax3w"));
    TEST_ASSERT_EQUAL_STRING("smartlamp", shown("smartlamp"));
    TEST_ASSERT_EQUAL_STRING("", shown(""));
    const std::string longest(63, 'k');
    TEST_ASSERT_EQUAL_STRING(longest.c_str(), shown(longest.c_str()));
}

void test_ota_never_listens_behind_the_public_password()
{
    TEST_ASSERT_EQUAL_STRING("mine-own", firstrun::otaPassword("mine-own", "k7mtax3w"));
    TEST_ASSERT_EQUAL_STRING("k7mtax3w", firstrun::otaPassword("smartlamp", "k7mtax3w"));
    TEST_ASSERT_EQUAL_STRING("k7mtax3w", firstrun::otaPassword("", "k7mtax3w"));
    TEST_ASSERT_NULL(firstrun::otaPassword("smartlamp", "smartlamp"));
    TEST_ASSERT_NULL(firstrun::otaPassword("", ""));
    TEST_ASSERT_TRUE(firstrun::isPublic("smartlamp"));
    TEST_ASSERT_FALSE(firstrun::isPublic("mine-own"));
    TEST_ASSERT_FALSE(firstrun::isPublic("")); // no password: the builder's wish
}

void test_a_time_limit_set_in_the_middle_of_a_round_holds()
{
    firstrun::Until u;
    TEST_ASSERT_FALSE(u.active(0));
    for (uint32_t start : {1000u, 0xFFFFFFF0u}) // the clock wraps, too
    {
        u.set(start, 120000);
        TEST_ASSERT_TRUE(u.active(start - 700)); // the round had begun earlier
        TEST_ASSERT_TRUE(u.active(start));
        TEST_ASSERT_TRUE(u.active(start + 119999));
        TEST_ASSERT_FALSE(u.active(start + 120000));
    }
}

// ---- power-ons in a row ----

void test_five_quick_power_ons_are_counted()
{
    Ram ram;
    for (uint8_t i = 1; i <= 5; ++i) TEST_ASSERT_EQUAL(i, plug(ram, false));
}

void test_ordinary_use_never_adds_up()
{
    Ram ram;
    for (int day = 0; day < 5000; ++day) TEST_ASSERT_EQUAL(1, plug(ram, true));
    TEST_ASSERT_LESS_THAN(12, ram.erased);

    // A flickering supply, then an evening of light: starts over.
    for (int i = 0; i < 3; ++i) plug(ram, false);
    TEST_ASSERT_EQUAL(4, plug(ram, true));
    TEST_ASSERT_EQUAL(1, plug(ram, false));
}

void test_crashes_and_restarts_do_not_count()
{
    Ram ram;
    TEST_ASSERT_EQUAL(1, plug(ram, false));
    for (int i = 0; i < 20; ++i) TEST_ASSERT_EQUAL(0, plug(ram, false, false));
    TEST_ASSERT_EQUAL(2, plug(ram, false));
    // But a restart that then stays on ends the run.
    TEST_ASSERT_EQUAL(0, plug(ram, true, false));
    TEST_ASSERT_EQUAL(1, plug(ram, false));
}

void test_the_count_survives_a_full_sector_and_torn_marks()
{
    for (uint16_t before = 1000; before < 1030; ++before)
    {
        Ram ram;
        for (uint16_t i = 0; i < before / 2; ++i) plug(ram, true);
        for (uint8_t i = 1; i <= 5; ++i) TEST_ASSERT_EQUAL(i, plug(ram, false));
    }
    Ram ram;
    plug(ram, true);
    ram.w[3] = 0x4F4EFFFF; // the plug was pulled while the mark was written
    TEST_ASSERT_EQUAL(2, plug(ram, false));
}

// ---- erase everything ----

void test_a_wipe_is_asked_for_by_one_word()
{
    using W = hal::Wipe<Ram>;
    Ram ram; // somebody else's data, the magic word among it
    ram.w[1023] = W::kWanted;
    TEST_ASSERT_FALSE(W::wanted(ram));
    TEST_ASSERT_TRUE(W::request(ram));
    TEST_ASSERT_TRUE(W::wanted(ram));
    ram.erase(); // done
    TEST_ASSERT_FALSE(W::wanted(ram));

    // Beside the log of power-ons, which goes on.
    plug(ram, true);
    plug(ram, false);
    TEST_ASSERT_TRUE(W::request(ram));
    TEST_ASSERT_EQUAL(2, plug(ram, false));

    // The plug was pulled while the word was written: not a request, and it
    // can be asked for again.
    ram.erase();
    plug(ram, true);
    ram.w[1023] = W::kWanted | 0xFFFF0000;
    TEST_ASSERT_FALSE(W::wanted(ram));
    TEST_ASSERT_TRUE(W::request(ram));
}

void test_the_log_never_looks_like_a_wipe()
{
    Ram ram;
    for (int i = 0; i < 6000; ++i)
    {
        plug(ram, i % 3 != 0);
        TEST_ASSERT_EQUAL_HEX32(hal::PowerLog<Ram>::kFree, ram.w[1023]);
    }
}

// ---- networks ----

void test_networks_are_sorted_and_listed_once()
{
    NetList list;
    list.add("Weak", 4, -85, true);
    list.add("Home", 4, -75, true);
    list.add("Cafe", 4, -50, false);
    list.add("Home", 4, -40, true); // the second access point of the same network
    list.add("Home", 4, -90, true);
    list.add("", 0, -10, true); // hidden
    TEST_ASSERT_EQUAL(3, list.count());
    std::string s;
    list.json([&s](char c) { s += c; });
    TEST_ASSERT_EQUAL_STRING("[[\"Home\",4,1],[\"Cafe\",4,0],[\"Weak\",1,1]]", s.c_str());
}

void test_a_crowded_house_keeps_the_strongest()
{
    NetList list;
    for (int i = 0; i < 40; ++i)
    {
        const std::string n = "net" + std::to_string(i);
        list.add(n.c_str(), uint8_t(n.size()), int8_t(-90 + (i * 7) % 40), true);
    }
    TEST_ASSERT_EQUAL(NetList::kMax, list.count());
    for (uint8_t i = 1; i < list.count(); ++i) TEST_ASSERT_TRUE(list.rssi(i - 1) >= list.rssi(i));
    TEST_ASSERT_EQUAL(-51, list.rssi(0));
    TEST_ASSERT_EQUAL(-62, list.rssi(NetList::kMax - 1));
}

void test_hostile_names_stay_inside_the_json()
{
    NetList list;
    const char evil[] = "a\"],\\\n";
    list.add(evil, sizeof(evil) - 1, -50, true);
    char full[32];
    memset(full, 'x', sizeof(full)); // 32 bytes, no terminator
    list.add(full, 32, -51, true);
    std::string s;
    list.json([&s](char c) { s += c; });
    TEST_ASSERT_EQUAL_STRING(("[[\"a\\\"],\\\\\\u000a\",4,1],[\"" + std::string(32, 'x') + "\",4,1]]").c_str(), s.c_str());
}

// ---- the lamp by name ----

void test_the_lamp_answers_to_its_names()
{
    uint8_t out[mdns::kMaxReply];
    for (auto labels : {std::initializer_list<const char*>{"lamp-a4f2", "local"}, {"SmartLamp", "LOCAL"}})
    {
        const auto q = question(labels);
        const size_t n = ask(q, out);
        TEST_ASSERT_EQUAL(q.size() + 10, n);
        TEST_ASSERT_EQUAL_HEX8(0x84, out[2]);
        TEST_ASSERT_EQUAL(0, out[0]);
        TEST_ASSERT_EQUAL_MEMORY(kIp, out + n - 4, 4);
        TEST_ASSERT_LESS_OR_EQUAL(sizeof(out), n);
    }
}

void test_an_ordinary_resolver_gets_its_question_back()
{
    uint8_t out[mdns::kMaxReply];
    const auto q = question({"lamp-a4f2", "local"});
    const size_t n = ask(q, out, true);
    TEST_ASSERT_EQUAL(q.size() + 16, n);
    TEST_ASSERT_EQUAL_MEMORY(q.data(), out, 2);
    TEST_ASSERT_EQUAL_MEMORY(q.data() + 12, out + 12, q.size() - 12);
}

void test_everybody_elses_questions_are_left_alone()
{
    uint8_t out[mdns::kMaxReply];
    TEST_ASSERT_EQUAL(0, ask(question({"printer", "local"}), out));
    TEST_ASSERT_EQUAL(0, ask(question({"lamp-a4f2", "home"}), out));
    TEST_ASSERT_EQUAL(0, ask(question({"lamp-a4f2", "local", "x"}), out));
    TEST_ASSERT_EQUAL(0, ask(question({"lamp-a4f2", "local"}, 28), out)); // AAAA
    auto reply = question({"lamp-a4f2", "local"});
    reply[2] = 0x84;
    TEST_ASSERT_EQUAL(0, ask(reply, out));
}

void test_our_question_is_found_behind_another()
{
    auto p = question({"_http", "_tcp", "local"}, 12);
    const auto q = question({"lamp-a4f2", "local"});
    p.insert(p.end(), q.begin() + 12, q.end());
    p[5] = 2;
    uint8_t out[mdns::kMaxReply];
    TEST_ASSERT_GREATER_THAN(0, ask(p, out));
}

void test_damaged_packets_are_survived()
{
    uint8_t out[mdns::kMaxReply + 16];
    memset(out, 0xEE, sizeof(out));
    const auto q = question({"lamp-a4f2", "local"});
    for (size_t n = 0; n < q.size(); ++n) TEST_ASSERT_EQUAL(0, ask({q.begin(), q.begin() + long(n)}, out));
    for (int i = 0; i < 200000; ++i)
    {
        auto p = q;
        p.resize(12 + xorshift() % 60);
        for (int k = 0; k < 4; ++k) p[xorshift() % p.size()] = uint8_t(xorshift());
        ask(p, out, i & 1);
    }
    for (size_t i = mdns::kMaxReply; i < sizeof(out); ++i) TEST_ASSERT_EQUAL_HEX8(0xEE, out[i]);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_lamp_in_use_never_gets_a_new_password);
    RUN_TEST(test_a_used_lamp_keeps_what_its_old_firmware_used);
    RUN_TEST(test_made_passwords_are_typeable_and_differ);
    RUN_TEST(test_a_stuck_generator_byte_is_skipped);
    RUN_TEST(test_only_a_made_password_is_shown_in_groups);
    RUN_TEST(test_a_time_limit_set_in_the_middle_of_a_round_holds);
    RUN_TEST(test_a_wipe_is_asked_for_by_one_word);
    RUN_TEST(test_the_log_never_looks_like_a_wipe);
    RUN_TEST(test_ota_never_listens_behind_the_public_password);
    RUN_TEST(test_five_quick_power_ons_are_counted);
    RUN_TEST(test_ordinary_use_never_adds_up);
    RUN_TEST(test_crashes_and_restarts_do_not_count);
    RUN_TEST(test_the_count_survives_a_full_sector_and_torn_marks);
    RUN_TEST(test_networks_are_sorted_and_listed_once);
    RUN_TEST(test_a_crowded_house_keeps_the_strongest);
    RUN_TEST(test_hostile_names_stay_inside_the_json);
    RUN_TEST(test_the_lamp_answers_to_its_names);
    RUN_TEST(test_an_ordinary_resolver_gets_its_question_back);
    RUN_TEST(test_everybody_elses_questions_are_left_alone);
    RUN_TEST(test_our_question_is_found_behind_another);
    RUN_TEST(test_damaged_packets_are_survived);
    return UNITY_END();
}
