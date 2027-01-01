/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Lens message recorder for lens_tc_test.c, loaded at 0x00F41F88 (120 bytes at most).
 *
 * Counts every message the CP packs for the lens and every message it finds in a received packet,
 * by message number, and keeps the start of the latest one. The data page is stock read/write:
 *
 *   0x0011C000  u32 sent[128]       0x0011C400  u8 received_data[128][16]
 *   0x0011C200  u32 received[128]   0x0011CC00  u8 sent_data[128][8]
 *
 * Bytes past the end of a short message belong to whatever follows it. Two cores can race on a
 * count, so counts are approximate. build.py assembles this and lens_tc_test.c embeds the result.
 */
    .syntax unified
    .cpu cortex-a9
    .thumb

/* From 0x00941B68 (b.w): r1 = received message. Every register except ip must survive. */
    .global rec_rx
    .thumb_func
rec_rx:
    push  {r0, r1, r2, r4, lr}
    movw  r3, #0xC200
    mov.w r0, #0x200
    movs  r2, #16
    bl    record
    pop.w {r0, r1, r2, r4, lr}
    movw  r3, #0x80D4           /* displaced */
    b.w   rx_continue

/* From 0x0098AB64 (bl): r5 = message to send, r1 = its number. r0, r2, r3, r4 are free. */
    .global rec_tx
    .thumb_func
rec_tx:
    push  {r1, lr}
    mov   r1, r5
    movw  r3, #0xC000
    mov.w r0, #0xC00
    movs  r2, #8
    bl    record
    pop.w {r1, lr}
    subs  r0, r1, #1            /* displaced */
    uxtb  r0, r0                /* displaced */
    bx    lr

/* r1 = message, r3 = low half of the counts, r0 = data offset from the counts, r2 = bytes to keep */
    .thumb_func
record:
    movt  r3, #0x0011
    add   r0, r3
    ldrb  r4, [r1]
    and   r4, r4, #127
    mla   r0, r4, r2, r0
    add.w r3, r3, r4, lsl #2
    ldr   r4, [r3]
    adds  r4, #1
    str   r4, [r3]
    mcr   p15, 0, r3, c7, c10, 1    /* DCCMVAC, so the AP's DMA read sees it */
1:  subs  r2, #1
    ldrb  r4, [r1, r2]
    strb  r4, [r0, r2]
    bne   1b
    mcr   p15, 0, r0, c7, c10, 1
    dsb   sy
    bx    lr
