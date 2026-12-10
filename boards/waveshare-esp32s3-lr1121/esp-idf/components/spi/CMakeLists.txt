idf_component_register(SRCS "spi.c"
                        INCLUDE_DIRS "."
                        REQUIRES driver esp_driver_gpio esp_driver_spi esp_driver_usb_serial_jtag gpio
                    )
