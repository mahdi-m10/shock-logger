// Stats task and overload test (A4).
//
// Every STATS_PERIOD_MS the stats task measures each task's share of the CPU
// over the last period and the least free stack it has had, and posts these
// with the sampling timing counters to the host task (HM_STATS). The host
// task sends them to the laptop as a "stats" line (docs/protocol.md). The
// slides' CPU load and stack figures come from these lines.
//
// Overload test: a busy task pinned to each core at OVERLOAD_PRIO, switched
// on and off from the laptop ({"cmd":"overload","value":1}). Being below
// every real task, they take all the CPU the real tasks leave, so the
// sampling counters show whether the 200 Hz deadline still holds with both
// cores full.

#include "shared.h"
#include "stats.h"

#include <string.h>
#include "esp_timer.h"

#define OVERLOAD_PRIO     1    // the lowest real priority. Above PRIO_SAMPLING, sampling would miss ticks
#define OVERLOAD_BUSY_MS  19   // spin this long, then sleep one tick, so the idle tasks still
                               // run about 5 % of the time and the task watchdog stays quiet
#define HOG_STACK         2048

_Static_assert(portNUM_PROCESSORS == 2, "one overload task per core: the ESP32 has two");

static stats_t      snap;                       // what the host task sends
static TaskStatus_t sys[STATS_MAX_TASKS];       // static: too big for this task's stack

// Each task's run-time counter at the last snapshot, to work out how long
// it ran during this period
static struct {
    UBaseType_t                 num;
    configRUN_TIME_COUNTER_TYPE run;
} prev[STATS_MAX_TASKS];
static size_t                      n_prev;
static configRUN_TIME_COUNTER_TYPE prev_total;

static TaskHandle_t  hogs[2];
static volatile bool overload;

static configRUN_TIME_COUNTER_TYPE prev_run(UBaseType_t num)
{
    for (size_t i = 0; i < n_prev; i++)
        if (prev[i].num == num)
            return prev[i].run;
    return 0;                                   // a new task: it ran only since it started
}

// Copies the sampling counters, then starts new min/max figures, so each
// report shows the period, wake and work extremes of its own 5 s only. Done
// before uxTaskGetSystemState(), which blocks interrupts while it walks the
// task list: if that delays a tick, the delay shows in the next report.
// Overruns, drops and I2C errors stay counts since boot.
static void take_timing(void)
{
    uint32_t min = g_period_min_us;
    snap.period_min_us = (min == UINT32_MAX) ? 0 : min;   // 0: no ticks measured
    snap.period_max_us = g_period_max_us;
    snap.wake_max_us   = g_wake_max_us;
    snap.work_max_us   = g_work_max_us;
    g_period_min_us = UINT32_MAX;
    g_period_max_us = 0;
    g_wake_max_us   = 0;
    g_work_max_us   = 0;
    // A sample in between may update a figure just before it is reset; at
    // worst one sample is left out of one report.

    snap.overruns   = g_sample_overruns;
    snap.drops      = g_sample_drops;
    snap.i2c_errors = g_i2c_errors;

    // Alarm delay: copied, not reset, so the max stays since boot.
    snap.alarm_last_us = g_alarm_last_us;
    snap.alarm_max_us  = g_alarm_max_us;
}

static void take_snapshot(void)
{
    take_timing();

    configRUN_TIME_COUNTER_TYPE total;
    UBaseType_t n = uxTaskGetSystemState(sys, STATS_MAX_TASKS, &total);   // 0 if sys is too small

    // The counters are in µs of esp_timer time and wrap after about 71 min.
    // Unsigned subtraction still gives the right difference across a wrap.
    configRUN_TIME_COUNTER_TYPE elapsed = total - prev_total;
    prev_total = total;
    snap.period_ms = elapsed / 1000;

    snap.n_tasks = n;
    for (UBaseType_t i = 0; i < n; i++) {
        task_stat_t *t = &snap.task[i];
        strlcpy(t->name, sys[i].pcTaskName, sizeof t->name);
        configRUN_TIME_COUNTER_TYPE ran = sys[i].ulRunTimeCounter - prev_run(sys[i].xTaskNumber);
        t->cpu_permille = elapsed ? (uint16_t)((uint64_t)ran * 1000 / elapsed) : 0;
        t->stack_free = sys[i].usStackHighWaterMark;   // bytes: ESP-IDF counts stacks in bytes
    }
    for (UBaseType_t i = 0; i < n; i++) {
        prev[i].num = sys[i].xTaskNumber;
        prev[i].run = sys[i].ulRunTimeCounter;
    }
    n_prev = n;

    snap.overload = overload;
}

// ---- Overload test ---------------------------------------------------------

static void hog_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!overload) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);   // sleep until switched on
            continue;
        }
        int64_t end = esp_timer_get_time() + OVERLOAD_BUSY_MS * 1000;
        while (esp_timer_get_time() < end) {
            // burn CPU
        }
        vTaskDelay(1);
    }
}

void stats_set_overload(bool on)
{
    overload = on;
    for (int core = 0; core < 2; core++)
        if (on && hogs[core] != NULL)
            xTaskNotifyGive(hogs[core]);
}

void stats_task(void *arg)
{
    (void)arg;
    xTaskCreatePinnedToCore(hog_task, "hog0", HOG_STACK, NULL, OVERLOAD_PRIO, &hogs[0], 0);
    xTaskCreatePinnedToCore(hog_task, "hog1", HOG_STACK, NULL, OVERLOAD_PRIO, &hogs[1], 1);

    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(STATS_PERIOD_MS));
        if (snap.busy)
            continue;                    // the last one is not sent yet: skip this period
        take_snapshot();
        snap.busy = true;
        hostmsg_t m = { .kind = HM_STATS, .stats = &snap };
        if (xQueueSend(hostTxQ, &m, 0) != pdTRUE)
            snap.busy = false;           // queue full: never wait, try next period
    }
}
