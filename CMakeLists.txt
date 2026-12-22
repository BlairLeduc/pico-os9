# pico-os9 — one source tree, two targets (AGENTS.md, EL §2.1):
#   - RP2350B PicoCalc UF2 (default: pimoroni_pico_plus2_rp2350)
#   - Host test build compiling src/core/ with the system compiler and no
#     Pico SDK behind -DPICO_OS9_HOST=ON, run under CTest.

cmake_minimum_required(VERSION 3.18)

option(PICO_OS9_HOST "Build the portable core and host tests with no Pico SDK" OFF)

set(PICO_OS9_CORE_SOURCES
    src/core/calendar.c
    src/core/font_4x10.c
    src/core/font_5x10.c
    src/core/font_6x10.c
    src/core/font_8x10.c
    src/core/console_fb.c
    src/core/os9_gfx.c
    src/core/os9_win.c
    src/core/os9_overlay.c
    src/core/os9_pcalc.c
    src/core/os9_ini.c
    src/core/os9_wifi.c
    src/core/os9_net.c
    src/core/os9_bench.c
    src/core/os9_audio.c
    src/core/os9_ssp.c
    src/core/ssc.c
    src/core/sp0256.c
    src/core/tms7000.c
    src/core/os9_joy.c
    src/core/os9_vdg.c
    src/core/os9_vdg_gfx.c
    src/core/os9_keymap.c
    src/core/sb_keys.c
    src/core/mc6809.c
    src/core/hd6309.c
    src/core/os9_vm.c
    src/core/os9_mem.c
    src/core/os9_mod.c
    src/core/os9_kernel.c
    src/core/fm_rbf.c
    src/core/fm_pcf.c
    src/core/fm_scf.c
    src/core/fm_pipe.c
    src/core/os9_io.c
)

set(PICO_OS9_WARNINGS -Wall -Wextra -Werror)

option(PICO_OS9_IDX_OUTLINE "Keep 6809/6309 indexed decoder out of line (saves ~50 KB SRAM)" ON)
if (PICO_OS9_IDX_OUTLINE)
    set(PICO_OS9_IDX_OUTLINE_ON 1)
else()
    set(PICO_OS9_IDX_OUTLINE_ON 0)
endif()

function(pico_os9_core_library)
    add_library(pico_os9_core STATIC ${PICO_OS9_CORE_SOURCES})
    target_include_directories(pico_os9_core PUBLIC src/core)
    target_compile_options(pico_os9_core PRIVATE ${PICO_OS9_WARNINGS})
    target_compile_definitions(pico_os9_core PRIVATE
        PICO_OS9_IDX_OUTLINE=${PICO_OS9_IDX_OUTLINE_ON})
endfunction()

if (PICO_OS9_HOST)
    project(pico_os9_host C)
    set(CMAKE_C_STANDARD 11)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_C_EXTENSIONS OFF)

    pico_os9_core_library()

    add_executable(pico-os9-host tools/host_main.c tools/host_pcf.c)
    target_link_libraries(pico-os9-host PRIVATE pico_os9_core)
    target_include_directories(pico-os9-host PRIVATE tools)
    target_compile_options(pico-os9-host PRIVATE ${PICO_OS9_WARNINGS})

    enable_testing()
    add_subdirectory(test/host)
else()
    if (NOT DEFINED PICO_BOARD)
        set(PICO_BOARD pimoroni_pico_plus2_rp2350)
    endif()
    if (NOT DEFINED PICO_PLATFORM)
        set(PICO_PLATFORM rp2350)
    endif()

    include(cmake/pico_sdk_import.cmake)

    project(pico_os9 C CXX ASM)
    set(CMAKE_C_STANDARD 11)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_STANDARD 17)

    pico_sdk_init()

    pico_os9_core_library()

    # Build-time version string from git describe (never goes stale).
    set(PICO_OS9_GENERATED ${CMAKE_BINARY_DIR}/generated)
    add_custom_target(pico_os9_version ALL
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}
                -DOUT=${PICO_OS9_GENERATED}/pico_os9_version.h
                -DDATE_OUT=${PICO_OS9_GENERATED}/pico_os9_build_date.h
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.cmake
        BYPRODUCTS ${PICO_OS9_GENERATED}/pico_os9_version.h
                   ${PICO_OS9_GENERATED}/pico_os9_build_date.h
        COMMENT "pico-os9: version from git describe"
        VERBATIM)

    # UART logging and GP4/GP5 pin ownership (design.md §3.2):
    #   Default (PICO_OS9_DEBUG_UART1=OFF):
    #     UART0 on GP0/GP1 (PicoCalc USB-C CH340C), DS3231 RTC on i2c0 GP4/GP5.
    #   Debug Probe UART1 (PICO_OS9_DEBUG_UART1=ON):
    #     UART1 on GP4/GP5, DS3231 disabled (never both simultaneously).
    option(PICO_OS9_UART "Enable UART boot/debug log" ON)
    option(PICO_OS9_DEBUG_UART1 "Use UART1 on GP4/GP5 for debug log (disables DS3231 i2c0)" OFF)

    if (PICO_OS9_UART)
        set(PICO_OS9_UART_ON 1)
    else()
        set(PICO_OS9_UART_ON 0)
    endif()

    if (PICO_OS9_DEBUG_UART1)
        set(PICO_OS9_UART_PORT 1)
        set(PICO_OS9_UART_TX 4)
        set(PICO_OS9_UART_RX 5)
        set(PICO_OS9_DS3231_ON 0)
    else()
        set(PICO_OS9_UART_PORT 0)
        set(PICO_OS9_UART_TX 0)
        set(PICO_OS9_UART_RX 1)
        set(PICO_OS9_DS3231_ON 1)
    endif()

    set(PICO_OS9_RAM_TIER 2 CACHE STRING "Hot-code SRAM tier, 0-2 (src/core/hot.h)")
    target_compile_definitions(pico_os9_core PRIVATE PICO_OS9_RAM_TIER=${PICO_OS9_RAM_TIER})

    set(PICO_OS9_CLK_MHZ 150 CACHE STRING "Target clk_sys in MHz (150 default, 300 optional)")
    option(PICO_OS9_BENCH_BOOT "Run M9 VM/PSRAM/LCD benchmark suite once at boot" OFF)
    if (PICO_OS9_BENCH_BOOT)
        set(PICO_OS9_BENCH_BOOT_ON 1)
    else()
        set(PICO_OS9_BENCH_BOOT_ON 0)
    endif()

    get_filename_component(PICO_OS9_TOOLCHAIN_BIN ${CMAKE_C_COMPILER} DIRECTORY)
    find_program(PICO_OS9_SIZE arm-none-eabi-size HINTS ${PICO_OS9_TOOLCHAIN_BIN} REQUIRED)

    # FatFs copied out of the Pico SDK beside our src/port/fatfs/ffconf.h
    # (no third-party FatFs source committed in the repo).
    set(PICO_OS9_FATFS_SRC ${PICO_SDK_PATH}/lib/tinyusb/lib/fatfs/source)
    set(PICO_OS9_FATFS_DIR ${CMAKE_BINARY_DIR}/fatfs)
    foreach(f ff.c ff.h ffunicode.c diskio.h)
        if (NOT EXISTS ${PICO_OS9_FATFS_SRC}/${f})
            message(FATAL_ERROR "pico-os9: FatFs ${f} not found in ${PICO_OS9_FATFS_SRC}")
        endif()
        configure_file(${PICO_OS9_FATFS_SRC}/${f} ${PICO_OS9_FATFS_DIR}/${f} COPYONLY)
    endforeach()
    configure_file(src/port/fatfs/ffconf.h ${PICO_OS9_FATFS_DIR}/ffconf.h COPYONLY)

    add_library(pico_os9_fatfs STATIC
        ${PICO_OS9_FATFS_DIR}/ff.c
        ${PICO_OS9_FATFS_DIR}/ffunicode.c
    )
    target_include_directories(pico_os9_fatfs PUBLIC ${PICO_OS9_FATFS_DIR})

    add_executable(pico-os9
        src/port/main.c
        src/port/board.c
        src/port/lcd.c
        src/port/southbridge.c
        src/port/kbd.c
        src/port/sd.c
        src/port/sd_blk.c
        src/port/sd_pcf.c
        src/port/diskio.c
        src/port/storage.c
        src/port/rtc.c
        src/port/log.c
        src/port/carrier_psram.c
        src/port/audio.c
        src/port/serial_t1.c
        src/port/program_info.c
        src/port/net.c
    )

    pico_generate_pio_header(pico-os9 ${CMAKE_CURRENT_SOURCE_DIR}/src/port/carrier_psram.pio)

    target_include_directories(pico-os9 PRIVATE src/port ${PICO_OS9_GENERATED})
    target_compile_options(pico-os9 PRIVATE ${PICO_OS9_WARNINGS})
    add_dependencies(pico-os9 pico_os9_version)

    target_compile_definitions(pico-os9 PRIVATE
        PICO_OS9_UART=${PICO_OS9_UART_ON}
        PICO_OS9_DS3231=${PICO_OS9_DS3231_ON}
        PICO_OS9_RAM_TIER=${PICO_OS9_RAM_TIER}
        PICO_OS9_CLK_MHZ=${PICO_OS9_CLK_MHZ}
        PICO_OS9_BENCH_BOOT=${PICO_OS9_BENCH_BOOT_ON}
        PICO_NO_BI_PROGRAM_BUILD_DATE=1     # program_info.c has it
        PICO_CLOCK_ADJUST_PERI_CLOCK_WITH_SYS_CLOCK=1
        PICO_STACK_SIZE=0x1000
        PICO_CORE1_STACK_SIZE=0x1000
        PICO_DEFAULT_UART=${PICO_OS9_UART_PORT}
        PICO_DEFAULT_UART_TX_PIN=${PICO_OS9_UART_TX}
        PICO_DEFAULT_UART_RX_PIN=${PICO_OS9_UART_RX}
    )

    target_link_libraries(pico-os9
        pico_os9_core
        pico_os9_fatfs
        pico_stdlib
        pico_unique_id
        pico_multicore
        hardware_adc
        hardware_clocks
        hardware_dma
        hardware_i2c
        hardware_pio
        hardware_powman
        hardware_psram
        hardware_pwm
        hardware_spi
        hardware_uart
        hardware_vreg
        hardware_watchdog
        hardware_xip_cache
    )

    # Wi-Fi (design.md §7 M11), on a board with the radio. The radio's driver may be used
    # only with Raspberry Pi's chips, which the GPL does not allow for, so tools/build.sh
    # leaves it out of the release-* builds (THIRD-PARTY.md).
    option(PICO_OS9_WIFI "Wi-Fi, on a board with a radio" ON)
    option(PICO_OS9_NET_TEST "Serve TCP ports 9 and 19, to load the radio" OFF)
    if (PICO_OS9_WIFI AND PICO_CYW43_SUPPORTED)
        target_compile_definitions(pico-os9 PRIVATE
            PICO_OS9_WIFI=1
            PICO_OS9_NET_TEST=$<BOOL:${PICO_OS9_NET_TEST}>
            CYW43_PIO_CLOCK_DIV_DYNAMIC=1
            CYW43_HOST_NAME="picocalc"
            PICO_CYW43_LOGGING_ENABLED=0        # it would print over the log ring
        )
        target_link_libraries(pico-os9 pico_cyw43_arch_lwip_poll)
    else()
        target_compile_definitions(pico-os9 PRIVATE PICO_OS9_WIFI=0)
    endif()

    pico_enable_stdio_uart(pico-os9 ${PICO_OS9_UART_ON})
    pico_enable_stdio_usb(pico-os9 0)
    pico_add_extra_outputs(pico-os9)

    add_custom_command(TARGET pico-os9 POST_BUILD
        COMMAND ${PICO_OS9_SIZE} $<TARGET_FILE:pico-os9>
        VERBATIM)
endif()
