/* SPDX-License-Identifier: MIT */
ENTRY(_start)
SECTIONS {
    . = 0x80100000;
    .text : { KEEP(*(.text.start)) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : { *(.bss .bss.*) *(COMMON) }
    /DISCARD/ : { *(.MIPS.* .reginfo .pdr .comment .note.*) }
}
ASSERT(_start == 0x80100004, "incorrect Media Nav entry point")
ASSERT(. <= 0x80200000, "guest overlaps the DMA buffer")
