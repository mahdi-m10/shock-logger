// Output task (A2): flashes the LED (and an optional buzzer) in a pattern
// that says which event happened, and handles the re-arm button.
//
// Runs at PRIO_OUTPUT (3): above the host task, so a slow laptop link can
// never delay the alarm, and below sampling and detection, which must not
// miss samples. The LED goes on as soon as an event arrives.
//
// Button: an interrupt on both edges, debounced in the ISR (debounce.h).
// A press sends CMD_ARM to cmdQ; detection re-arms and acks it.

#include "shared.h"
#include "pins.h"
#include "debounce.h"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "soc/gpio_reg.h"

#define USE_BUZZER   0               // 1 if an active buzzer is fitted on PIN_BUZZER
#define DEBOUNCE_US  (50 * 1000)     // a press counts after 50 ms of quiet on the line
#define ALERT_MS     5000            // how long a pattern repeats after an event

_Static_assert(PIN_BUTTON < 32, "the button ISR reads GPIO_IN_REG, which holds GPIO 0-31");

volatile uint32_t g_alarm_last_us;   // last delay from detection deciding to the LED turning on
volatile uint32_t g_alarm_max_us;    // longest such delay

// A pattern is a list of on/off times in ms, starting with on, repeated
// until ALERT_MS is up. Each event type has its own, so you can tell them
// apart without the laptop. Each list has an even length, so every repeat
// starts with on.
static const uint16_t knock_steps[] = { 100, 100, 100, 700 };            // two short flashes
static const uint16_t drop_steps[]  = { 100, 100, 100, 100, 100, 500 };  // three short flashes
static const uint16_t tip_steps[]   = { 700, 300 };                      // one long flash

typedef struct {
    const uint16_t *steps;
    size_t          count;
} pattern_t;

#define PATTERN(a) ((pattern_t){ (a), sizeof(a) / sizeof((a)[0]) })

static pattern_t pattern_for(event_type_t t)
{
    switch (t) {
    case EVT_KNOCK: return PATTERN(knock_steps);
    case EVT_DROP:  return PATTERN(drop_steps);
    case EVT_TIP:   return PATTERN(tip_steps);
    default:        return (pattern_t){ NULL, 0 };
    }
}

static void set_alarm(bool on)
{
    gpio_set_level(PIN_LED, on);
#if USE_BUZZER
    gpio_set_level(PIN_BUZZER, on);
#endif
}

// Plays the pattern for *e. If a newer event arrives meanwhile, stores it in
// *e and returns true so the caller plays that one instead, straight away.
static bool play(event_t *e)
{
    pattern_t p = pattern_for(e->type);
    if (p.count == 0)
        return false;

    TickType_t start = xTaskGetTickCount();
    for (size_t i = 0; xTaskGetTickCount() - start < pdMS_TO_TICKS(ALERT_MS); i++) {
        set_alarm(i % 2 == 0);                   // even steps on, odd steps off
        if (i == 0) {
            uint32_t d = (uint32_t)esp_timer_get_time() - e->t_us;
            g_alarm_last_us = d;
            if (d > g_alarm_max_us) g_alarm_max_us = d;
        }
        if (xQueueReceive(eventQ, e, pdMS_TO_TICKS(p.steps[i % p.count])) == pdTRUE)
            return true;
    }
    set_alarm(false);
    return false;
}

// ---- Re-arm button ---------------------------------------------------------

static debounce_t button;   // only the ISR touches it

static void IRAM_ATTR button_isr(void *arg)
{
    (void)arg;
    // Pull-up: low means pressed. Read the register directly: it is in IRAM.
    bool low = ((REG_READ(GPIO_IN_REG) >> PIN_BUTTON) & 1u) == 0;
    if (!debounce_edge(&button, low, esp_timer_get_time(), DEBOUNCE_US))
        return;

    cmd_t c = { .kind = CMD_ARM };
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR(cmdQ, &c, &woken);         // queue full: this press is lost, press again
    if (woken)
        portYIELD_FROM_ISR();
}

static void outputs_init(void)
{
    uint64_t pins = 1ULL << PIN_LED;
#if USE_BUZZER
    pins |= 1ULL << PIN_BUZZER;
#endif
    const gpio_config_t io = { .pin_bit_mask = pins, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&io));
    set_alarm(false);
}

static void button_init(void)
{
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_BUTTON,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .intr_type    = GPIO_INTR_ANYEDGE,       // both edges: every bounce restarts the quiet time
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_ERR_INVALID_STATE)            // INVALID_STATE: already installed elsewhere
        ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BUTTON, button_isr, NULL));
}

void output_task(void *arg)
{
    (void)arg;
    outputs_init();
    button_init();                               // cmdQ exists already: created in app_main

    event_t e;
    for (;;) {
        if (xQueueReceive(eventQ, &e, portMAX_DELAY) != pdTRUE)
            continue;
        while (play(&e)) {
            // a newer event arrived during the pattern: play it instead
        }
    }
}
