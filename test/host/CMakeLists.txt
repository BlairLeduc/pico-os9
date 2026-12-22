# Host unit tests (AGENTS.md). Every test links src/core/ compiled with the
# system C11 compiler and no Pico SDK. Exit 77 marks a skipped test.

# On PATH, or built by tools/fetch-lwtools.sh.
find_program(LWASM lwasm HINTS ${PROJECT_SOURCE_DIR}/out/lwtools/bin)

set(PICO_OS9_TEST_BIN_DIR "${CMAKE_CURRENT_BINARY_DIR}/asm_bins")
file(MAKE_DIRECTORY "${PICO_OS9_TEST_BIN_DIR}")

set(PICO_OS9_ASM_TARGETS)
if (LWASM)
    foreach(spec
        "vm_6809:--6809:raw:bin"
        "vm_6309:--6309:raw:bin"
        "vm_trap:--6809:raw:bin"
        "mod_data:--6809:os9:os9"
        "mod_worker6809:--6809:os9:os9"
        "mod_worker6309:--6309:os9:os9"
        "mod_parent:--6809:os9:os9"
        "mod_m7:--6809:os9:os9"
        "mod_mouse:--6809:os9:os9"
        "mod_joy:--6809:os9:os9"
        # What the core embeds, for test_embedded_mods.
        "../../../src/core/mods/mount:--6809:os9:os9"
        "../../../src/core/mods/pcalc:--6809:os9:os9"
        "../../../src/core/mods/bench_tight:--6809:raw:bin"
        "../../../src/core/mods/bench_sweep:--6809:raw:bin"
    )
        string(REPLACE ":" ";" parts "${spec}")
        list(GET parts 0 path)
        get_filename_component(name "${path}" NAME)
        list(GET parts 1 cpuflag)
        list(GET parts 2 fmt)
        list(GET parts 3 ext)
        set(src "${CMAKE_CURRENT_SOURCE_DIR}/asm/${path}.asm")
        set(out "${PICO_OS9_TEST_BIN_DIR}/${name}.${ext}")
        add_custom_command(
            OUTPUT "${out}"
            COMMAND "${LWASM}" ${cpuflag} --format=${fmt} -o "${out}" "${src}"
            DEPENDS "${src}"
            COMMENT "lwasm: assembling ${name}.asm (${fmt})"
            VERBATIM)
        list(APPEND PICO_OS9_ASM_TARGETS "${out}")
    endforeach()
    add_custom_target(pico_os9_test_asm ALL DEPENDS ${PICO_OS9_ASM_TARGETS})
else()
    message(STATUS "pico-os9: lwasm not found; tests that need it will skip (tools/setup.sh)")
endif()

set(PICO_OS9_HOST_TESTS
    test_skeleton
    test_calendar
    test_console_fb
    test_os9_keymap
    test_os9_joy
    test_sb_keys
    test_vm_6809
    test_vm_6309
    test_vm_trap
    test_os9_mem
    test_os9_mod
    test_os9_kernel
    test_fm_rbf
    test_fm_pcf
    test_fm_scf
    test_fm_pipe
    test_os9_win
    test_gfx_oracle
    test_os9_m7
    test_os9_m8
    test_os9_ini
    test_os9_wifi
    test_os9_net
    test_nitros9_shell
    test_embedded_mods
    test_tms7000
    test_sp0256
    test_os9_ssp
)

# The Speech/Sound Cartridge's ROMs are their owner's and nothing fetches them,
# so CI has none (roms/README.md). test_os9_ssp runs without.
if (EXISTS ${CMAKE_SOURCE_DIR}/roms/pic-7040-510.bin AND
    EXISTS ${CMAKE_SOURCE_DIR}/roms/sp0256-al2.bin)
    list(APPEND PICO_OS9_HOST_TESTS test_ssp_rom)
else()
    message(STATUS "pico-os9: no Speech/Sound Cartridge ROMs in roms/; test_ssp_rom left out")
endif()

foreach(t ${PICO_OS9_HOST_TESTS})
    if (t STREQUAL "test_fm_pcf")
        add_executable(${t} ${t}.c ${CMAKE_SOURCE_DIR}/tools/host_pcf.c)
        target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/tools)
    else()
        add_executable(${t} ${t}.c)
        target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
    target_link_libraries(${t} PRIVATE pico_os9_core)
    target_compile_options(${t} PRIVATE ${PICO_OS9_WARNINGS})
    target_compile_definitions(${t} PRIVATE
        PICO_OS9_TEST_BIN_DIR="${PICO_OS9_TEST_BIN_DIR}"
        PICO_OS9_ROMS_DIR="${CMAKE_SOURCE_DIR}/roms")
    if (LWASM)
        add_dependencies(${t} pico_os9_test_asm)
    endif()
    add_test(NAME ${t} COMMAND ${t})
    set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()

# It has a thread for each core.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
target_link_libraries(test_os9_win PRIVATE Threads::Threads)

# test_gfx_oracle's recordings, and where it draws a picture that differs.
set(PICO_OS9_GFX_DIFF_DIR "${CMAKE_CURRENT_BINARY_DIR}/gfx_diff")
file(MAKE_DIRECTORY "${PICO_OS9_GFX_DIFF_DIR}")
target_compile_definitions(test_gfx_oracle PRIVATE
    PICO_OS9_GFX_DIR="${CMAKE_CURRENT_SOURCE_DIR}/gfx"
    PICO_OS9_GFX_DIFF_DIR="${PICO_OS9_GFX_DIFF_DIR}")

# The core's rules: no SDK header, no allocation (AGENTS.md).
add_test(NAME check_core
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/check_core.sh
            ${PROJECT_SOURCE_DIR}/src/core ${CMAKE_NM} $<TARGET_FILE:pico_os9_core>)

# The CPU oracles (design.md §4.2): the VM's two CPUs against XRoar's, from
# the pinned checkout tools/fetch-xroar.sh makes. XRoar's files are compiled
# here as a tool and linked only into these tests; none is in the tree.
# Without the checkout each is built as a skip, so CTest says so.
set(PICO_OS9_XROAR_DIR ${PROJECT_SOURCE_DIR}/reference/xroar
    CACHE PATH "XRoar checkout at the pinned release (tools/fetch-xroar.sh)")

if (EXISTS ${PICO_OS9_XROAR_DIR}/src/mc6809/mc6809.c)
    foreach(cpu mc6809 hd6309)
        # XRoar's own warnings are not ours to fix: no -Werror on its files,
        # nor UBSan under tools/test.sh --sanitize (hd6309.c shifts into an
        # int's sign).
        add_library(xroar_${cpu} STATIC
            ${PICO_OS9_XROAR_DIR}/src/mc6809/mc6809.c
            ${PICO_OS9_XROAR_DIR}/portalib/delegate.c
            xroar_cpu.c)
        target_include_directories(xroar_${cpu} PRIVATE
            ${PICO_OS9_XROAR_DIR} ${PICO_OS9_XROAR_DIR}/src
            ${PICO_OS9_XROAR_DIR}/portalib ${CMAKE_CURRENT_SOURCE_DIR})
        set_target_properties(xroar_${cpu} PROPERTIES C_EXTENSIONS ON)
        target_compile_options(xroar_${cpu} PRIVATE -fno-sanitize=undefined)

        # Optimised in every build type: about a tenth of the time.
        add_executable(test_${cpu}_oracle test_mc6809_oracle.c traced_cpu.c)
        target_link_libraries(test_${cpu}_oracle PRIVATE pico_os9_core xroar_${cpu})
        target_include_directories(test_${cpu}_oracle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_options(test_${cpu}_oracle PRIVATE ${PICO_OS9_WARNINGS} -O2)
    endforeach()
    target_sources(xroar_hd6309 PRIVATE ${PICO_OS9_XROAR_DIR}/src/mc6809/hd6309.c)
    target_compile_definitions(xroar_hd6309 PRIVATE XR_HD6309=1)
    target_compile_definitions(test_hd6309_oracle PRIVATE ORACLE_HD6309=1)
else()
    message(STATUS "pico-os9: no XRoar at ${PICO_OS9_XROAR_DIR}; the CPU oracles will skip "
                   "(tools/fetch-xroar.sh)")
    foreach(cpu mc6809 hd6309)
        add_executable(test_${cpu}_oracle test_skip.c)
        target_include_directories(test_${cpu}_oracle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_definitions(test_${cpu}_oracle PRIVATE
            SKIP_REASON="no XRoar checkout: run tools/fetch-xroar.sh")
    endforeach()
endif()
foreach(cpu mc6809 hd6309)
    add_test(NAME test_${cpu}_oracle COMMAND test_${cpu}_oracle)
    set_tests_properties(test_${cpu}_oracle PROPERTIES SKIP_RETURN_CODE 77 LABELS oracle)
endforeach()

# The artifact colours (design.md §8 #36) against XRoar's composite renderers, the same way:
# pico-coco's xroar_render.c drives them.
if (EXISTS ${PICO_OS9_XROAR_DIR}/src/vo_render.c)
    set(xr ${PICO_OS9_XROAR_DIR})
    add_library(xroar_render STATIC
        ${xr}/src/vo_render.c ${xr}/src/ntsc.c ${xr}/src/filter.c ${xr}/src/colourspace.c
        ${xr}/src/messenger.c ${xr}/src/ui.c ${xr}/src/vdg_palette.c
        ${xr}/portalib/delegate.c ${xr}/portalib/xmalloc.c ${xr}/portalib/intfuncs.c
        ${xr}/portalib/slist.c xroar_render.c)
    target_include_directories(xroar_render PRIVATE
        ${xr} ${xr}/src ${xr}/portalib ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(xroar_render PROPERTIES C_EXTENSIONS ON)
    target_compile_options(xroar_render PRIVATE -fno-sanitize=undefined)

    add_executable(test_artifact_oracle test_artifact_oracle.c)
    target_link_libraries(test_artifact_oracle PRIVATE pico_os9_core xroar_render m)
    target_compile_options(test_artifact_oracle PRIVATE ${PICO_OS9_WARNINGS})
else()
    add_executable(test_artifact_oracle test_skip.c)
    target_compile_definitions(test_artifact_oracle PRIVATE
        SKIP_REASON="no XRoar checkout: run tools/fetch-xroar.sh")
endif()
target_include_directories(test_artifact_oracle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME test_artifact_oracle COMMAND test_artifact_oracle)
set_tests_properties(test_artifact_oracle PROPERTIES SKIP_RETURN_CODE 77 LABELS oracle)
