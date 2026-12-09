// Output task (LED, optional buzzer) and button ISR.
// TODO: LED pattern per event type from eventQ. Button ISR on PIN_BUTTON
// (falling edge, 50 ms debounce) sends {CMD_ARM} to cmdQ with
// xQueueSendFromISR. Pins are in pins.h.
#include "shared.h"

void output_task(void *arg)
{
    event_t e;
    for (;;) {
        if (xQueueReceive(eventQ, &e, portMAX_DELAY) == pdTRUE) {
            // TODO: set LED pattern for e.type
        }
    }
}
