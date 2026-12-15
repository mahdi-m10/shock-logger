// Detection task: state machine, window capture and classification.
//
// Drop:  an impact preceded by free fall: at least 25 ms of total acceleration
//        below 0.5 g within the 300 ms before the impact (they need not be in a row,
//        because the sensor's filter smooths a short fall).
// Knock: an impact with no free fall before it.
// Tip:   the board stays tilted past a limit for at least 500 ms.
// Fault: no samples arrive for 100 ms (the sensor stopped answering).
//
// This task owns the ring buffer: it pushes every sample it receives, and it
// is the only one that reads it. That keeps the stream in order and avoids a
// race with the sampling task.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "shared.h"
#include "pins.h"
#include "ringbuf.h"
#include "esp_timer.h"
#include "driver/gpio.h"

#define DETECTION_DEBUG 0   // prints events and re-arms by itself; set to 0 when integrating

#define MS_TO_SAMPLES(ms)   ((ms) * SAMPLE_RATE_HZ / 1000)
#define FF_LOOKBACK         MS_TO_SAMPLES(300)   // how far back before the impact to look
#define FF_MIN_COUNT        MS_TO_SAMPLES(25)    // free-fall samples needed in that time
#define TILT_HOLD_SAMPLES   MS_TO_SAMPLES(500)   // tilt must be held this long
#define STILL_MIN_MG        800                  // tilt is only measured when the board is
#define STILL_MAX_MG        1200                 // nearly still (total close to 1 g)
#define FAULT_TIMEOUT_MS    100                  // no samples for this long = sensor fault

// Thresholds, changeable at run time with the set command
static int32_t freefall_mg = 500;
static int32_t impact_mg   = 2500;
static int32_t tilt_deg    = 45;

static sys_state_t state = ST_CALIBRATING;
static sample_t    snap[PRE_SAMPLES];   // copy of the ring buffer at the trigger
static int         post_count;          // samples captured since the trigger
static event_t     pending;             // the event waiting for its window
static int         status_count;        // counts samples to send a status each second

// Tracker used while armed
static int  tilt_run;      // consecutive still samples tilted past the limit

#if DETECTION_DEBUG
static int  rearm_count;
static const char *name_of(event_type_t t)
{
    return t == EVT_DROP ? "drop" : t == EVT_KNOCK ? "knock" : t == EVT_TIP ? "tip" : "none";
}
#endif

static uint16_t mag_mg(const sample_t *s)
{
    float x = s->ax_mg, y = s->ay_mg, z = s->az_mg;
    return (uint16_t)sqrtf(x * x + y * y + z * z);   // total acceleration, any orientation
}

// Angle between the board's z axis and gravity, in degrees. Flat = 0.
// Assumes the board was calibrated lying flat (z up).
static float tilt_of(const sample_t *s, uint16_t mag)
{
    float c = (float)s->az_mg / (float)mag;
    if (c > 1.0f) c = 1.0f;
    if (c < -1.0f) c = -1.0f;
    return acosf(c) * 57.29578f;
}

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// Queue a message for the host. Never blocks: if the queue is full the
// message is dropped, so a slow or missing laptop cannot hold detection up.
static bool send_host(const hostmsg_t *m)
{
    return xQueueSend(hostTxQ, m, 0) == pdTRUE;
}

static void send_status(void)
{
    hostmsg_t m = { .kind = HM_STATUS, .state = state };
    send_host(&m);
}

static void send_ack(const char *name, bool ok)
{
    hostmsg_t m = { .kind = HM_ACK, .ack_cmd = name, .ack_ok = ok };
    send_host(&m);
}

static void reset_trackers(void)
{
    tilt_run = 0;
}

static void arm(void)
{
    reset_trackers();
    state = ST_ARMED;
}

static void trigger(event_type_t type, uint16_t mag)
{
    static int level;
    gpio_set_level(PIN_SCOPE_B, level ^= 1);     // scope pin B: moment the event is decided

    ringbuf_snapshot(snap);                      // the 1 s before, oldest first
    for (int i = 0; i < PRE_SAMPLES; i++)
        g_window[i] = mag_mg(&snap[i]);          // the newest sample is the last one
    post_count = 0;

    // An impact is a drop if free fall came just before it. The newest sample
    // (the impact itself) is left out.
    int low = 0;
    for (int i = PRE_SAMPLES - 1 - FF_LOOKBACK; i < PRE_SAMPLES - 1; i++)
        if (g_window[i] < freefall_mg) low++;
    if (type == EVT_KNOCK && low >= FF_MIN_COUNT) type = EVT_DROP;

    pending.type    = type;
    pending.t_ms    = now_ms();
    pending.peak_mg = mag;

    pending.t_us = (uint32_t)esp_timer_get_time();
    xQueueSend(eventQ, &pending, 0);             // the alarm must not wait for the 1 s capture
    state = ST_CAPTURING;
#if DETECTION_DEBUG
    printf("TRIGGER %s %u mg, free-fall samples %d of %d\n",
           name_of(type), (unsigned)mag, low, FF_LOOKBACK);
#endif
}

static void finish_capture(void)
{
    uint16_t peak = 0;
    for (int i = 0; i < WINDOW_SAMPLES; i++)
        if (g_window[i] > peak) peak = g_window[i];
    pending.peak_mg = peak;

    hostmsg_t ev = { .kind = HM_EVENT, .event = pending };
    send_host(&ev);

    hostmsg_t win = { .kind = HM_WINDOW, .window = g_window };
    g_window_busy = true;                        // host clears it after the last byte
    if (!send_host(&win)) g_window_busy = false; // queue full: nobody will clear it
    state = ST_REPORTED;
#if DETECTION_DEBUG
    printf("CAPTURED peak %u mg\n", (unsigned)peak);
    rearm_count = 0;
#endif
}

// Runs for every sample while armed.
static void check_armed(const sample_t *s, uint16_t mag)
{
    if (g_window_busy) return;                   // the last window is still being sent

    // Impact: trigger() decides whether it was a drop or a knock
    if (mag > impact_mg) {
        trigger(EVT_KNOCK, mag);
        return;
    }

    // Tilt: only measured when nearly still, so shaking does not count
    if (mag >= STILL_MIN_MG && mag <= STILL_MAX_MG && tilt_of(s, mag) > tilt_deg) {
        if (++tilt_run >= TILT_HOLD_SAMPLES) trigger(EVT_TIP, mag);
    } else {
        tilt_run = 0;
    }
}

static void handle_sample(const sample_t *s)
{
    ringbuf_push(s);
    uint16_t mag = mag_mg(s);

    if (++status_count >= SAMPLE_RATE_HZ) { status_count = 0; send_status(); }

    switch (state) {
    case ST_CALIBRATING:                         // sampling task already calibrated
    case ST_FAULT:                               // samples are back: the sensor recovered
#if DETECTION_DEBUG
        if (state == ST_FAULT) printf("RECOVERED\n");
#endif
        arm();
        break;
    case ST_ARMED:
        check_armed(s, mag);
        break;
    case ST_CAPTURING:
        g_window[PRE_SAMPLES + post_count++] = mag;
        if (post_count >= POST_SAMPLES) finish_capture();
        break;
    case ST_REPORTED:
#if DETECTION_DEBUG
        if (++rearm_count >= 2 * SAMPLE_RATE_HZ) arm();   // test only
#endif
        break;
    }
}

static void handle_command(const cmd_t *c)
{
    switch (c->kind) {
    case CMD_ARM:
        if (state == ST_REPORTED || state == ST_ARMED) { arm(); send_ack("arm", true); }
        else send_ack("arm", false);             // not allowed while capturing or in fault
        break;
    case CMD_RESET:
        arm();
        send_ack("reset", true);
        break;
    case CMD_SET: {
        bool ok = c->value > 0;
        if (ok) {
            switch (c->param) {
            case PARAM_FREEFALL_MG: freefall_mg = c->value; break;
            case PARAM_IMPACT_MG:   impact_mg   = c->value; break;
            case PARAM_TILT_DEG:    tilt_deg    = c->value; break;
            default: ok = false;
            }
        }
        send_ack("set", ok);
        break;
    }
    case CMD_STATUS:
        send_status();
        send_ack("status", true);
        break;
    }
}

void detection_task(void *arg)
{
    gpio_config_t io = { .pin_bit_mask = 1ULL << PIN_SCOPE_B, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&io);

    for (;;) {
        // Sleep until either queue has something: a sample or a command.
        // The timeout notices a sensor that has stopped delivering samples.
        QueueSetMemberHandle_t who =
            xQueueSelectFromSet(detectionSet, pdMS_TO_TICKS(FAULT_TIMEOUT_MS));

        if (who == NULL) {
            if (state != ST_CALIBRATING && state != ST_FAULT) {
                state = ST_FAULT;
                send_status();
#if DETECTION_DEBUG
                printf("FAULT: no samples\n");
#endif
            }
        } else if (who == sampleQ) {
            sample_t s;
            if (xQueueReceive(sampleQ, &s, 0) == pdTRUE) handle_sample(&s);
        } else if (who == cmdQ) {
            cmd_t c;
            if (xQueueReceive(cmdQ, &c, 0) == pdTRUE) handle_command(&c);
        }
    }
}
