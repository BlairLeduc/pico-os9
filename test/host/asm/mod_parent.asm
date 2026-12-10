* mod_parent.asm — Multi-process OS-9 coordinator testing F$Fork, F$Wait,
* F$Send, S$Kill, F$Chain, and concurrent reentrant 6809 & 6309 children.
*
        mod     eom,name,$11,$81,start,$0300
name    fcs     /Parent/

* Variables in data area (U = $0000)
p_c1    equ     $00             ; Worker6809('E', 11)
p_c2    equ     $01             ; Worker6809('E', 22) - concurrent shared module
p_c3    equ     $02             ; Worker6309('A') -> exits $5A
p_c4    equ     $03             ; Worker6809('S') -> woken with sig 42 -> exits 52
p_c5    equ     $04             ; Worker6309('S') -> woken with sig 33 -> exits $77
p_c6    equ     $05             ; Worker6809('K') -> killed with S$Kill -> exits 228
p_c7    equ     $06             ; Worker6809('C') -> chains to Worker6309('P') -> exits own PID
reaped  equ     $07

start   clr     reaped,u

        * 1. Fork child 1: Worker6809("E\x0B") -> exits 11
        lda     #$00
        ldb     #$00
        leax    s_w68,pcr
        ldy     #2
        pshs    u
        leau    arg_e1,pcr
        os9     $03             ; F$Fork
        puls    u
        lbcs    fail1
        sta     p_c1,u

        * 2. Fork child 2: Worker6809("E\x16") -> exits 22 (reentrant share)
        lda     #$00
        ldb     #$00
        leax    s_w68,pcr
        ldy     #2
        pshs    u
        leau    arg_e2,pcr
        os9     $03             ; F$Fork
        puls    u
        lbcs    fail2
        sta     p_c2,u

        * 3. Fork child 3: Worker6309("A") -> exits $5A
        lda     #$00
        ldb     #$00
        leax    s_w63,pcr
        ldy     #1
        pshs    u
        leau    arg_a,pcr
        os9     $03
        puls    u
        lbcs    fail3
        sta     p_c3,u

        * 4. Fork child 4: Worker6809("S") (sleeps 19 ticks with F$Icpt)
        lda     #$00
        ldb     #$00
        leax    s_w68,pcr
        ldy     #1
        pshs    u
        leau    arg_s,pcr
        os9     $03
        puls    u
        lbcs    fail4
        sta     p_c4,u

        * 5. Fork child 5: Worker6309("S") (sleeps 39 ticks with 6309 F$Icpt)
        lda     #$00
        ldb     #$00
        leax    s_w63,pcr
        ldy     #1
        pshs    u
        leau    arg_s,pcr
        os9     $03
        puls    u
        lbcs    fail5
        sta     p_c5,u

        * 6. Fork child 6: Worker6809("K") (infinite sleep, to be S$Kill'd)
        lda     #$00
        ldb     #$00
        leax    s_w68,pcr
        ldy     #1
        pshs    u
        leau    arg_k,pcr
        os9     $03
        puls    u
        lbcs    fail6
        sta     p_c6,u

        * 7. Fork child 7: Worker6809("C") (chains to Worker6309("P"))
        lda     #$00
        ldb     #$00
        leax    s_w68,pcr
        ldy     #1
        pshs    u
        leau    arg_c,pcr
        os9     $03
        puls    u
        lbcs    fail7
        sta     p_c7,u

        * Sleep 3 ticks so c4, c5, c6 have installed F$Icpt and entered F$Sleep
        ldx     #4
        os9     $0A             ; F$Sleep(4) = 3 ticks

        * Send signal 42 to c4, signal 33 to c5, S$Kill (0) to c6
        lda     p_c4,u
        ldb     #42
        os9     $08             ; F$Send
        lbcs    fail8

        lda     p_c5,u
        ldb     #33
        os9     $08             ; F$Send
        lbcs    fail9

        lda     p_c6,u
        clrb                    ; S$Kill = 0
        os9     $08             ; F$Send
        lbcs    fail10

        * Reap all 7 children via F$Wait and check each exit status!
wait_loop
        os9     $04             ; F$Wait -> A=child PID, B=exit status
        bcs     wait_done
        inc     reaped,u
        cmpa    p_c1,u
        beq     chk_c1
        cmpa    p_c2,u
        beq     chk_c2
        cmpa    p_c3,u
        beq     chk_c3
        cmpa    p_c4,u
        beq     chk_c4
        cmpa    p_c5,u
        beq     chk_c5
        cmpa    p_c6,u
        beq     chk_c6
        cmpa    p_c7,u
        beq     chk_c7
        ldb     #200            ; unexpected child PID
        os9     $06

chk_c1  cmpb    #11
        bne     bad_st
        bra     wait_loop
chk_c2  cmpb    #22
        bne     bad_st
        bra     wait_loop
chk_c3  cmpb    #$5A
        bne     bad_st
        bra     wait_loop
chk_c4  cmpb    #52
        bne     bad_st
        bra     wait_loop
chk_c5  cmpb    #$77
        bne     bad_st
        bra     wait_loop
chk_c6  cmpb    #228            ; OS9_E_PRCABT
        bne     bad_st
        bra     wait_loop
chk_c7  cmpb    p_c7,u          ; Worker6309("P") exits with its own PID (same as c7!)
        bne     bad_st
        bra     wait_loop

wait_done
        cmpb    #226            ; OS9_E_NOCHLD
        bne     fail11
        lda     reaped,u
        cmpa    #7
        bne     fail12
        clrb
        os9     $06             ; Success!

bad_st  os9     $06             ; exit with offending child's actual status B
fail1   ldb     #201
        os9     $06
fail2   ldb     #202
        os9     $06
fail3   ldb     #203
        os9     $06
fail4   ldb     #204
        os9     $06
fail5   ldb     #205
        os9     $06
fail6   ldb     #206
        os9     $06
fail7   ldb     #207
        os9     $06
fail8   ldb     #208
        os9     $06
fail9   ldb     #209
        os9     $06
fail10  ldb     #211
        os9     $06
fail11  ldb     #212
        os9     $06
fail12  ldb     #213
        os9     $06

s_w68   fcs     /Worker6809/
s_w63   fcs     /Worker6309/
arg_e1  fcb     'E',11
arg_e2  fcb     'E',22
arg_a   fcb     'A'
arg_s   fcb     'S'
arg_k   fcb     'K'
arg_c   fcb     'C'

        emod
eom     equ     *
