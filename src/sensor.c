// MPU-6050 driver: I2C setup, wake, +/-16 g range, low-pass filter,
// startup offset calibration, one-sample read in milli-g, and recovery.
#include "sensor.h"
#include "pins.h"
#include "esp_timer.h"
#include "driver/i2c_master.h"

#define MPU_ADDR        0x68
#define REG_DLPF        0x1A   // low-pass filter setting
#define REG_ACCEL_CFG   0x1C   // accelerometer range
#define REG_ACCEL_OUT   0x3B   // first of 6 accel bytes (X, Y, Z, big-endian)
#define REG_PWR_MGMT_1  0x6B   // wake from sleep
#define REG_WHO_AM_I    0x75   // reads back 0x68

#define ACCEL_RANGE_16G 0x18   // 2048 counts per g
#define DLPF_94HZ       0x02   // accel bandwidth about 94 Hz (tune if knocks look flat)
#define COUNTS_PER_G    2048
#define I2C_TIMEOUT_MS  10     // short on purpose: a hang must not eat the 5 ms period

#define CAL_SAMPLES     200    // 200 samples at 5 ms = 1 s

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t dev;
static int16_t off_x_mg, off_y_mg, off_z_mg;   // offsets found by sensor_calibrate()

static esp_err_t write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(dev, buf, 2, I2C_TIMEOUT_MS);
}

// Write the sensor's settings. Used at start-up and again after an error,
// because a glitch can leave the sensor asleep or back at its defaults.
static esp_err_t configure(void)
{
    uint8_t reg = REG_WHO_AM_I, id = 0;
    esp_err_t e = i2c_master_transmit_receive(dev, &reg, 1, &id, 1, I2C_TIMEOUT_MS);
    if (e != ESP_OK) return e;
    if (id != MPU_ADDR) return ESP_ERR_NOT_FOUND;   // wrong chip on the bus

    if ((e = write_reg(REG_PWR_MGMT_1, 0x01)) != ESP_OK) return e;  // wake, gyro-X clock
    vTaskDelay(pdMS_TO_TICKS(20));
    if ((e = write_reg(REG_DLPF, DLPF_94HZ)) != ESP_OK) return e;
    return write_reg(REG_ACCEL_CFG, ACCEL_RANGE_16G);
}

esp_err_t sensor_init(void)
{
    if (!bus) {
        i2c_master_bus_config_t bus_cfg = {
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .i2c_port = I2C_NUM_0,
            .sda_io_num = PIN_SDA,
            .scl_io_num = PIN_SCL,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        esp_err_t e = i2c_new_master_bus(&bus_cfg, &bus);
        if (e != ESP_OK) return e;

        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = MPU_ADDR,
            .scl_speed_hz = 100000,
        };
        e = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
        if (e != ESP_OK) return e;
    }
    return configure();
}

esp_err_t sensor_recover(void)
{
    return configure();
}

// Reads one sample and converts to milli-g. Does not remove the offset;
// sensor_read() does that. Used by calibration too.
static esp_err_t read_raw_mg(int32_t *x, int32_t *y, int32_t *z)
{
    uint8_t reg = REG_ACCEL_OUT, d[6];
    esp_err_t e = i2c_master_transmit_receive(dev, &reg, 1, d, 6, I2C_TIMEOUT_MS);
    if (e != ESP_OK) return e;

    int16_t ax = (int16_t)((d[0] << 8) | d[1]);
    int16_t ay = (int16_t)((d[2] << 8) | d[3]);
    int16_t az = (int16_t)((d[4] << 8) | d[5]);
    *x = (int32_t)ax * 1000 / COUNTS_PER_G;
    *y = (int32_t)ay * 1000 / COUNTS_PER_G;
    *z = (int32_t)az * 1000 / COUNTS_PER_G;
    return ESP_OK;
}

// Board must be flat and still. Flat means the true reading is
// x = 0, y = 0, z = 1000 mg, so any difference is the sensor's offset.
esp_err_t sensor_calibrate(void)
{
    int32_t sx = 0, sy = 0, sz = 0;
    for (int i = 0; i < CAL_SAMPLES; i++) {
        int32_t x, y, z;
        esp_err_t e = read_raw_mg(&x, &y, &z);
        if (e != ESP_OK) return e;
        sx += x; sy += y; sz += z;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    off_x_mg = sx / CAL_SAMPLES;
    off_y_mg = sy / CAL_SAMPLES;
    off_z_mg = sz / CAL_SAMPLES - 1000;
    return ESP_OK;
}

esp_err_t sensor_read(sample_t *out)
{
    int32_t x, y, z;
    esp_err_t e = read_raw_mg(&x, &y, &z);
    if (e != ESP_OK) return e;
    out->ax_mg = x - off_x_mg;
    out->ay_mg = y - off_y_mg;
    out->az_mg = z - off_z_mg;
    out->t_us  = (uint32_t)esp_timer_get_time();
    return ESP_OK;
}