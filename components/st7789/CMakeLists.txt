# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

idf_component_register(
    SRCS "st7789.c"
    INCLUDE_DIRS "include"
    REQUIRES
        board
        esp_driver_gpio
        esp_driver_spi
        heap
)
