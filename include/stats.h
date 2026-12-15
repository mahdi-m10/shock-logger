#pragma once
// Run-time stats (A4). Every STATS_PERIOD_MS the stats task fills a stats_t
// and posts it to the host task (HM_STATS), which sends it to the laptop as
// a "stats" line (docs/protocol.md). Plain data, so host_proto.c can format
// it in the laptop unit tests.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "shared.h"

#define STATS_PERIOD_MS 5000
#define STATS_MAX_TASKS 20     // the system has about 15, counting ESP-IDF's own
#define STATS_NAME_LEN  16     // CONFIG_FREERTOS_MAX_TASK_NAME_LEN

typedef struct {
    char     name[STATS_NAME_LEN];
    uint16_t cpu_permille;     // share of one core over the last period, in tenths of a percent
    uint32_t stack_free;       // least free stack since the task started, in bytes
} task_stat_t;

struct stats {
    volatile bool busy;        // set when posted; the host task clears it once sent
    uint32_t    period_ms;     // time the CPU shares cover
    bool        overload;      // the overload test is running
    size_t      n_tasks;
    task_stat_t task[STATS_MAX_TASKS];

    // Sampling timing (shared.h): period, wake and work extremes since the
    // last report; overruns, drops and I2C errors since boot
    uint32_t period_min_us, period_max_us, wake_max_us, work_max_us;
    uint32_t overruns, drops, i2c_errors;

    // Alarm delay (shared.h): detection deciding to the LED turning on.
    // Both are since boot, so the max is not reset between reports.
    uint32_t alarm_last_us, alarm_max_us;
};

// Starts or stops the overload test: busy tasks at low priority on both cores.
void stats_set_overload(bool on);
