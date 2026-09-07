# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

idf_component_register(
    SRCS
        "sdcard.c"

    INCLUDE_DIRS
        "include"

    REQUIRES
        board
        esp_driver_spi
        esp_driver_sdspi
        fatfs
        sdmmc
)
