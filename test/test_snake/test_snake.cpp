// «Змейка» promises a snake that never dies and always fills the matrix. On
// the cylinder it also moves across the joint, which adds moves the flat
// version never made. Play many whole games and check every single move.

#include <unity.h>

#include <FastLED.h>

#include <stdint.h>

int snakeSelfTest(uint16_t games, uint32_t& crossings);

void setUp() {}
void tearDown() {}

static void test_snake_never_dies_and_fills_the_lamp() {
    random16_set_seed(1234);
    uint32_t crossings = 0;
    TEST_ASSERT_EQUAL_INT(0, snakeSelfTest(200, crossings));
    // The cycle runs round the lamp, so whole games cross the joint often.
    TEST_ASSERT_GREATER_THAN_UINT32(200u * 16u, crossings);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_snake_never_dies_and_fills_the_lamp);
    return UNITY_END();
}
