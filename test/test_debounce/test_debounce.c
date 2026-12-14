// Unit tests for debounce.h, run on the laptop: pio test -e native
#include <unity.h>

#include "debounce.h"

#define QUIET_US 50000   // 50 ms, as in output.c
#define MS 1000          // microseconds per ms

static debounce_t d;

void setUp(void) { d = (debounce_t){ 0 }; }
void tearDown(void) {}

// An edge interrupt where the ISR then reads the pin low or high
static bool low(int64_t t_us)  { return debounce_edge(&d, true,  t_us, QUIET_US); }
static bool high(int64_t t_us) { return debounce_edge(&d, false, t_us, QUIET_US); }

static void test_first_press_is_accepted(void)
{
    TEST_ASSERT_TRUE(low(1000 * MS));
}

static void test_bounces_after_a_press_are_rejected(void)
{
    TEST_ASSERT_TRUE(low(1000 * MS));
    TEST_ASSERT_FALSE(high(1000 * MS + 300));
    TEST_ASSERT_FALSE(low(1000 * MS + 800));
    TEST_ASSERT_FALSE(high(1002 * MS));
    TEST_ASSERT_FALSE(low(1004 * MS));
}

static void test_bounces_on_release_are_rejected(void)
{
    TEST_ASSERT_TRUE(low(1000 * MS));
    // Held for 400 ms, then released with bounces
    TEST_ASSERT_FALSE(high(1400 * MS));          // the release itself
    TEST_ASSERT_FALSE(low(1401 * MS));           // bounce: would be a false second press
    TEST_ASSERT_FALSE(high(1402 * MS));
    TEST_ASSERT_FALSE(low(1403 * MS));
    TEST_ASSERT_FALSE(high(1404 * MS));
}

// The bug seen in Wokwi: the release's first ISR runs while the contact has
// bounced back low. The line had settled low, so this is not a press.
static void test_release_read_low_is_not_a_press(void)
{
    TEST_ASSERT_TRUE(low(1000 * MS));
    TEST_ASSERT_FALSE(low(1100 * MS));           // release, but read mid-bounce
    TEST_ASSERT_FALSE(high(1101 * MS));          // last bounce: settles high
    TEST_ASSERT_TRUE(low(1101 * MS + QUIET_US)); // the next real press still works
}

// The opposite misread: the press's first ISR reads high mid-bounce. The line
// had settled high, so it is still the press, and the rest of the burst is
// rejected.
static void test_press_read_high_still_counts(void)
{
    TEST_ASSERT_TRUE(high(1000 * MS));
    TEST_ASSERT_FALSE(low(1001 * MS));           // settles low: held
    TEST_ASSERT_FALSE(high(1300 * MS));          // release
}

static void test_next_press_after_quiet_is_accepted(void)
{
    TEST_ASSERT_TRUE(low(1000 * MS));
    TEST_ASSERT_FALSE(high(1200 * MS));
    TEST_ASSERT_TRUE(low(1200 * MS + QUIET_US)); // exactly the quiet time: accepted
}

static void test_press_too_soon_after_release_is_rejected(void)
{
    TEST_ASSERT_TRUE(low(1000 * MS));
    TEST_ASSERT_FALSE(high(1100 * MS));
    TEST_ASSERT_FALSE(low(1100 * MS + QUIET_US - 1));
}

static void test_works_with_large_timestamps(void)
{
    // esp_timer_get_time() counts microseconds since boot in an int64_t
    int64_t t = (int64_t)30 * 24 * 3600 * 1000000;   // 30 days
    TEST_ASSERT_TRUE(low(t));
    TEST_ASSERT_FALSE(high(t + 10 * MS));
    TEST_ASSERT_TRUE(low(t + 10 * MS + QUIET_US));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_first_press_is_accepted);
    RUN_TEST(test_bounces_after_a_press_are_rejected);
    RUN_TEST(test_bounces_on_release_are_rejected);
    RUN_TEST(test_release_read_low_is_not_a_press);
    RUN_TEST(test_press_read_high_still_counts);
    RUN_TEST(test_next_press_after_quiet_is_accepted);
    RUN_TEST(test_press_too_soon_after_release_is_rejected);
    RUN_TEST(test_works_with_large_timestamps);
    return UNITY_END();
}
