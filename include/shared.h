#pragma once
// Shared interfaces. Change this file only through a pull request that both
// people have read, because both halves depend on it.

#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

// ---- Timing and buffer sizes -------------------------------------------
#define SAMPLE_RATE_HZ    200
#define SAMPLE_PERIOD_US  5000                 // 1 / 200 Hz
#define PRE_SAMPLES       200                  // 1 s before the trigger
#define POST_SAMPLES      200                  // 1 s after the trigger
#define WINDOW_SAMPLES    (PRE_SAMPLES + POST_SAMPLES)

// ---- Task priorities (higher number runs first; idle is 0) -------------
#define PRIO_SAMPLING  5
#define PRIO_DETECTION 4
#define PRIO_OUTPUT    3
#define PRIO_HOST      2
#define PRIO_STATS     1

// ---- Data types ---------------------------------------------------------
// One accelerometer sample, offset removed, in milli-g (+/-16 g fits int16).
typedef struct {
    int16_t  ax_mg, ay_mg, az_mg;
    uint32_t t_us;                 // esp_timer_get_time() when read
} sample_t;

typedef enum { EVT_NONE = 0, EVT_DROP, EVT_KNOCK, EVT_TIP } event_type_t;

typedef enum {
    ST_CALIBRATING = 0, ST_ARMED, ST_CAPTURING, ST_REPORTED, ST_FAULT
} sys_state_t;

// detection -> output (eventQ)
typedef struct {
    event_type_t type;
    uint32_t     t_ms;             // time since boot
    uint16_t     peak_mg;          // peak total acceleration
    uint32_t     t_us;             // esp_timer time when detection decided
} event_t;

// host -> detection (cmdQ). The button ISR also sends CMD_ARM here.
typedef enum { CMD_ARM = 0, CMD_RESET, CMD_SET, CMD_STATUS } cmd_kind_t;

typedef enum {
    PARAM_FREEFALL_MG = 0,   // default 500
    PARAM_IMPACT_MG,         // default 2500
    PARAM_TILT_DEG,          // default 45
    PARAM_COUNT
} param_id_t;

typedef struct {
    cmd_kind_t kind;
    param_id_t param;        // only for CMD_SET
    int32_t    value;        // only for CMD_SET
} cmd_t;

// detection -> host (hostTxQ)
typedef enum { HM_STATUS = 0, HM_EVENT, HM_WINDOW, HM_ACK, HM_STATS } hostmsg_kind_t;

typedef struct stats stats_t;   // run-time stats snapshot, defined in stats.h

typedef struct {
    hostmsg_kind_t kind;
    sys_state_t    state;    // HM_STATUS
    event_t        event;    // HM_EVENT
    const uint16_t *window;  // HM_WINDOW: WINDOW_SAMPLES values of total acceleration in mg
    const char     *ack_cmd; // HM_ACK: command name (string literal)
    bool           ack_ok;   // HM_ACK
    stats_t        *stats;   // HM_STATS: from the stats task; the host task clears stats->busy
} hostmsg_t;

// The window buffer is static and owned by detection. Detection sets
// g_window_busy before posting HM_WINDOW; the host task clears it after the
// last byte is written. Detection must not overwrite the window while busy.
extern uint16_t      g_window[WINDOW_SAMPLES];
extern volatile bool g_window_busy;

// Timing evidence counters, written by the sampling task
extern volatile uint32_t g_sample_overruns;  // 200 Hz ticks that arrived while still busy
extern volatile uint32_t g_sample_drops;     // samples lost because sampleQ was full
extern volatile uint32_t g_i2c_errors;       // failed sensor reads
extern volatile uint32_t g_period_min_us;    // shortest gap between ticks
extern volatile uint32_t g_period_max_us;    // longest gap between ticks
extern volatile uint32_t g_wake_max_us;      // longest delay from tick to task start
extern volatile uint32_t g_work_max_us;      // longest time to read and queue one sample
extern volatile uint32_t g_alarm_last_us, g_alarm_max_us;  // detection decides -> LED on

// ---- Queues (created in main.c) ----------------------------------------
extern QueueHandle_t sampleQ;   // sampling  -> detection, sample_t
extern QueueHandle_t eventQ;    // detection -> output,    event_t
extern QueueHandle_t hostTxQ;   // detection -> host,      hostmsg_t
extern QueueHandle_t cmdQ;      // host/button ISR -> detection, cmd_t
extern QueueSetHandle_t detectionSet;  // detection waits on sampleQ + cmdQ

// ---- Task entry points (one file each) ---------------------------------
void sampling_task(void *arg);
void detection_task(void *arg);
void output_task(void *arg);
void host_task(void *arg);
void stats_task(void *arg);
