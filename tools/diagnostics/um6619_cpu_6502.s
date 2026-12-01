; SPDX-License-Identifier: GPL-3.0-or-later
; ca65/ld65 payload: copy to sound RAM $1000 before releasing reset.
.segment "CODE"
payload:
        sei
        cld
        ldx #$ff
        txs
        sed
        clc
        lda #$99
        adc #$01
        sta $18f0               ; decimal result and raw PHP byte
        php
        pla
        sta $18f1
        cld
        lda #$50
        sta $02ff
        lda #$10
        sta $0200               ; NMOS JMP high byte (page wrap)
        lda #$11
        sta $0300               ; CMOS JMP high byte (linear)
        jmp ($02ff)

        .res $50 - (* - payload), $ea
        lda #$4e                ; N
        jmp finish
        .res $150 - (* - payload), $ea
        lda #$43                ; C
finish:
        sta $18f2
        lda #$a5
        sta $18f3
halt:
        jmp halt
