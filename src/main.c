#include "shared.h"
#include "pins.h"

uint16_t      g_window[WINDOW_SAMPLES];
volatile bool g_window_busy = false;

QueueHandle_t    sampleQ, eventQ, hostTxQ, cmdQ;
QueueSetHandle_t detectionSet;

#define CORE_RT    1   // real-time path: sampling, detection, output
#define CORE_COMMS 0   // host link and statistics (and the ESP-IDF system tasks)

void app_main(void)
{
    sampleQ = xQueueCreate(32, sizeof(sample_t));
    eventQ  = xQueueCreate(8,  sizeof(event_t));
    hostTxQ = xQueueCreate(8,  sizeof(hostmsg_t));
    cmdQ    = xQueueCreate(8,  sizeof(cmd_t));

    detectionSet = xQueueCreateSet(32 + 8);
    xQueueAddToSet(sampleQ, detectionSet);
    xQueueAddToSet(cmdQ, detectionSet);

    // Stack sizes are first guesses. Check them with uxTaskGetStackHighWaterMark().
    xTaskCreatePinnedToCore(sampling_task,  "sampling",  3072, NULL, PRIO_SAMPLING,  NULL, CORE_RT);
    xTaskCreatePinnedToCore(detection_task, "detection", 4096, NULL, PRIO_DETECTION, NULL, CORE_RT);
    xTaskCreatePinnedToCore(output_task,    "output",    2048, NULL, PRIO_OUTPUT,    NULL, CORE_RT);
    xTaskCreatePinnedToCore(host_task,      "host",      4096, NULL, PRIO_HOST,      NULL, CORE_COMMS);
    xTaskCreatePinnedToCore(stats_task,     "stats",     3072, NULL, PRIO_STATS,     NULL, CORE_COMMS);
}
