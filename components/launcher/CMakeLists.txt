# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

idf_component_register(
    SRCS "launcher.c"
    INCLUDE_DIRS "include"
    REQUIRES
        lvgl
        lvgl_port
        board
        controller_input
        touch_input
        sdcard
        wad_manager
)
