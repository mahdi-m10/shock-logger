#pragma once
// MPU-6050 driver
#include "esp_err.h"
#include "shared.h"

esp_err_t sensor_init(void);                  // I2C, wake, +/-16 g, low-pass filter
esp_err_t sensor_calibrate(void);             // average 1 s while still -> offsets
esp_err_t sensor_read(sample_t *out);         // one sample in mg, offset removed
esp_err_t sensor_recover(void);               // re-init after an I2C error
