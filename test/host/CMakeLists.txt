# Host unit tests (AGENTS.md). Every test links src/core/ compiled with the
# system C11 compiler and no Pico SDK. Exit 77 marks a skipped test.

find_program(LWASM lwasm)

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
    )
        string(REPLACE ":" ";" parts "${spec}")
        list(GET parts 0 name)
        list(GET parts 1 cpuflag)
        list(GET parts 2 fmt)
        list(GET parts 3 ext)
        set(src "${CMAKE_CURRENT_SOURCE_DIR}/asm/${name}.asm")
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
    message(STATUS "pico-os9: lwasm not found; VM assembly tests will exit 77 (SKIP)")
endif()

set(PICO_OS9_HOST_TESTS
    test_skeleton
    test_calendar
    test_console_fb
    test_os9_keymap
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
    test_os9_m7
    test_os9_m8
    test_os9_ini
    test_nitros9_shell
)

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
