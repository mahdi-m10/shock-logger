// Detection task: state machine and classification.
// Waits on detectionSet (sampleQ + cmdQ). See docs in the plan for the rules
// and the state machine (calibrating, armed, capturing, reported, fault).
#include "shared.h"

void detection_task(void *arg)
{
    for (;;) {
        QueueSetMemberHandle_t m = xQueueSelectFromSet(detectionSet, portMAX_DELAY);
        if (m == sampleQ) {
            sample_t s;
            xQueueReceive(sampleQ, &s, 0);
            // TODO: state machine
        } else if (m == cmdQ) {
            cmd_t c;
            xQueueReceive(cmdQ, &c, 0);
            // TODO: arm, reset, set threshold, status; reply with HM_ACK
        }
    }
}
