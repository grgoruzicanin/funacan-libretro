/* SPDX-License-Identifier: GPL-3.0-or-later
 * Super A'Can mode-F FRC probe. Records raw beam positions, not pass/fail
 * judgments about an emulator's clock constant. See AGENTS.md for usage.
 */
        .cpu 68000
        .text
        .long   0xfcfff0, start
        .rept   25
        .long   other_irq
        .endr
        .long   frc_irq                 /* level 3, vector 27 */
        .rept   36
        .long   other_irq
        .endr
        .org    0x400

        .equ    VPOS, 0xf00002
        .equ    HPOS, 0xf00004
        .equ    BACKDROP, 0xf00200
        .equ    FRC, 0xe90014
        .equ    RELOAD, 0xe90016
        .equ    ACK, 0xe90018
        .equ    RESULT, 0xec0001         /* raw SRAM bytes on odd lanes */

start:
        move.w  #0x2700,%sr
        clr.w   0xe90010                 /* mask host line and vblank IRQs */
        clr.w   0xe9001c                 /* halt the sound CPU */
        move.w  ACK,%d0
        move.w  0xe9000c,%d0            /* acknowledge any BIOS mailbox IRQ */
        clr.w   0xf00008                 /* H256, all layers disabled */
        clr.w   FRC
        clr.w   RELOAD                  /* interrupt on each divider tick */
        move.b  #'F',RESULT
        move.b  #'R',RESULT+2
        move.b  #'C',RESULT+4
        move.b  #'F',RESULT+6

next_frame:
        cmpi.w  #20,VPOS
        beq.s   next_frame
sync:
        cmpi.w  #20,VPOS
        bne.s   sync
        move.w  #0x001f,BACKDROP
        lea     RESULT+10,%a0           /* eight big-endian (V,H) pairs */
        moveq   #0,%d7
        move.w  #0xa20f,FRC
        move.w  #0x2200,%sr
wait:
        cmpi.w  #150,VPOS               /* bounded even with no IRQ */
        bne.s   wait
        move.w  #0x2700,%sr
        clr.w   FRC
        move.w  ACK,%d0
        move.b  %d7,RESULT+8           /* count of pairs; don't read beyond it */
        clr.w   BACKDROP
        bra.s   next_frame

frc_irq:
        move.w  VPOS,%d0
        move.w  HPOS,%d1
        move.w  ACK,%d2
        cmpi.b  #8,%d7
        bcc.s   other_irq
        move.b  %d0,2(%a0)
        lsr.w   #8,%d0
        move.b  %d0,(%a0)
        move.b  %d1,6(%a0)
        lsr.w   #8,%d1
        move.b  %d1,4(%a0)
        adda.w  #8,%a0
        addq.b  #1,%d7
        eori.w  #0x7fff,BACKDROP        /* record IRQ positions on video too */
other_irq:
        rte
