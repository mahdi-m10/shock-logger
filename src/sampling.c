// Sampling task and timer ISR.
// TODO: 200 Hz hardware timer; the ISR only toggles PIN_SCOPE_A and calls
// vTaskNotifyGiveFromISR on this task. The task reads the sensor, pushes the
// sample into the ring buffer and sends it to sampleQ. Never block on sampleQ.
#include "shared.h"

void sampling_task(void *arg)
{
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}
