# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

set(GBADOOM_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/gbadoom"
)

# Build the upstream engine sources as part of this ESP-IDF component.
file(GLOB GBADOOM_SOURCES
    "${GBADOOM_ROOT}/source/*.c"
)

# Replaced by the ESP-IDF platform layer in this component.
list(REMOVE_ITEM GBADOOM_SOURCES
    "${GBADOOM_ROOT}/source/i_main.c"
    "${GBADOOM_ROOT}/source/lprintf.c"
    "${GBADOOM_ROOT}/source/doom_iwad.c"
)

idf_component_register(
    SRCS
        "doom_port.c"
        "doom_input.c"
        "doom_wad.c"
        "doom_sram.c"
        ${GBADOOM_SOURCES}

    INCLUDE_DIRS
        "include"
        "${GBADOOM_ROOT}/include"

    REQUIRES
        board
        esp_timer
        esp_partition
        esp_system
        heap
        st7789
        lvgl_port
        touch_input
        controller_input
)

# GBADoom predates the C23 language mode used by current ESP-IDF toolchains.
target_compile_options(
    ${COMPONENT_LIB}
    PRIVATE
        -std=gnu11
)

# Keep project warnings strict while allowing known pointer-conversion warnings
# from the upstream sources.
set_source_files_properties(
    ${GBADOOM_SOURCES}
    PROPERTIES
        COMPILE_OPTIONS
            "-Wno-error;-Wno-incompatible-pointer-types"
)

# One upstream renderer source uses clock() on non-GBA targets. Redirect that
# symbol to the ESP timer-backed compatibility function without editing GBADoom.
set_property(
    SOURCE
        "${GBADOOM_ROOT}/source/r_hotpath.iwram.c"

    APPEND PROPERTY
        COMPILE_DEFINITIONS
            "clock=doom_port_clock"
)
