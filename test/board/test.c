#include "unity.h"
#include "board.h"

void setUp(void) {}
void tearDown(void) {}

static void require_eight_mib_psram(void)
{
    TEST_ASSERT_FALSE(board_psram_ok(0));
    TEST_ASSERT_FALSE(board_psram_ok(4194304));
    TEST_ASSERT_TRUE(board_psram_ok(8388608));
    TEST_ASSERT_FALSE(board_psram_ok(8388607));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(require_eight_mib_psram);
    return UNITY_END();
}
