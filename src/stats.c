// Stats task and overload test.
// TODO: every 5 s print vTaskGetRunTimeStats() and
// uxTaskGetStackHighWaterMark() per task (record, print later from here).
// Add a switchable busy loop at priority 1 for the overload test.
#include "shared.h"

void stats_task(void *arg)
{
    for (;;) vTaskDelay(pdMS_TO_TICKS(5000));
}
