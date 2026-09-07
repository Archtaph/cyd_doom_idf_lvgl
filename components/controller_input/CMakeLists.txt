# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

idf_component_register(
    SRCS "controller_input.c"
    INCLUDE_DIRS "include"
    REQUIRES
        board
        esp_adc
        esp_driver_gpio
)
