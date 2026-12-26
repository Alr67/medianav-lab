/* SPDX-License-Identifier: MIT */
.set noreorder
.section .text.start,"ax",@progbits
.word 0
.globl _start
_start:
    lui $sp, 0x8030
    jal guest_main
    addiu $sp, $sp, -16
1:
    b 1b
    nop
