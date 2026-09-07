# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

idf_component_register(
    SRCS "wad_manager.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_partition
        sdcard
)
