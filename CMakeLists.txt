# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

cmake_minimum_required(VERSION 3.16)

# Native ESP-IDF application; all board/engine adaptation lives in components/.
# Exclude unused upstream CYD peripherals (LVGL launcher, microSD, touch, joystick).
set(EXCLUDE_COMPONENTS
    controller_input
    launcher
    lvgl_port
    sdcard
    touch_input
    wad_manager
    xpt2046
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cyd_doom_idf)
