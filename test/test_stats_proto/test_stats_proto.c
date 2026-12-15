// Unit tests for the stats line and the overload command (host_proto.c),
// run on the laptop: pio test -e native
#include <string.h>
#include <stdint.h>
#include <unity.h>

#include "host_proto.h"

static char buf[PROTO_STATS_LINE_MAX];

void setUp(void) {}
void tearDown(void) {}

static void test_stats_line(void)
{
    stats_t s = {
        .period_ms = 5000, .overload = true, .n_tasks = 2,
        .task = { { "sampling", 32, 1840 }, { "IDLE0", 951, 620 } },
        .period_min_us = 4999, .period_max_us = 5019, .wake_max_us = 37, .work_max_us = 1250,
        .overruns = 1, .drops = 2, .i2c_errors = 3,
        .alarm_last_us = 85, .alarm_max_us = 240,
    };
    size_t n = proto_fmt_stats(buf, sizeof buf, &s, 123456, 7, 8, 9);

    const char *want =
        "{\"type\":\"stats\",\"uptime_ms\":123456,\"period_ms\":5000,\"overload\":true,\"tasks\":["
        "{\"name\":\"sampling\",\"cpu\":3.2,\"stack_free\":1840},"
        "{\"name\":\"IDLE0\",\"cpu\":95.1,\"stack_free\":620}],"
        "\"sampling\":{\"period_min_us\":4999,\"period_max_us\":5019,\"wake_max_us\":37,"
        "\"work_max_us\":1250,\"overruns\":1,\"drops\":2,\"i2c_errors\":3,"
        "\"alarm_last_us\":85,\"alarm_max_us\":240},"
        "\"cmds\":{\"ok\":7,\"bad\":8,\"dropped\":9}}\r\n";
    TEST_ASSERT_EQUAL_STRING(want, buf);
    TEST_ASSERT_EQUAL(strlen(want), n);
}

static void test_stats_with_no_tasks(void)
{
    stats_t s = { .period_ms = 5000 };
    TEST_ASSERT_GREATER_THAN(0, proto_fmt_stats(buf, sizeof buf, &s, 1, 0, 0, 0));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"tasks\":[],"));
}

static void test_worst_case_stats_fit_the_buffer(void)
{
    stats_t s = { .period_ms = UINT32_MAX, .n_tasks = STATS_MAX_TASKS,
                  .period_min_us = UINT32_MAX, .period_max_us = UINT32_MAX,
                  .wake_max_us = UINT32_MAX, .work_max_us = UINT32_MAX,
                  .overruns = UINT32_MAX, .drops = UINT32_MAX, .i2c_errors = UINT32_MAX,
                  .alarm_last_us = UINT32_MAX, .alarm_max_us = UINT32_MAX };
    for (int i = 0; i < STATS_MAX_TASKS; i++) {
        memset(s.task[i].name, 'x', STATS_NAME_LEN - 1);
        s.task[i].name[STATS_NAME_LEN - 1] = '\0';
        s.task[i].cpu_permille = UINT16_MAX;
        s.task[i].stack_free = UINT32_MAX;
    }
    size_t n = proto_fmt_stats(buf, sizeof buf, &s, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX);
    TEST_ASSERT_GREATER_THAN(0, n);
    TEST_ASSERT_LESS_THAN(sizeof buf, n);
}

static void test_stats_too_big_sends_nothing(void)
{
    stats_t s = { .n_tasks = 1, .task = { { "sampling", 1, 1 } } };
    TEST_ASSERT_EQUAL(0, proto_fmt_stats(buf, 60, &s, 1, 0, 0, 0));
}

static void test_task_names_stay_valid_json(void)
{
    stats_t s = { .n_tasks = 1, .task = { { "a\"b\\c\n", 0, 0 } } };
    TEST_ASSERT_GREATER_THAN(0, proto_fmt_stats(buf, sizeof buf, &s, 1, 0, 0, 0));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"name\":\"a?b?c?\""));
}

static void test_task_count_is_capped(void)
{
    stats_t s = { .n_tasks = STATS_MAX_TASKS + 5 };
    for (int i = 0; i < STATS_MAX_TASKS; i++)
        strcpy(s.task[i].name, "t");
    TEST_ASSERT_GREATER_THAN(0, proto_fmt_stats(buf, sizeof buf, &s, 1, 0, 0, 0));
    int count = 0;
    for (const char *p = buf; (p = strstr(p, "\"name\"")) != NULL; p++)
        count++;
    TEST_ASSERT_EQUAL(STATS_MAX_TASKS, count);
}

static void test_overload_on_and_off(void)
{
    bool valid, on;
    TEST_ASSERT_TRUE(proto_parse_overload("{\"cmd\":\"overload\",\"value\":1}", &valid, &on));
    TEST_ASSERT_TRUE(valid);
    TEST_ASSERT_TRUE(on);
    TEST_ASSERT_TRUE(proto_parse_overload("noise{ \"value\" : 0 , \"cmd\" : \"overload\" }", &valid, &on));
    TEST_ASSERT_TRUE(valid);
    TEST_ASSERT_FALSE(on);
}

static void test_overload_with_a_bad_value(void)
{
    const char *bad[] = {
        "{\"cmd\":\"overload\"}",
        "{\"cmd\":\"overload\",\"value\":2}",
        "{\"cmd\":\"overload\",\"value\":-1}",
        "{\"cmd\":\"overload\",\"value\":true}",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        bool valid = true, on = true;
        TEST_ASSERT_TRUE_MESSAGE(proto_parse_overload(bad[i], &valid, &on), bad[i]);
        TEST_ASSERT_FALSE_MESSAGE(valid, bad[i]);
        TEST_ASSERT_FALSE_MESSAGE(on, bad[i]);
    }
}

static void test_other_lines_are_not_overload(void)
{
    bool valid, on;
    TEST_ASSERT_FALSE(proto_parse_overload("{\"cmd\":\"arm\"}", &valid, &on));
    TEST_ASSERT_FALSE(proto_parse_overload("{\"cmd\":\"overloaded\",\"value\":1}", &valid, &on));
    TEST_ASSERT_FALSE(proto_parse_overload("overload 1", &valid, &on));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_stats_line);
    RUN_TEST(test_stats_with_no_tasks);
    RUN_TEST(test_worst_case_stats_fit_the_buffer);
    RUN_TEST(test_stats_too_big_sends_nothing);
    RUN_TEST(test_task_names_stay_valid_json);
    RUN_TEST(test_task_count_is_capped);
    RUN_TEST(test_overload_on_and_off);
    RUN_TEST(test_overload_with_a_bad_value);
    RUN_TEST(test_other_lines_are_not_overload);
    return UNITY_END();
}
