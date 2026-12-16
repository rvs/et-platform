# Copyright (c) 2025 Ainekko, Co.
# SPDX-License-Identifier: Apache-2.0

# Maxion boot stub. Both implementations are built; MAXION_BOOTROM_C selects
# the one SP BL2 embeds as gs_maxion_bootrom_bin in maxion_bootrom.h.
#   asm/  bootrom.S, the reference implementation
#   c/    entry.S + stub.c, the C prototype (see c/README.md)

option(MAXION_BOOTROM_C "Embed the C Maxion boot stub instead of bootrom.S" OFF)

set(MX_ASM_DIR ${CMAKE_CURRENT_BINARY_DIR}/asm)
set(MX_C_DIR   ${CMAKE_CURRENT_BINARY_DIR}/c)
set(MX_C_SRC   ${CMAKE_CURRENT_SOURCE_DIR}/c)

set(MX_ASM_FLAGS -march=rv64gc -mabi=lp64 -O2 -std=gnu11 -Wall -nostartfiles -fno-common -g
                 -static -nostdlib -Ttext=10000)

# No library calls, no writable data, no FP (mstatus.FS is off), stack per
# function bounded; stub.ld checks the placement.
set(MX_C_FLAGS -march=rv64imac_zicsr_zifencei -mabi=lp64 -mcmodel=medany -Os -std=gnu11
               -Wall -Wextra -Werror -Wstack-usage=256
               -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-common -fno-pic
               -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables
               -ffunction-sections -fdata-sections -g
               -I${MX_C_SRC} -nostdlib -nostartfiles -static -T ${MX_C_SRC}/stub.ld
               -Wl,--gc-sections -Wl,--no-warn-rwx-segments)

# Run in the output directory so xxd names the array gs_maxion_bootrom_bin.
function(maxion_stub_header dir elf)
    add_custom_command(OUTPUT ${dir}/gs_maxion_bootrom.bin ${dir}/maxion_bootrom.h
                       COMMAND ${CMAKE_OBJCOPY} -O binary -j .text ${elf} gs_maxion_bootrom.bin
                       COMMAND xxd -i gs_maxion_bootrom.bin > maxion_bootrom.h
                       COMMAND sed -i "s/unsigned/static unsigned/g" maxion_bootrom.h
                       DEPENDS ${dir}/${elf}
                       WORKING_DIRECTORY ${dir}
                       VERBATIM)
endfunction()

file(MAKE_DIRECTORY ${MX_ASM_DIR} ${MX_C_DIR})

add_custom_command(OUTPUT ${MX_ASM_DIR}/bootrom.elf
                   COMMAND ${CMAKE_C_COMPILER} ${MX_ASM_FLAGS} ${CMAKE_CURRENT_SOURCE_DIR}/bootrom.S
                           -o bootrom.elf
                   DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/bootrom.S
                   WORKING_DIRECTORY ${MX_ASM_DIR}
                   VERBATIM)
maxion_stub_header(${MX_ASM_DIR} bootrom.elf)

set(MX_C_SOURCES ${MX_C_SRC}/entry.S ${MX_C_SRC}/stub.c)
add_custom_command(OUTPUT ${MX_C_DIR}/maxion_stub.elf
                   COMMAND ${CMAKE_C_COMPILER} ${MX_C_FLAGS} ${MX_C_SOURCES} -o maxion_stub.elf
                   DEPENDS ${MX_C_SOURCES} ${MX_C_SRC}/stub.ld ${MX_C_SRC}/maxion_stub.h
                           ${MX_C_SRC}/maxion_stub_layout.h ${MX_C_SRC}/stub_hw.h
                   WORKING_DIRECTORY ${MX_C_DIR}
                   VERBATIM)
maxion_stub_header(${MX_C_DIR} maxion_stub.elf)

if(MAXION_BOOTROM_C)
    set(MX_SELECTED ${MX_C_DIR})
else()
    set(MX_SELECTED ${MX_ASM_DIR})
endif()

add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/maxion_bootrom.h
                   COMMAND ${CMAKE_COMMAND} -E copy ${MX_SELECTED}/maxion_bootrom.h
                           ${CMAKE_CURRENT_BINARY_DIR}/maxion_bootrom.h
                   DEPENDS ${MX_ASM_DIR}/maxion_bootrom.h ${MX_C_DIR}/maxion_bootrom.h
                   VERBATIM)

add_custom_target(maxion_boot_rom ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/maxion_bootrom.h)
