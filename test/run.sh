#!/bin/bash
# STROOPWAFEL_ROOT: Stroopwafel's sources. AROMA_PLUGIN: WiiUUSBLoader.wps. MCP_DUMP: 256 KiB of your console's memory from 0x05000000.
# MCP_DATA: more of it, as ranges: address, length, bytes (MCP's data from 0x05060000 and 0x05070000).
cd "$(dirname "$0")" && mkdir -p out
# TITLE_PACK, and TITLE_DIR: the folder it was made from, to compare with
${PYTHON:-python3} - "$TITLE_DIR" out/title.h <<'END' || exit 1
import os, sys
with open(sys.argv[2], 'w') as out:
    for d in ('code', 'content', 'meta'):
        for n in sorted(os.listdir(os.path.join(sys.argv[1], d))):
            data, s = open(os.path.join(sys.argv[1], d, n), 'rb').read(), 0x811C9DC5
            for b in data: s = (s ^ b) * 0x01000193 & 0xFFFFFFFF
            out.write('{"%s/%s", %d, 0x%08X},\n' % (d, n, len(data), s))
END
CC=${DEVKITARM:-/opt/devkitpro/devkitARM}/bin/arm-none-eabi-gcc
W=$STROOPWAFEL_ROOT/wafel_core
$CC -std=gnu11 -g -Os -marm -march=armv5te -mthumb-interwork -mbig-endian -mfloat-abi=soft -fno-jump-tables -nostartfiles -Wall \
    -Wno-unused-parameter -Wno-builtin-declaration-mismatch -isystem $W/include -I$W/include/wafel -I$W/source \
    -DMCP_DUMP="\"$MCP_DUMP\"" -DMCP_DATA="\"$MCP_DATA\"" -DAROMA_PLUGIN="\"$AROMA_PLUGIN\"" -DTITLE_PACK="\"$TITLE_PACK\"" -Iout -Wl,-Ttext=0x05200000 -Wl,--section-start=.start=0x051ff000 \
    -L${DEVKITARM:-/opt/devkitpro/devkitARM}/arm-none-eabi/lib/be -L$(ls -d ${DEVKITARM:-/opt/devkitpro/devkitARM}/lib/gcc/arm-none-eabi/*/be) \
    start.S ../source/aroma_plugin.S ../source/title.S test.c $W/source/trampoline.c $W/source/trampoline_asm.S -lnosys -o out/test.elf || exit 1
OBJCOPY=${DEVKITARM:-/opt/devkitpro/devkitARM}/bin/arm-none-eabi-objcopy
$OBJCOPY -O binary out/test.elf out/test.bin || exit 1
${HOSTCC:-gcc} -O2 -w arm.c -o out/arm && out/arm out/test.bin 051ff000
