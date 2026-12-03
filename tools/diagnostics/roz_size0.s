/* SPDX-License-Identifier: GPL-3.0-or-later
 * Super A'Can tiled ROZ size-zero probe. Shows the same map at 2/4/8bpp,
 * first clipped, then wrapped. See AGENTS.md for build and interpretation.
 */
        .cpu 68000
        .text
        .long   0xfcfff0, start
        .rept   62
        .long   other_irq
        .endr
        .org    0x400

        .equ    VPOS, 0xf00002
        .equ    VIDEO, 0xf00008
        .equ    ROZ, 0xf00180
        .equ    PALETTE, 0xf00200
        .equ    VRAM, 0xf40000
        .equ    MAP, 0xf50000

start:
        move.w  #0x2700,%sr
        clr.w   0xe90010                 /* mask host line and vblank IRQs */
        clr.w   0xe9001c                 /* halt the sound CPU */
        move.w  #0x0100,VIDEO            /* H320, all layers disabled */
        clr.w   0xf001f0                 /* tiled, not bitmap */
        clr.w   ROZ+2
        clr.l   ROZ+4                    /* X origin */
        clr.l   ROZ+8                    /* Y origin */
        move.w  #0x0100,ROZ+12           /* A = 1 */
        clr.l   ROZ+14                   /* B = C = 0 */
        move.w  #0x0200,ROZ+18           /* D = 2: both Y edges are visible */
        move.w  #0x4000,ROZ+20           /* map at byte $10000 */
        clr.w   ROZ+22                   /* tile bank 0 */
        clr.w   PALETTE
        move.w  #0x03e0,PALETTE+4        /* green outside the 64-entry map */
        move.w  #0x7fff,PALETTE+6        /* white top and left edges */

        lea     MAP,%a0
        moveq   #0,%d0
map_entry:
        moveq   #1,%d1
        cmpi.w  #64,%d0
        bcc.s   guard_entry
        cmpi.w  #8,%d0
        bcs.s   border_entry             /* first row of an 8x8 map */
        move.w  %d0,%d2
        andi.w  #7,%d2
        bne.s   put_entry
border_entry:
        moveq   #3,%d1                   /* first column of an 8x8 map */
        bra.s   put_entry
guard_entry:
        moveq   #2,%d1
put_entry:
        move.w  %d1,(%a0)+
        addq.w  #1,%d0
        cmpi.w  #1024,%d0
        bne.s   map_entry

cycle:
        lea     depths,%a1
        moveq   #1,%d7                   /* depth codes 1, 2, 3 */
next_depth:
        bsr.s   vblank
        move.w  #0x0100,VIDEO
        move.w  (%a1)+,PALETTE+2         /* depth marker: interior colour */
        move.w  (%a1)+,%d0              /* words per tile */
        move.w  (%a1)+,%d1              /* repeated packed pen 1 */
        lea     VRAM,%a0
        move.w  %d0,%d2
        add.w   %d2,%d2
        adda.w  %d2,%a0                 /* skip unused tile zero */
        moveq   #2,%d3
tile:
        move.w  %d0,%d2
        subq.w  #1,%d2
tile_word:
        move.w  %d1,(%a0)+
        dbra    %d2,tile_word
        add.w   -2(%a1),%d1
        dbra    %d3,tile

        bsr.s   vblank
        move.w  %d7,ROZ                 /* size zero, clip */
        move.w  #0x0104,VIDEO
        bsr.s   hold
        ori.w   #0x0020,ROZ              /* size zero, wrap */
        bsr.s   hold
        addq.w  #1,%d7
        cmpi.w  #4,%d7
        bne.s   next_depth
        bra.s   cycle

hold:
        move.w  #179,%d4
hold_frame:
        bsr.s   vblank
        dbra    %d4,hold_frame
        rts

vblank:
        cmpi.w  #240,VPOS
        beq.s   vblank
wait_vblank:
        cmpi.w  #240,VPOS
        bne.s   wait_vblank
        rts

other_irq:
        rte

depths:
        .word   0x001f, 8, 0x5555       /* 2bpp, red interior */
        .word   0x03ff,16, 0x1111       /* 4bpp, yellow interior */
        .word   0x7c00,32, 0x0101       /* 8bpp, blue interior */
