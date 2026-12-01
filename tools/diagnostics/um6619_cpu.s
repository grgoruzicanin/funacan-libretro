/* SPDX-License-Identifier: GPL-3.0-or-later
 * Run decimal ADC and indirect JMP from shared sound RAM, then retain
 * the unclassified result bytes in cartridge SRAM. See AGENTS.md.
 */
        .cpu 68000
        .text
        .long   0xfcfff0, start
        .rept   62
        .long   other_irq
        .endr
        .org    0x400

start:
        move.w  #0x2700,%sr
        clr.w   0xe90010
        clr.w   0xe9001c
        clr.w   0xf00008
        move.w  #0x001f,0xf00200       /* red until a valid response */
        move.b  #'6',0xec0001
        move.b  #'6',0xec0003
        move.b  #'1',0xec0005
        move.b  #'9',0xec0007
        lea     sound_code,%a0
        lea     0xe81000,%a1
        move.w  #sound_size-1,%d0
load:
        move.b  (%a0)+,(%a1)+
        dbra    %d0,load
        clr.b   0xe818f3
        clr.b   0xe8fffc              /* 6502 vector byte order is little-endian */
        move.b  #0x10,0xe8fffd
        move.w  #1,0xe9001c
        move.w  #0x1fff,%d0
wait:
        cmpi.b  #0xa5,0xe818f3
        beq.s   record
        dbra    %d0,wait
record:
        clr.w   0xe9001c
        lea     0xe818f0,%a0
        lea     0xec0009,%a1
        moveq   #3,%d0
copy:
        move.b  (%a0)+,(%a1)
        addq.l  #2,%a1
        dbra    %d0,copy
        cmpi.b  #0xa5,0xec000f
        bne.s   halt
        cmpi.b  #'C',0xec000d
        bne.s   nmos
        move.w  #0x03e0,0xf00200      /* green: linear JMP pointer */
        bra.s   halt
nmos:
        cmpi.b  #'N',0xec000d
        bne.s   halt
        move.w  #0x7c00,0xf00200      /* blue: page-wrap JMP pointer */
halt:
        stop    #0x2700
        bra.s   halt
other_irq:
        rte

sound_code:
        .incbin "um6619_cpu.bin"
        .equ    sound_size, .-sound_code
        .even
