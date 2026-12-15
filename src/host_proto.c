// JSON line encoding and decoding for the laptop link. See host_proto.h.
// The parser only understands the commands in docs/protocol.md; it is
// not a general JSON parser, and it never allocates.

#include "host_proto.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

// Names on the wire. The order must match the enums in shared.h.
static const char *const state_names[] = { "calibrating", "armed", "capturing", "reported", "fault" };
static const char *const event_names[] = { "none", "drop", "knock", "tip" };
static const char *const cmd_names[]   = { "arm", "reset", "set", "status" };
static const char *const param_names[] = { "freefall_mg", "impact_mg", "tilt_deg" };

_Static_assert(COUNT(state_names) == ST_FAULT + 1, "state_names out of step with sys_state_t");
_Static_assert(COUNT(event_names) == EVT_TIP + 1, "event_names out of step with event_type_t");
_Static_assert(COUNT(cmd_names) == CMD_STATUS + 1, "cmd_names out of step with cmd_kind_t");
_Static_assert(COUNT(param_names) == PARAM_COUNT, "param_names out of step with param_id_t");

const char *proto_state_name(sys_state_t s)
{
    return (unsigned)s < COUNT(state_names) ? state_names[s] : "unknown";
}

const char *proto_event_name(event_type_t t)
{
    return (unsigned)t < COUNT(event_names) ? event_names[t] : "unknown";
}

// ---- Board to laptop -----------------------------------------------------

// snprintf's result as a length, or 0 if the output was cut short.
static size_t fit(int n, size_t size)
{
    return (n > 0 && (size_t)n < size) ? (size_t)n : 0;
}

size_t proto_fmt_status(char *buf, size_t size, sys_state_t state, uint32_t uptime_ms)
{
    return fit(snprintf(buf, size,
                        "{\"type\":\"status\",\"state\":\"%s\",\"uptime_ms\":%" PRIu32 "}\r\n",
                        proto_state_name(state), uptime_ms), size);
}

size_t proto_fmt_event(char *buf, size_t size, const event_t *e)
{
    return fit(snprintf(buf, size,
                        "{\"type\":\"event\",\"kind\":\"%s\",\"t_ms\":%" PRIu32 ",\"peak_mg\":%u}\r\n",
                        proto_event_name(e->type), e->t_ms, (unsigned)e->peak_mg), size);
}

// cmd is always a string literal from this code or detection, never text
// from the laptop, so it needs no JSON escaping.
size_t proto_fmt_ack(char *buf, size_t size, const char *cmd, bool ok)
{
    return fit(snprintf(buf, size, "{\"type\":\"ack\",\"cmd\":\"%s\",\"ok\":%s}\r\n",
                        cmd, ok ? "true" : "false"), size);
}

size_t proto_fmt_window_head(char *buf, size_t size, uint32_t t_ms)
{
    return fit(snprintf(buf, size,
                        "{\"type\":\"window\",\"t_ms\":%" PRIu32
                        ",\"rate_hz\":%d,\"pre\":%d,\"post\":%d,\"mg\":[",
                        t_ms, SAMPLE_RATE_HZ, PRE_SAMPLES, POST_SAMPLES), size);
}

size_t proto_fmt_window_values(char *buf, size_t size, const uint16_t *v,
                               size_t count, size_t *next)
{
    // Worst case per value: a comma and 5 digits, plus the NUL snprintf adds.
    enum { MAX_ITEM = 7 };
    size_t len = 0;

    while (*next < count && size - len >= MAX_ITEM) {
        int n = snprintf(buf + len, size - len, "%s%u",
                         *next ? "," : "", (unsigned)v[*next]);
        if (n < 0)
            break;
        len += (size_t)n;
        (*next)++;
    }
    return len;
}

size_t proto_fmt_window_tail(char *buf, size_t size)
{
    return fit(snprintf(buf, size, "]}\r\n"), size);
}

// Appends to buf at *len. Once something does not fit, *len stays at 0
// and the following calls do nothing.
static void append(char *buf, size_t size, size_t *len, bool *ok, const char *fmt, ...)
{
    if (!*ok)
        return;
    va_list ap;
    va_start(ap, fmt);
    size_t n = fit(vsnprintf(buf + *len, size - *len, fmt, ap), size - *len);
    va_end(ap);
    if (n == 0)
        *ok = false;
    *len += n;
}

// Task names come from FreeRTOS: keep them safe inside a JSON string.
static void json_name(char *dst, const char *src)
{
    size_t i = 0;
    for (; i < STATS_NAME_LEN - 1 && src[i] != '\0'; i++) {
        char c = src[i];
        dst[i] = (c == '"' || c == '\\' || (unsigned char)c < 0x20) ? '?' : c;
    }
    dst[i] = '\0';
}

size_t proto_fmt_stats(char *buf, size_t size, const stats_t *s, uint32_t uptime_ms,
                       uint32_t cmds_ok, uint32_t cmds_bad, uint32_t cmds_dropped)
{
    size_t len = 0;
    bool ok = size > 0;

    append(buf, size, &len, &ok,
           "{\"type\":\"stats\",\"uptime_ms\":%" PRIu32 ",\"period_ms\":%" PRIu32
           ",\"overload\":%s,\"tasks\":[",
           uptime_ms, s->period_ms, s->overload ? "true" : "false");

    size_t n = s->n_tasks < STATS_MAX_TASKS ? s->n_tasks : STATS_MAX_TASKS;
    for (size_t i = 0; i < n; i++) {
        const task_stat_t *t = &s->task[i];
        char name[STATS_NAME_LEN];
        json_name(name, t->name);
        append(buf, size, &len, &ok,
               "%s{\"name\":\"%s\",\"cpu\":%u.%u,\"stack_free\":%" PRIu32 "}",
               i ? "," : "", name, t->cpu_permille / 10u, t->cpu_permille % 10u, t->stack_free);
    }

    append(buf, size, &len, &ok,
           "],\"sampling\":{\"period_min_us\":%" PRIu32 ",\"period_max_us\":%" PRIu32
           ",\"wake_max_us\":%" PRIu32 ",\"work_max_us\":%" PRIu32 ",\"overruns\":%" PRIu32
           ",\"drops\":%" PRIu32 ",\"i2c_errors\":%" PRIu32
           ",\"alarm_last_us\":%" PRIu32 ",\"alarm_max_us\":%" PRIu32 "}"
           ",\"cmds\":{\"ok\":%" PRIu32 ",\"bad\":%" PRIu32 ",\"dropped\":%" PRIu32 "}}\r\n",
           s->period_min_us, s->period_max_us, s->wake_max_us, s->work_max_us,
           s->overruns, s->drops, s->i2c_errors, s->alarm_last_us, s->alarm_max_us, cmds_ok, cmds_bad, cmds_dropped);

    return ok ? len : 0;
}

// ---- Laptop to board -----------------------------------------------------

// Finds "key": in the line and returns a pointer to its value, or NULL.
// Skips matches that are values rather than keys (not followed by ':').
static const char *find_value(const char *line, const char *key)
{
    size_t klen = strlen(key);

    for (const char *p = strchr(line, '"'); p != NULL; p = strchr(p + 1, '"')) {
        if (strncmp(p + 1, key, klen) != 0 || p[1 + klen] != '"')
            continue;
        const char *q = p + 2 + klen;
        while (*q == ' ')
            q++;
        if (*q != ':')
            continue;
        q++;
        while (*q == ' ')
            q++;
        return q;
    }
    return NULL;
}

// Matches a quoted value against a table of names. Returns the index or -1.
static int match_name(const char *p, const char *const *names, size_t count)
{
    if (p == NULL || *p != '"')
        return -1;
    p++;
    for (size_t i = 0; i < count; i++) {
        size_t len = strlen(names[i]);
        if (strncmp(p, names[i], len) == 0 && p[len] == '"')
            return (int)i;
    }
    return -1;
}

// Parses an integer that fits in int32_t and ends the value: "25x" and
// "1.5" are rejected.
static bool parse_int(const char *p, int32_t *out)
{
    if (p == NULL)
        return false;
    const char *digits = (*p == '-') ? p + 1 : p;
    if (*digits < '0' || *digits > '9')
        return false;

    errno = 0;
    char *end;
    long long v = strtoll(p, &end, 10);
    if (errno == ERANGE || v < INT32_MIN || v > INT32_MAX)
        return false;
    if (*end != ',' && *end != '}' && *end != ' ')
        return false;
    *out = (int32_t)v;
    return true;
}

bool proto_parse_cmd(const char *line, cmd_t *out, const char **name)
{
    *name = "?";
    // Start at the first '{': anything before it is noise left in the UART
    // from before the laptop connected (seen in Wokwi on first connect).
    line = strchr(line, '{');
    if (line == NULL)
        return false;

    int k = match_name(find_value(line, "cmd"), cmd_names, COUNT(cmd_names));
    if (k < 0)
        return false;
    *name = cmd_names[k];

    cmd_t c = { .kind = (cmd_kind_t)k };
    if (c.kind == CMD_SET) {
        int p = match_name(find_value(line, "param"), param_names, COUNT(param_names));
        if (p < 0 || !parse_int(find_value(line, "value"), &c.value))
            return false;
        c.param = (param_id_t)p;
    }
    *out = c;
    return true;
}

bool proto_parse_overload(const char *line, bool *valid, bool *on)
{
    static const char *const overload_name[] = { "overload" };

    line = strchr(line, '{');
    if (line == NULL || match_name(find_value(line, "cmd"), overload_name, 1) < 0)
        return false;

    int32_t v;
    *valid = parse_int(find_value(line, "value"), &v) && (v == 0 || v == 1);
    *on = *valid && v == 1;
    return true;
}

bool linebuf_push(linebuf_t *lb, char c)
{
    if (c == '\r')                         // accept \r\n line endings too
        return false;
    if (c != '\n') {
        if (lb->len < PROTO_LINE_MAX)
            lb->buf[lb->len++] = c;
        else
            lb->overflow = true;
        return false;
    }
    bool ready = lb->len > 0 && !lb->overflow;
    lb->buf[lb->len] = '\0';
    lb->len = 0;
    lb->overflow = false;
    return ready;
}
