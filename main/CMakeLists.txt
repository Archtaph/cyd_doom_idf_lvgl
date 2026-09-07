# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES
        doom_port
        launcher
        sdcard
        freertos
        heap
        spi_flash
        esp_system
)
