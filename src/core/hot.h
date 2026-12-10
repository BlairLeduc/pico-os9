/* hot.h — SRAM placement tiers for hot interpreter/kernel code (HW §9.2).
 *
 * No Pico SDK headers: placing a function in `.time_critical.*` or a const
 * table in `.data.*` uses the SDK linker script's convention while keeping
 * src/core/ completely portable to host builds (where PICO_OS9_RAM_TIER=0).
 */
#ifndef PICO_OS9_HOT_H
#define PICO_OS9_HOT_H

#ifndef PICO_OS9_RAM_TIER
#define PICO_OS9_RAM_TIER 0
#endif

#define OS9_IN_RAM_(name) __attribute__((section(".time_critical.os9_" #name))) name

#if PICO_OS9_RAM_TIER >= 1
#define OS9_HOT1(name) OS9_IN_RAM_(name)
#else
#define OS9_HOT1(name) name
#endif

#if PICO_OS9_RAM_TIER >= 2
#define OS9_HOT2(name) OS9_IN_RAM_(name)
#else
#define OS9_HOT2(name) name
#endif

#if PICO_OS9_RAM_TIER >= 2
#define OS9_HOT2_DATA(name) __attribute__((section(".data.os9_" #name))) name
#else
#define OS9_HOT2_DATA(name) name
#endif

#endif /* PICO_OS9_HOT_H */
