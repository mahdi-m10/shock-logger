#pragma once
// Encoding and decoding of the laptop link: JSON, one message per line
// (docs/protocol.md). Pure C with no ESP-IDF or FreeRTOS calls, so it is
// unit-tested on the laptop with `pio test -e native`.

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "shared.h"
#include "stats.h"

#define PROTO_LINE_MAX 128   // longest line accepted from the laptop, newline excluded

// Buffer size that holds a whole window line: the head (under 100 bytes),
// up to 6 bytes per value (a comma and 5 digits) and the tail. A test checks
// that the worst case fits.
#define PROTO_WINDOW_LINE_MAX (128 + 6 * WINDOW_SAMPLES)

const char *proto_state_name(sys_state_t s);
const char *proto_event_name(event_type_t t);

// Each formatter writes a complete line ending in "\r\n" into buf and
// returns its length, or 0 if it did not fit (nothing should be sent then).
// CR LF, like printf's output, so serial terminals start each message on a
// new line instead of drawing a staircase.
size_t proto_fmt_status(char *buf, size_t size, sys_state_t state, uint32_t uptime_ms);
size_t proto_fmt_event(char *buf, size_t size, const event_t *e);
size_t proto_fmt_ack(char *buf, size_t size, const char *cmd, bool ok);

// A window line is about 2.5 KB and is built in three parts: the head, the
// values, then the tail. proto_fmt_window_values() formats as many values
// as fit, starting at
// index *next, and advances *next. Returns 0 only if not even one fits.
size_t proto_fmt_window_head(char *buf, size_t size, uint32_t t_ms);
size_t proto_fmt_window_values(char *buf, size_t size, const uint16_t *v,
                               size_t count, size_t *next);
size_t proto_fmt_window_tail(char *buf, size_t size);

// Buffer size that holds a whole stats line: up to 64 bytes per task plus
// the rest (under 400 bytes). A test checks that the worst case fits.
#define PROTO_STATS_LINE_MAX (512 + 64 * STATS_MAX_TASKS)

// The stats line. The command counters are the host task's own.
size_t proto_fmt_stats(char *buf, size_t size, const stats_t *s, uint32_t uptime_ms,
                       uint32_t cmds_ok, uint32_t cmds_bad, uint32_t cmds_dropped);

// Parses one line from the laptop. Returns true and fills *out if it is a
// valid command. *name is always set, for the ack: the command's name
// ("arm", "set", ...) or "?" if no known command was found. Value ranges are
// not checked here: detection checks them and acks the result.
bool proto_parse_cmd(const char *line, cmd_t *out, const char **name);

// The overload test command, {"cmd":"overload","value":1} or 0. The host
// task handles it, not detection. Returns false if the line is not an
// overload command. Otherwise returns true and sets *valid (value was 0 or
// 1) and *on.
bool proto_parse_overload(const char *line, bool *valid, bool *on);

// Collects bytes from the UART into lines. A line longer than
// PROTO_LINE_MAX is thrown away whole, and the next line starts clean.
typedef struct {
    char   buf[PROTO_LINE_MAX + 1];
    size_t len;
    bool   overflow;
} linebuf_t;

// Feeds one byte. Returns true when a complete, non-empty line is ready in
// lb->buf (NUL-terminated, without the newline). Read it before the next push.
bool linebuf_push(linebuf_t *lb, char c);
