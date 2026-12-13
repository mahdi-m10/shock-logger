// Unit tests for host_proto.c, run on the laptop: pio test -e native
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "host_proto.h"

static char buf[256];

void setUp(void) {}
void tearDown(void) {}

// ---- Board to laptop -----------------------------------------------------

static void test_status_line(void)
{
    size_t n = proto_fmt_status(buf, sizeof buf, ST_ARMED, 123456);
    TEST_ASSERT_EQUAL_STRING("{\"type\":\"status\",\"state\":\"armed\",\"uptime_ms\":123456}\r\n", buf);
    TEST_ASSERT_EQUAL(strlen(buf), n);
}

static void test_event_line(void)
{
    event_t e = { .type = EVT_DROP, .t_ms = 456789, .peak_mg = 4100 };
    proto_fmt_event(buf, sizeof buf, &e);
    TEST_ASSERT_EQUAL_STRING(
        "{\"type\":\"event\",\"kind\":\"drop\",\"t_ms\":456789,\"peak_mg\":4100}\r\n", buf);
}

static void test_ack_line(void)
{
    proto_fmt_ack(buf, sizeof buf, "set", false);
    TEST_ASSERT_EQUAL_STRING("{\"type\":\"ack\",\"cmd\":\"set\",\"ok\":false}\r\n", buf);
}

static void test_line_too_long_for_buffer_returns_0(void)
{
    char tiny[10];
    TEST_ASSERT_EQUAL(0, proto_fmt_status(tiny, sizeof tiny, ST_ARMED, 1));
}

static void test_unknown_enum_values_are_named_safely(void)
{
    TEST_ASSERT_EQUAL_STRING("unknown", proto_state_name((sys_state_t)99));
    TEST_ASSERT_EQUAL_STRING("unknown", proto_event_name((event_type_t)99));
}

// Builds a whole window line the way host.c does, from a small buffer
static size_t build_window(char *line, size_t line_size, const uint16_t *v, size_t chunk_size)
{
    char chunk[256];
    size_t len = 0, next = 0, n;

    // Head and tail use the full buffer, as host.c does; the values use
    // chunk_size, to exercise many small pieces.
    TEST_ASSERT_TRUE(chunk_size <= sizeof chunk);
    n = proto_fmt_window_head(chunk, sizeof chunk, 777);
    TEST_ASSERT_TRUE_MESSAGE(n > 0, "window head did not fit");
    memcpy(line + len, chunk, n); len += n;
    while (next < WINDOW_SAMPLES) {
        n = proto_fmt_window_values(chunk, chunk_size, v, WINDOW_SAMPLES, &next);
        TEST_ASSERT_TRUE_MESSAGE(n > 0, "window values made no progress");
        TEST_ASSERT_TRUE(len + n < line_size);
        memcpy(line + len, chunk, n); len += n;
    }
    n = proto_fmt_window_tail(chunk, sizeof chunk);
    memcpy(line + len, chunk, n); len += n;
    line[len] = '\0';
    return len;
}

static void test_window_round_trip(void)
{
    static uint16_t v[WINDOW_SAMPLES];
    static char line[4096];
    for (size_t i = 0; i < WINDOW_SAMPLES; i++)
        v[i] = (uint16_t)(i * 163);                      // up to 65,037: 5 digits at the top
    v[0] = 0;
    v[WINDOW_SAMPLES - 1] = 65535;

    size_t len = build_window(line, sizeof line, v, 64); // small chunks: many pieces

    const char *head = "{\"type\":\"window\",\"t_ms\":777,\"rate_hz\":200,\"pre\":200,\"post\":200,\"mg\":[";
    TEST_ASSERT_EQUAL_INT(0, strncmp(line, head, strlen(head)));
    TEST_ASSERT_EQUAL_STRING("]}\r\n", line + len - 4);

    // Read the numbers back: all 400, in order, nothing lost at chunk edges
    const char *p = line + strlen(head);
    for (size_t i = 0; i < WINDOW_SAMPLES; i++) {
        char *end;
        long got = strtol(p, &end, 10);
        TEST_ASSERT_EQUAL_INT_MESSAGE(v[i], got, "window value changed");
        TEST_ASSERT_EQUAL_CHAR(i + 1 < WINDOW_SAMPLES ? ',' : ']', *end);
        p = end + 1;
    }
}

// host.c builds the whole window in a PROTO_WINDOW_LINE_MAX buffer and
// sends nothing if it does not fit, so the largest possible line must fit.
static void test_worst_case_window_fits_host_buffer(void)
{
    static uint16_t v[WINDOW_SAMPLES];
    static char line[PROTO_WINDOW_LINE_MAX];
    for (size_t i = 0; i < WINDOW_SAMPLES; i++)
        v[i] = 65535;                                    // longest value

    size_t len = proto_fmt_window_head(line, sizeof line, UINT32_MAX);
    TEST_ASSERT_TRUE(len > 0);
    size_t next = 0;
    len += proto_fmt_window_values(line + len, sizeof line - len, v, WINDOW_SAMPLES, &next);
    TEST_ASSERT_EQUAL(WINDOW_SAMPLES, next);
    TEST_ASSERT_TRUE(proto_fmt_window_tail(line + len, sizeof line - len) > 0);
}

static void test_window_values_need_room_for_one_value(void)
{
    uint16_t v[3] = { 1, 2, 3 };
    size_t next = 0;
    char tiny[6];
    TEST_ASSERT_EQUAL(0, proto_fmt_window_values(tiny, sizeof tiny, v, 3, &next));
    TEST_ASSERT_EQUAL(0, next);
}

// ---- Laptop to board -----------------------------------------------------

static void test_parse_simple_commands(void)
{
    cmd_t c;
    const char *name;
    TEST_ASSERT_TRUE(proto_parse_cmd("{\"cmd\":\"arm\"}", &c, &name));
    TEST_ASSERT_EQUAL(CMD_ARM, c.kind);
    TEST_ASSERT_EQUAL_STRING("arm", name);
    TEST_ASSERT_TRUE(proto_parse_cmd("{\"cmd\":\"reset\"}", &c, &name));
    TEST_ASSERT_EQUAL(CMD_RESET, c.kind);
    TEST_ASSERT_TRUE(proto_parse_cmd("{\"cmd\":\"status\"}", &c, &name));
    TEST_ASSERT_EQUAL(CMD_STATUS, c.kind);
}

static void test_parse_set(void)
{
    cmd_t c;
    const char *name;
    TEST_ASSERT_TRUE(proto_parse_cmd("{\"cmd\":\"set\",\"param\":\"impact_mg\",\"value\":2500}", &c, &name));
    TEST_ASSERT_EQUAL(CMD_SET, c.kind);
    TEST_ASSERT_EQUAL(PARAM_IMPACT_MG, c.param);
    TEST_ASSERT_EQUAL_INT32(2500, c.value);
}

static void test_parse_allows_spaces_and_any_key_order(void)
{
    cmd_t c;
    const char *name;
    TEST_ASSERT_TRUE(proto_parse_cmd(" { \"value\" : 30 , \"param\" : \"tilt_deg\" , \"cmd\" : \"set\" } ", &c, &name));
    TEST_ASSERT_EQUAL(PARAM_TILT_DEG, c.param);
    TEST_ASSERT_EQUAL_INT32(30, c.value);
}

static void test_parse_skips_noise_before_the_brace(void)
{
    // Bytes left in the UART from before the laptop connected
    cmd_t c;
    const char *name;
    TEST_ASSERT_TRUE(proto_parse_cmd("\x01\xff garbage{\"cmd\":\"status\"}", &c, &name));
    TEST_ASSERT_EQUAL(CMD_STATUS, c.kind);
}

static void test_parse_passes_negative_values_to_detection(void)
{
    // Range checks belong to detection, which acks ok false itself
    cmd_t c;
    const char *name;
    TEST_ASSERT_TRUE(proto_parse_cmd("{\"cmd\":\"set\",\"param\":\"freefall_mg\",\"value\":-5}", &c, &name));
    TEST_ASSERT_EQUAL_INT32(-5, c.value);
}

static void test_parse_rejects_bad_set(void)
{
    cmd_t c;
    const char *name;
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"cmd\":\"set\",\"param\":\"speed\",\"value\":1}", &c, &name));
    TEST_ASSERT_EQUAL_STRING("set", name);                // so the ack still names the command
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"cmd\":\"set\",\"param\":\"impact_mg\"}", &c, &name));
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"cmd\":\"set\",\"param\":\"impact_mg\",\"value\":\"2500\"}", &c, &name));
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"cmd\":\"set\",\"param\":\"impact_mg\",\"value\":1.5}", &c, &name));
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"cmd\":\"set\",\"param\":\"impact_mg\",\"value\":99999999999}", &c, &name));
}

static void test_parse_rejects_unknown_or_garbage(void)
{
    cmd_t c;
    const char *name;
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"cmd\":\"fly\"}", &c, &name));
    TEST_ASSERT_EQUAL_STRING("?", name);
    TEST_ASSERT_FALSE(proto_parse_cmd("arm", &c, &name));
    TEST_ASSERT_FALSE(proto_parse_cmd("", &c, &name));
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"cmd\":\"armed\"}", &c, &name));   // prefix of a name is not enough
    TEST_ASSERT_FALSE(proto_parse_cmd("{\"x\":\"cmd\"}", &c, &name));       // "cmd" as a value, not a key
}

// ---- Line assembly -------------------------------------------------------

static void push_all(linebuf_t *lb, const char *s, int *lines, char last[])
{
    for (; *s; s++) {
        if (linebuf_push(lb, *s)) {
            (*lines)++;
            strcpy(last, lb->buf);
        }
    }
}

static void test_line_split_across_reads(void)
{
    linebuf_t lb = { 0 };
    int lines = 0;
    char last[PROTO_LINE_MAX + 1] = "";
    push_all(&lb, "{\"cmd\":", &lines, last);
    TEST_ASSERT_EQUAL(0, lines);
    push_all(&lb, "\"arm\"}\r\n", &lines, last);
    TEST_ASSERT_EQUAL(1, lines);
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"arm\"}", last);
}

static void test_empty_lines_are_ignored(void)
{
    linebuf_t lb = { 0 };
    int lines = 0;
    char last[PROTO_LINE_MAX + 1] = "";
    push_all(&lb, "\n\r\n\n", &lines, last);
    TEST_ASSERT_EQUAL(0, lines);
}

static void test_overlong_line_dropped_and_next_line_survives(void)
{
    linebuf_t lb = { 0 };
    int lines = 0;
    char last[PROTO_LINE_MAX + 1] = "";
    for (int i = 0; i < PROTO_LINE_MAX + 50; i++)
        linebuf_push(&lb, 'x');
    push_all(&lb, "\n{\"cmd\":\"status\"}\n", &lines, last);
    TEST_ASSERT_EQUAL(1, lines);
    TEST_ASSERT_EQUAL_STRING("{\"cmd\":\"status\"}", last);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_status_line);
    RUN_TEST(test_event_line);
    RUN_TEST(test_ack_line);
    RUN_TEST(test_line_too_long_for_buffer_returns_0);
    RUN_TEST(test_unknown_enum_values_are_named_safely);
    RUN_TEST(test_window_round_trip);
    RUN_TEST(test_worst_case_window_fits_host_buffer);
    RUN_TEST(test_window_values_need_room_for_one_value);
    RUN_TEST(test_parse_simple_commands);
    RUN_TEST(test_parse_set);
    RUN_TEST(test_parse_allows_spaces_and_any_key_order);
    RUN_TEST(test_parse_skips_noise_before_the_brace);
    RUN_TEST(test_parse_passes_negative_values_to_detection);
    RUN_TEST(test_parse_rejects_bad_set);
    RUN_TEST(test_parse_rejects_unknown_or_garbage);
    RUN_TEST(test_line_split_across_reads);
    RUN_TEST(test_empty_lines_are_ignored);
    RUN_TEST(test_overlong_line_dropped_and_next_line_survives);
    return UNITY_END();
}
