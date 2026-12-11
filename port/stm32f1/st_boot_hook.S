/*
 * Power-on hook for probes that keep ST's read protected bootloader.
 *
 * The installer copies this position independent code into a blank page
 * of the bootloader area (outside the protected first 4 KiB) and points a
 * start-up instruction of the old bootloader at it. At a power-on reset,
 * with a complete hybridlink application in place, it starts the
 * application; in every other case (software or watchdog reset, no or
 * another application) it continues into the old bootloader unchanged, so
 * updates and the update protocol work as before.
 *
 * The last word is the address to continue at (Thumb bit set), filled in
 * by the installer.
 *
 * SPDX-License-Identifier: MIT
 */
    .syntax unified
    .thumb
    .section .rodata.st_boot_hook, "a"
    .balign 4
    .global st_boot_hook, st_boot_hook_ret, st_boot_hook_end
    .thumb_func
st_boot_hook:
    ldr     r0, =0x40021024         /* RCC_CSR */
    ldr     r1, [r0]
    lsls    r1, r1, #4              /* PORRSTF (bit 27) -> N */
    bpl     old                     /* not a power-on reset */

    ldr     r0, =0x08004000         /* application */
    ldr     r1, [r0, #0x1C]
    ldr     r2, =0x4B4E4C48         /* "HLNK" */
    cmp     r1, r2
    bne     old
    ldr     r1, [r0]                /* initial SP in RAM */
    ldr     r2, =0x20000000
    cmp     r1, r2
    bls     old
    ldr     r2, =0x20005000
    cmp     r1, r2
    bhi     old
    ldr     r3, [r0, #4]            /* reset handler in the application */
    cmp     r3, r0
    bls     old
    ldr     r2, =0x1FFFF7E0         /* flash size in KiB */
    ldrh    r2, [r2]
    lsls    r2, r2, #10
    ldr     r1, =0x08000000
    adds    r2, r2, r1              /* end of flash */
    cmp     r3, r2
    bhs     old
    ldr     r1, [r2, #-4]           /* ST's "application valid" word */
    ldr     r2, =0xA50027D3
    cmp     r1, r2
    bne     old

    ldr     r1, =0x40021024         /* clear the reset flags (RMVF), so a */
    ldr     r2, [r1]                /* later software reset stays in the */
    orr     r2, r2, #0x01000000     /* old bootloader */
    str     r2, [r1]
    ldr     r1, =0xE000ED08         /* VTOR */
    str     r0, [r1]
    ldr     r1, [r0]
    msr     msp, r1
    bx      r3

old:
    ldr     r0, st_boot_hook_ret
    bx      r0
    .ltorg
    .balign 4
st_boot_hook_ret:
    .word   0
st_boot_hook_end:
