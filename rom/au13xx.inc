/* SPDX-License-Identifier: MIT
 * Experimental Alchemy profile. 32 paired translations, 16 KiB four-way
 * caches with 32-byte lines, no FPU. The silicon revision is hypothetical.
 */
{
    .name = "au13xx-lab",
    .CP0_PRid = 0x800c8000,
    .CP0_Config0 = MIPS_CONFIG0 | (MMU_TYPE_R4000 << CP0C0_MT),
    .CP0_Config1 = (31U << CP0C1_MMU) |
                   (1 << CP0C1_IS) | (4 << CP0C1_IL) | (3 << CP0C1_IA) |
                   (1 << CP0C1_DS) | (4 << CP0C1_DL) | (3 << CP0C1_DA),
    .SYNCI_Step = 32,
    .CCRes = 1,
    .CP0_Status_rw_bitmask = 0x1278ff17,
    .SEGBITS = 32,
    .PABITS = 36,
    .insn_flags = CPU_MIPS32R1,
    .mmu_type = MMU_TYPE_R4000,
},
