/* gdt.s - ARKM x86-64 GDT loader.
 *
 * This file previously contained 32-bit code (%esp addressing and a
 * 16-bit-mode far jump) that does not assemble for the x86_64 target and
 * was not part of the build.  It now implements the loader correctly for
 * long mode: the descriptor pointer arrives in %rdi (System V AMD64),
 * lgdt loads it, data segments are reloaded with selector 0x10, and CS is
 * reloaded with selector 0x08 via a far return.
 *
 * Note: the live boot-time GDT is installed by boot.S; this helper is kept
 * for loading a replacement GDT (e.g. per-CPU TSS descriptors) at runtime.
 */
    .text
    .global gdt_flush
    .type gdt_flush, @function

gdt_flush:
    /* %rdi = pointer to the GDT descriptor {uint16 limit; uint64 base}. */
    lgdt (%rdi)

    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    /* Reload CS by pushing the new selector and target, then far-return. */
    pushq $0x08
    leaq .flush_cs(%rip), %rax
    pushq %rax
    lretq

.flush_cs:
    ret
    .size gdt_flush, .-gdt_flush
