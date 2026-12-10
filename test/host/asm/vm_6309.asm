; vm_6309.asm — HD6309 native-mode VM test program assembled with lwasm (--6309 -f raw).
; Mapped read-only at $E000 (DAT slot 7).
; Data/stack mapped read-write at $0000 (slot 0) and $2000 (slot 1).

        pragma  6309
        org     $E000

; Entry table at $E000
        fdb     start
        fdb     trap_div0
        fdb     trap_ill

start:
        lds     #$1F00
        ldmd    #$01            ; ensure native mode (MD.NM = 1)

        ; 32-bit MULD: 1000 * 500 = 500000 = $0007A120 (D=$0007, W=$A120)
        ldd     #1000
        muld    #500
        stq     $0020           ; store Q (D:W) to $0020..$0023

        ; 32/16 DIVQ: 500000 / 700 -> Q(W)=714 ($02CA), rem(D)=200 ($00C8)
        ldq     $0020
        divq    #700
        std     $0024           ; remainder = 200
        stw     $0026           ; quotient  = 714

        ; 16/8 DIVD: 1000 / 13 -> quot(B)=76 ($4C), rem(A)=12 ($0C)
        ldd     #1000
        divd    #13
        std     $0028           ; A=12, B=76

        ; TFM X+,Y+ copying 32 bytes across DAT slot boundary ($1FF0 -> $2010)
        ldx     #$1FF0
        ldb     #32
        lda     #$10
fill_src:
        sta     ,x+
        inca
        decb
        bne     fill_src

        ldx     #$1FF0
        ldy     #$2010
        ldw     #32
        tfm     x+,y+

        ; Preserve W across SWI2 syscall (F$ID-like #$0C)
        ldw     #$CAFE
        pshsw
        pulsw                   ; exercise PSHSW/PULSW
        swi2
        fcb     $0C
        stw     $002A           ; must still be $CAFE

        clrb
        swi2
        fcb     $06
        bra     *

; Entry 1: DIVD by zero -> OS9_VM_STOP_TRAP_DIV0 (MD.D0 set)
trap_div0:
        ldd     #100
        divd    #0
        nop

; Entry 2: illegal HD6309 opcode ($10 $00) -> OS9_VM_STOP_TRAP_ILL (MD.IL set)
trap_ill:
        fcb     $10,$00
        nop
