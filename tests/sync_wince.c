/* SPDX-License-Identifier: MIT */
/* Clang Retro adapter for the MSVC MIPS __asm("sync") intrinsic. */
void lab_mips_sync(char *instruction, ...)
{
    /* This adapter is only for the pinned driver's single sync instruction. */
    if (__builtin_strlen(instruction) != 4 || __builtin_memcmp(instruction, "sync", 4)) {
        __builtin_trap();
    }
    __asm__ volatile("sync" ::: "memory");
}
