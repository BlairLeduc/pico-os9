; vm_6809.asm — MC6809 VM test program assembled with lwasm (--6809 -f raw).
; Mapped read-only at $E000 (DAT slot 7).
; Data/stack mapped read-write at $0000 (slot 0) and $2000 (slot 1).

        pragma  6809
        org     $E000

; Entry table at $E000
        fdb     start
        fdb     fault_read
        fdb     fault_write
        fdb     fault_hcf

; Entry 0: compute sum 1..100, cross-slot copy ($1FF8..$2007),
; call SWI2 #$0C (F$ID-like syscall), and return result via SWI2 #$06 (F$Exit).
start:
        lds     #$1F00
        ldu     #$0100
        lda     #$00
        tfr     a,dp

        ; Sum 1..100 into D (= 5050 = $13BA) via subroutine
        ldd     #100
        bsr     sum_to_d
        std     $0010           ; store result in slot 0

        ; Write 16-byte pattern straddling slot 0 / slot 1 boundary ($1FF8..$2007)
        ldx     #$1FF8
        ldb     #16
        lda     #$A0
fill_lp:
        sta     ,x+
        inca
        decb
        bne     fill_lp

        ; Verify cross-slot sum of those 16 bytes ($A0..$AF -> sum = $0A78)
        ldx     #$1FF8
        ldy     #0
        ldb     #16
chk_lp:
        lda     ,x+
        leay    a,y             ; signed! use clra/addd instead below
        decb
        bne     chk_lp

        ; Unsigned sum into D:
        ldx     #$1FF8
        ldd     #0
        ldy     #16
usum_lp:
        addb    ,x+
        adca    #0
        leay    -1,y
        bne     usum_lp
        std     $2010           ; store cross-slot sum in slot 1

        ; Invoke SWI2 #$0C (F$ID test): host returns A=$2A, Y=$1234, CC.C=0
        ldx     #$BEEF
        swi2
        fcb     $0C
        bcs     err_exit
        sta     $0012
        sty     $0014
        stx     $0016           ; host leaves X untouched ($BEEF)

        ; Exit cleanly with B=0 via SWI2 #$06
        clrb
        swi2
        fcb     $06
        bra     *

err_exit:
        ldb     #$FF
        swi2
        fcb     $06
        bra     *

sum_to_d:
        pshs    x,y
        tfr     d,x
        ldd     #0
sum_lp:
        pshs    x
        addd    ,s++
        leax    -1,x
        bne     sum_lp
        puls    x,y,pc

; Entry 1: a read from unmapped slot 2 ($4000) goes on, as on a CoCo 3
; (DAT.Free is RAM there); a jump there faults on the fetch
fault_read:
        lda     $4000
        sta     $0020
        jmp     $4000

; Entry 2: fault write to read-only code slot 7 ($E000)
fault_write:
        lda     #$55
        sta     $E000
        nop

; Entry 3: undocumented HCF ($14)
fault_hcf:
        fcb     $14
        nop
