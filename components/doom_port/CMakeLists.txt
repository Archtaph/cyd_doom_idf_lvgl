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
        esp_adc
        esp_timer
        esp_partition
        esp_system
        freertos
        heap
        st7789
)

# GBADoom predates the C23 language mode used by current ESP-IDF toolchains.
target_compile_options(
    ${COMPONENT_LIB}
    PRIVATE
        -std=gnu11
)

# Keep project warnings strict (doom_port.c, doom_input.c, etc.) while
# downgrading known upstream GBADoom warnings to non-fatal warnings.
# ESP-IDF sets -Werror=all globally; in GCC, bare -Wno-error does not cancel
# -Werror=all or specific -Werror=<warning> flags, so each warning must be
# explicitly downgraded with -Wno-error=<warning>.
# Using SOURCE property COMPILE_OPTIONS ensures these flags are appended after
# global/target ESP-IDF options and scoped strictly to ${GBADOOM_SOURCES}.
set_property(
    SOURCE
        ${GBADOOM_SOURCES}

    APPEND PROPERTY
        COMPILE_OPTIONS
            -Wno-error
            -Wno-incompatible-pointer-types
            -Wno-error=unused-value
            -Wno-error=switch
            -Wno-error=unused-but-set-parameter
            -Wno-error=comment
            -Wno-error=misleading-indentation
            -Wno-error=parentheses
            -Wno-error=stringop-truncation
            -Wno-error=format-overflow
            -Wno-error=implicit-fallthrough
            -Wno-error=missing-field-initializers
            -Wno-error=unused-function
            -Wno-error=unused-variable
            -Wno-error=unused-but-set-variable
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
