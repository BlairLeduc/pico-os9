; vm_trap.asm — Tests SWI, SWI2, SWI3, and F$Icpt signal delivery + RTI
; on both MC6809 (12-byte E=1 frame) and HD6309-native (14-byte E=1 frame).
; Uses only common 6809/6309 opcodes so the same binary runs on both CPUs!

        pragma  6809
        org     $E000

; Vector table at $E000
        fdb     test_swi_all
        fdb     swi_handler
        fdb     swi3_handler
        fdb     sig_loop
        fdb     sig_handler
        fdb     test_swi2_override
        fdb     swi2_custom_handler
        fdb     test_swi_unset

; Entry 0: test SWI ($3F), SWI3 ($11 $3F), and SWI2 ($10 $3F)
test_swi_all:
        lds     #$1F00
        andcc   #$00            ; clear I and F
        ldd     #$1122
        ldx     #$3344
        ldy     #$5566
        ldu     #$7788

        ; Call SWI -> handler records CC (I+F must be set) & increments $0040
        swi
        ; Verify all registers & S survived RTI
        std     $0050
        stx     $0052
        sty     $0054
        stu     $0056
        sts     $0058
        tfr     cc,a
        sta     $005A           ; I and F must be clear again after RTI
        ldd     #$1122          ; restore D after TFR CC,A

        ; Call SWI3 -> handler records CC (I+F must remain clear) & increments $0041
        swi3
        std     $0060
        stx     $0062
        sty     $0064
        stu     $0066
        sts     $0068

        ; Call two SWI2 syscalls: first continues slice (#$25), second yields (#$06)
        swi2
        fcb     $25             ; host sets D = 60 and returns true (continue)
        std     $006A
        clrb
        swi2
        fcb     $06             ; host returns false (yield/exit)
        bra     *

swi_handler:
        tfr     cc,a
        sta     $0042           ; save CC seen inside SWI handler
        inc     $0040
        ; Clobber all registers to prove RTI restores them!
        ldd     #$AAAA
        ldx     #$BBBB
        ldy     #$CCCC
        ldu     #$DDDD
        rti

swi3_handler:
        tfr     cc,a
        sta     $0043           ; save CC seen inside SWI3 handler
        inc     $0041
        ldd     #$9999
        ldx     #$8888
        ldy     #$7777
        ldu     #$6666
        rti

; Entry 1: foreground loop interrupted asynchronously by os9_vm_deliver_signal()
; Runs 200 iterations adding X into $0070; signal handler runs mid-loop and
; returns via RTI. Every register must survive untouched.
sig_loop:
        lds     #$1F00
        ldu     #$1234
        ldy     #$5678
        ldd     #0
        ldx     #200
sig_lp:
        addd    #3              ; 200 * 3 = 600 ($0258)
        leax    -1,x
        bne     sig_lp
        std     $0070
        sty     $0072           ; must still be $5678
        stu     $0074           ; must still be $1234
        sts     $0076           ; must still be $1F00
        swi2
        fcb     $06
        bra     *

; Signal intercept handler (F$Icpt): receives B=signal, U=sig_dat
sig_handler:
        stb     $0080           ; record signal number
        stu     $0082           ; record U (sig_dat)
        inc     $0084           ; count invocations
        ; Clobber registers before RTI to prove full E=1 frame restoration!
        ldd     #$DEAD
        ldx     #$BEEF
        ldy     #$CAFE
        ldu     #$F00D
        rti

; Entry 2: custom SWI2 override (F$SSWI A=2)
test_swi2_override:
        lds     #$1F00
        ldd     #$4242
        swi2                    ; jumps to swi2_custom_handler (no func byte consumed!)
        std     $0090
        sts     $0092
        ; Loop forever (host runs fixed cycle slice)
        bra     *

swi2_custom_handler:
        inc     $0094
        ldd     #$0000
        rti

; Entry 3: unset SWI
test_swi_unset:
        lds     #$1F00
        swi
        nop
