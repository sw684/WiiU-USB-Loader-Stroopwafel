.arm
.section .start, "ax"
.global _start
_start:
    ldr sp, =0x05f00000
    bl main
    b .
.pool
@ here and not in .data: a Thumb call reaches 4 MiB, and the packed title is that long
.align 4
.global trampoline_buffer, trampoline_buffer_end
trampoline_buffer: .skip 2048
trampoline_buffer_end:
.data
.align 2
.global dump, dumpEnd
dump: .incbin MCP_DUMP
dumpEnd:
.global dumpData, dumpDataEnd
dumpData: .incbin MCP_DATA
dumpDataEnd:
