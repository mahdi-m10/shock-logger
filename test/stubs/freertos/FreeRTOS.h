#pragma once
// Stand-in for the laptop unit tests only: just enough for shared.h to
// compile. The modules under test never call FreeRTOS.
typedef void *QueueHandle_t;
typedef void *QueueSetHandle_t;
