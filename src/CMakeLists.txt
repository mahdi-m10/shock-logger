idf_component_register(
    SRCS "main.c" "sensor.c" "sampling.c" "ringbuf.c" "detection.c"
         "output.c" "host.c" "host_proto.c" "stats.c"
    INCLUDE_DIRS "../include"
    PRIV_REQUIRES driver esp_timer esp_driver_i2c esp_driver_gpio esp_driver_gptimer esp_driver_uart
)
