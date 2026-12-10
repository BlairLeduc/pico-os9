# Host unit tests (AGENTS.md). Every test links src/core/ compiled with the
# system C11 compiler and no Pico SDK. Exit 77 marks a skipped test.

find_program(LWASM lwasm)

set(PICO_OS9_TEST_BIN_DIR "${CMAKE_CURRENT_BINARY_DIR}/asm_bins")
file(MAKE_DIRECTORY "${PICO_OS9_TEST_BIN_DIR}")

set(PICO_OS9_ASM_TARGETS)
if (LWASM)
    foreach(spec "vm_6809:--6809" "vm_6309:--6309" "vm_trap:--6809")
        string(REPLACE ":" ";" parts "${spec}")
        list(GET parts 0 name)
        list(GET parts 1 cpuflag)
        set(src "${CMAKE_CURRENT_SOURCE_DIR}/asm/${name}.asm")
        set(out "${PICO_OS9_TEST_BIN_DIR}/${name}.bin")
        add_custom_command(
            OUTPUT "${out}"
            COMMAND "${LWASM}" ${cpuflag} --format=raw -o "${out}" "${src}"
            DEPENDS "${src}"
            COMMENT "lwasm: assembling ${name}.asm"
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
    test_vm_6809
    test_vm_6309
    test_vm_trap
)

foreach(t ${PICO_OS9_HOST_TESTS})
    add_executable(${t} ${t}.c)
    target_link_libraries(${t} PRIVATE pico_os9_core)
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(${t} PRIVATE ${PICO_OS9_WARNINGS})
    target_compile_definitions(${t} PRIVATE
        PICO_OS9_TEST_BIN_DIR="${PICO_OS9_TEST_BIN_DIR}")
    if (LWASM)
        add_dependencies(${t} pico_os9_test_asm)
    endif()
    add_test(NAME ${t} COMMAND ${t})
    set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()
