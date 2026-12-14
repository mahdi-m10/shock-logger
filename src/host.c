// Host task (A1): the link to the laptop. JSON lines over UART0 at 115200
// baud; message format in docs/protocol.md, encoding in host_proto.c.
//
// Runs at PRIO_HOST (2), below the whole real-time chain, so serial work can
// never delay sampling, detection or the alarm. It never waits on the laptop:
// the UART has no flow control, so bytes leave at 115200 baud whether or not
// anything is listening, reads never block, and detection posts to hostTxQ
// with a zero timeout, so a backlog here drops messages instead of stalling.
//
// Sharing UART0 with printf: debug prints from other tasks go to the same
// port. printf is routed through the UART driver (see uart_init), and every
// JSON message is written with a single uart_write_bytes() call, which the
// driver lets only one writer through at a time. So a debug print can land
// between two JSON lines but never inside one.

#include "shared.h"
#include "host_proto.h"
#include "stats.h"

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_timer.h"

#define HOST_UART    UART_NUM_0
#define HOST_BAUD    115200
#define RX_BUF_SIZE  1024
#define TX_BUF_SIZE  4096    // bigger than one window line (~2.5 KB), so writes rarely wait
#define POLL_MS      20      // how often to check for commands when nothing is queued

#define LONG_LINE_MAX (PROTO_WINDOW_LINE_MAX > PROTO_STATS_LINE_MAX ? \
                       PROTO_WINDOW_LINE_MAX : PROTO_STATS_LINE_MAX)

static char      out[256];          // one formatted line
static char      long_line[LONG_LINE_MAX];   // a whole window (~2.5 KB) or stats line
static linebuf_t rx;                // command line being received
static uint32_t  last_event_t_ms;   // a window always follows its event: it reuses this time

// Link health counters, reported in each stats line
static uint32_t cmds_ok, cmds_bad, cmds_dropped;

static void uart_init(void)
{
    const uart_config_t cfg = {
        .baud_rate  = HOST_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(HOST_UART, RX_BUF_SIZE, TX_BUF_SIZE, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(HOST_UART, &cfg));

    // printf now goes through the driver too, so its writes queue behind
    // ours instead of going straight into the hardware FIFO mid-message.
    uart_vfs_dev_use_driver(HOST_UART);
}

static void write_out(size_t len)
{
    if (len > 0)
        uart_write_bytes(HOST_UART, out, len);
}

// Builds the whole window line first, then sends it with one write, so no
// other output can land in the middle of it.
static void send_window(const uint16_t *w)
{
    size_t len = proto_fmt_window_head(long_line, sizeof long_line, last_event_t_ms);
    size_t next = 0;

    while (len > 0 && next < WINDOW_SAMPLES) {
        size_t n = proto_fmt_window_values(long_line + len, sizeof long_line - len,
                                           w, WINDOW_SAMPLES, &next);
        len = (n > 0) ? len + n : 0;    // 0: did not fit, send nothing rather than half a line
    }

    // Every value has been copied out of g_window, so detection may reuse it.
    g_window_busy = false;

    if (len > 0) {
        size_t n = proto_fmt_window_tail(long_line + len, sizeof long_line - len);
        len = (n > 0) ? len + n : 0;
    }
    if (len > 0)
        uart_write_bytes(HOST_UART, long_line, len);
}

// Stats from the stats task, with this task's own command counters added.
static void send_stats(stats_t *s)
{
    size_t len = proto_fmt_stats(long_line, sizeof long_line, s,
                                 (uint32_t)(esp_timer_get_time() / 1000),
                                 cmds_ok, cmds_bad, cmds_dropped);
    s->busy = false;                    // copied out: the stats task may refill it
    if (len > 0)
        uart_write_bytes(HOST_UART, long_line, len);
}

static void handle_msg(const hostmsg_t *m)
{
    switch (m->kind) {
    case HM_STATUS:
        write_out(proto_fmt_status(out, sizeof out, m->state,
                                   (uint32_t)(esp_timer_get_time() / 1000)));
        break;
    case HM_EVENT:
        last_event_t_ms = m->event.t_ms;
        write_out(proto_fmt_event(out, sizeof out, &m->event));
        break;
    case HM_WINDOW:
        if (m->window != NULL)
            send_window(m->window);
        else
            g_window_busy = false;
        break;
    case HM_ACK:
        write_out(proto_fmt_ack(out, sizeof out, m->ack_cmd ? m->ack_cmd : "?", m->ack_ok));
        break;
    case HM_STATS:
        if (m->stats != NULL)
            send_stats(m->stats);
        break;
    }
}

// A complete line from the laptop. Valid commands go to detection, which
// acks them once applied; anything else is acked here with ok false.
static void handle_line(const char *line)
{
    cmd_t c;
    const char *name;
    bool valid, on;

    if (proto_parse_overload(line, &valid, &on)) {
        // A test switch for the stats task, not a detection command: acked here
        if (valid) {
            cmds_ok++;
            stats_set_overload(on);
        } else {
            cmds_bad++;
        }
        write_out(proto_fmt_ack(out, sizeof out, "overload", valid));
    } else if (!proto_parse_cmd(line, &c, &name)) {
        cmds_bad++;
        write_out(proto_fmt_ack(out, sizeof out, name, false));
    } else if (xQueueSend(cmdQ, &c, 0) != pdTRUE) {
        cmds_dropped++;          // detection is behind: the laptop retries on ok false
        write_out(proto_fmt_ack(out, sizeof out, name, false));
    } else {
        cmds_ok++;
    }
}

static void poll_rx(void)
{
    uint8_t buf[64];
    int n;

    while ((n = uart_read_bytes(HOST_UART, buf, sizeof buf, 0)) > 0) {
        for (int i = 0; i < n; i++) {
            if (linebuf_push(&rx, (char)buf[i]))
                handle_line(rx.buf);
        }
    }
}

void host_task(void *arg)
{
    (void)arg;
    uart_init();

    hostmsg_t m;
    for (;;) {
        // Wake for the next outgoing message, or every POLL_MS to read commands
        if (xQueueReceive(hostTxQ, &m, pdMS_TO_TICKS(POLL_MS)) == pdTRUE) {
            do {
                handle_msg(&m);
            } while (xQueueReceive(hostTxQ, &m, 0) == pdTRUE);
        }
        poll_rx();
    }
}
