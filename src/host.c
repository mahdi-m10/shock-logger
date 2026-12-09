// Host task: JSON over UART0 at 115200.
// TODO: read hostTxQ and write one JSON line per message; read lines from the
// laptop, parse commands and send them to cmdQ. Never block when no laptop is
// connected: if hostTxQ is full the producer drops, if a write cannot finish,
// skip it. Clear g_window_busy after the last byte of a window is written.
// Message format: docs/protocol.md
#include "shared.h"

void host_task(void *arg)
{
    for (;;) vTaskDelay(pdMS_TO_TICKS(20));
}
