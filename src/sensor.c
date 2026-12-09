// MPU-6050 driver.
// TODO: move the working mpu_test code here (new driver/i2c_master.h API).
// Needed: wake (0x6B = 0x01), range +/-8 g (0x1C = 0x10), low-pass filter
// (0x1A), startup offset calibration, retry and re-init after an I2C error.
#include "sensor.h"

esp_err_t sensor_init(void)      { return ESP_OK; }
esp_err_t sensor_calibrate(void) { return ESP_OK; }
esp_err_t sensor_recover(void)   { return ESP_OK; }

esp_err_t sensor_read(sample_t *out)
{
    out->ax_mg = 0; out->ay_mg = 0; out->az_mg = 1000;  // fake: board flat
    out->t_us = 0;
    return ESP_OK;
}
