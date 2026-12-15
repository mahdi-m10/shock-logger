// Sampling task and 200 Hz timer ISR.
//
// A hardware timer fires every 5 ms. The ISR does the minimum: it records the
// time, toggles the scope pin and wakes this task with a task notification.
// All I2C reading happens here in the task, never in the ISR.
#include <stdio.h>
#include "shared.h"
#include "pins.h"
#include "sensor.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "driver/gptimer.h"

#define SAMPLING_DEBUG 0   // set to 0 once the timing looks right

// Timing evidence, read by the stats task and the slides
volatile uint32_t g_sample_overruns;   // ticks that arrived while still busy
volatile uint32_t g_sample_drops;      // samples lost because sampleQ was full
volatile uint32_t g_i2c_errors;        // failed sensor reads
volatile uint32_t g_period_min_us = UINT32_MAX;
volatile uint32_t g_period_max_us;
volatile uint32_t g_wake_max_us;       // longest delay from timer tick to task start
volatile uint32_t g_work_max_us;       // longest time to read and queue one sample

static TaskHandle_t sampling_handle;
static volatile int64_t isr_time_us;   // when the last tick fired

// Runs in interrupt context every 5 ms. Keep it tiny.
static bool IRAM_ATTR on_timer(gptimer_handle_t t,
                               const gptimer_alarm_event_data_t *ev, void *arg)
{
    static int level;
    BaseType_t woken = pdFALSE;

    isr_time_us = esp_timer_get_time();
    gpio_set_level(PIN_SCOPE_A, level ^= 1);      // one edge per tick
    vTaskNotifyGiveFromISR(sampling_handle, &woken);
    return woken == pdTRUE;                       // switch to the task right away
}

static void start_timer(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_SCOPE_A,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&io);

    gptimer_handle_t timer;
    gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,                 // 1 tick = 1 us
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&cfg, &timer));

    gptimer_alarm_config_t alarm = {
        .alarm_count = SAMPLE_PERIOD_US,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,       // repeat every period
    };
    ESP_ERROR_CHECK(gptimer_set_alarm_action(timer, &alarm));

    gptimer_event_callbacks_t cbs = { .on_alarm = on_timer };
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(timer, &cbs, NULL));
    ESP_ERROR_CHECK(gptimer_enable(timer));
    ESP_ERROR_CHECK(gptimer_start(timer));
}

#if SAMPLING_DEBUG
// Priority 1, so the printing can never delay sampling. It only shows
// numbers while we check the timing; remove with SAMPLING_DEBUG 0.
static void debug_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        printf("period min %u max %u us, wake max %u us, work max %u us, "
               "overruns %u, drops %u, i2c errors %u\n",
               (unsigned)g_period_min_us, (unsigned)g_period_max_us,
               (unsigned)g_wake_max_us, (unsigned)g_work_max_us,
               (unsigned)g_sample_overruns, (unsigned)g_sample_drops,
               (unsigned)g_i2c_errors);
    }
}
#endif

void sampling_task(void *arg)
{
    sampling_handle = xTaskGetCurrentTaskHandle();

    // Start-up: the board must be flat and still for the calibration.
    while (sensor_init() != ESP_OK || sensor_calibrate() != ESP_OK)
        vTaskDelay(pdMS_TO_TICKS(500));           // retry until the sensor answers

#if SAMPLING_DEBUG
    xTaskCreate(debug_task, "sdbg", 2048, NULL, 1, NULL);
#endif

    // Create the timer from this task so its interrupt runs on this core.
    start_timer();

    int64_t last_tick_us = 0;
    bool discard_next = false;

    for (;;) {
        // Sleeps until the ISR notifies. The value is how many ticks arrived
        // since the last call; more than 1 means a deadline was missed.
        uint32_t ticks = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (ticks > 1) g_sample_overruns += ticks - 1;

        int64_t woke_us = esp_timer_get_time();
        int64_t tick_us = isr_time_us;
        uint32_t wake = (uint32_t)(woke_us - tick_us);   // tick to task start
        if (wake > g_wake_max_us) g_wake_max_us = wake;
        if (last_tick_us != 0) {
            uint32_t period = (uint32_t)(tick_us - last_tick_us);
            if (period < g_period_min_us) g_period_min_us = period;
            if (period > g_period_max_us) g_period_max_us = period;
        }
        last_tick_us = tick_us;

        sample_t s;
        if (sensor_read(&s) != ESP_OK) {
            g_i2c_errors++;
            sensor_recover();                     // wake and configure again
            discard_next = true;                  // first sample after an error is not trusted
            continue;
        }
        if (discard_next) { discard_next = false; continue; }

        if (xQueueSend(sampleQ, &s, 0) != pdTRUE)  // never block: a full queue drops
            g_sample_drops++;

        uint32_t work = (uint32_t)(esp_timer_get_time() - woke_us);   // read plus queue
        if (work > g_work_max_us) g_work_max_us = work;
    }
}
