* mod_worker6309.asm — HD6309 native-mode OS-9 Program module (M2 test).
*
* Mode is selected by first parameter byte at ,X:
*   'A' : compute 6309 native arithmetic (LDQ/ADDR/MULD/DIVD) and exit with $5A
*   'S' : install F$Icpt, preload W=$CAFE, sleep X=40; intercept checks B==33
*         and U==$1234 then RTIs; main verifies W==$CAFE preserved across
*         14-byte 6309-native E=1 signal frame and exits with $77.
*   'P' : return own PID via F$Exit (verifies F$Chain keeps same PID).
*
        mod     eom,name,$17,$A1,start,$0200
name    fcs     /Worker6309/

sig_hit equ     $00
sig_val equ     $01
sig_u   equ     $02

start   clr     sig_hit,u
        clr     sig_val,u
        lda     ,x
        cmpa    #'A'
        beq     do_arith
        cmpa    #'S'
        beq     do_sig6309
        cmpa    #'P'
        beq     do_pid
        ldb     #$FE
        os9     $06             ; F$Exit

* 6309 native arithmetic check: (12 * 15) / 2 = 90 ($5A)
do_arith
        ldd     #12
        muld    #15             ; Q = 180 -> D=0, W=180
        tfr     w,d             ; D = 180
        divd    #2              ; B = 90 ($5A), A = 0
        cmpb    #$5A
        bne     arith_fail
        os9     $06             ; F$Exit with B = $5A
arith_fail
        ldb     #$EE
        os9     $06

* 6309 native signal intercept check (14-byte E=1 frame preserves W)
do_sig6309
        pshs    u               ; save our data base
        leax    sig_hdl,pcr
        ldu     #$1234          ; custom sig_dat passed in U to handler
        os9     $09             ; F$Icpt
        puls    u
        bcs     sig_fail
        ldw     #$CAFE          ; 6309 W register must survive intercept + RTI
        ldx     #40             ; sleep 39 ticks (parent wakes early with sig 33)
        os9     $0A             ; F$Sleep
        bcs     sig_fail
        cmpw    #$CAFE
        bne     sig_fail
        cmpx    #0              ; must have remaining ticks > 0
        beq     sig_fail
        lda     sig_hit,u
        cmpa    #1
        bne     sig_fail
        lda     sig_val,u
        cmpa    #33
        bne     sig_fail
        ldb     #$77
        os9     $06
sig_fail
        ldb     #$EF
        os9     $06

sig_hdl
        cmpu    #$1234
        bne     sig_bad
        ldx     #$0000          ; data base is $0000
        inc     sig_hit,x
        stb     sig_val,x
        ldw     #$5555          ; clobber W in handler; RTI must restore $CAFE!
        rti
sig_bad
        rti

do_pid
        os9     $0C             ; F$ID -> A = PID
        tfr     a,b
        os9     $06             ; F$Exit with B = PID

        emod
eom     equ     *
