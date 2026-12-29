// Host tests for the queue of inbound MQTT commands (src/net/CommandQueue.h).

#include <unity.h>

#include <string>

#include "net/CommandQueue.h"

using net::Command;
using net::CommandQueue;

void setUp() {}
void tearDown() {}

void test_commands_come_out_in_order()
{
    CommandQueue q;
    Command c{};
    TEST_ASSERT_FALSE(q.pop(c));
    TEST_ASSERT_TRUE(q.push("on", "1", 1));
    TEST_ASSERT_TRUE(q.push("effect", "Огонь", strlen("Огонь")));
    TEST_ASSERT_TRUE(q.push("next", nullptr, 0));
    TEST_ASSERT_TRUE(q.pop(c));
    TEST_ASSERT_EQUAL_STRING("on", c.topic);
    TEST_ASSERT_EQUAL_STRING("1", c.value);
    TEST_ASSERT_TRUE(q.pop(c));
    TEST_ASSERT_EQUAL_STRING("Огонь", c.value);
    TEST_ASSERT_TRUE(q.pop(c));
    TEST_ASSERT_EQUAL_STRING("next", c.topic);
    TEST_ASSERT_EQUAL_STRING("", c.value);
    TEST_ASSERT_FALSE(q.pop(c));
}

void test_the_longest_commands_survive_the_wrap()
{
    CommandQueue q;
    Command c{};
    const std::string topic(sizeof(c.topic) - 1, 't');
    for (int i = 0; i < 50; ++i)
    {
        const std::string value(sizeof(c.value) - 1, char('a' + i % 26));
        TEST_ASSERT_TRUE(q.push(topic.c_str(), value.data(), value.size()));
        TEST_ASSERT_TRUE(q.push("b", "2", 1));
        TEST_ASSERT_TRUE(q.pop(c));
        TEST_ASSERT_EQUAL_STRING(topic.c_str(), c.topic);
        TEST_ASSERT_EQUAL_STRING(value.c_str(), c.value);
        TEST_ASSERT_TRUE(q.pop(c));
        TEST_ASSERT_EQUAL_STRING("b", c.topic);
    }
}

void test_a_full_queue_refuses_and_keeps_what_it_has()
{
    CommandQueue q;
    int n = 0;
    while (q.push("brightness", "57", 2)) ++n;
    TEST_ASSERT_GREATER_OR_EQUAL(20, n);
    Command c{};
    for (int i = 0; i < n; ++i)
    {
        TEST_ASSERT_TRUE(q.pop(c));
        TEST_ASSERT_EQUAL_STRING("brightness", c.topic);
        TEST_ASSERT_EQUAL_STRING("57", c.value);
    }
    TEST_ASSERT_FALSE(q.pop(c));
}

void test_a_zero_byte_in_a_value_does_not_shift_the_next_command()
{
    CommandQueue q;
    q.push("on", "1\0junk", 6);
    q.push("next", "x", 1);
    Command c{};
    q.pop(c);
    TEST_ASSERT_EQUAL_STRING("1", c.value);
    q.pop(c);
    TEST_ASSERT_EQUAL_STRING("next", c.topic);
}

int main(int, char**)
{
    UNITY_BEGIN();
    RUN_TEST(test_commands_come_out_in_order);
    RUN_TEST(test_the_longest_commands_survive_the_wrap);
    RUN_TEST(test_a_full_queue_refuses_and_keeps_what_it_has);
    RUN_TEST(test_a_zero_byte_in_a_value_does_not_shift_the_next_command);
    return UNITY_END();
}
