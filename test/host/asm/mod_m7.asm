* mod_m7.asm — 6809 OS-9 Level 2 module verifying M7 syscalls:
*   F$Alarm ($1E), F$TimAlm ($26), F$VIRQ ($27), SS.Tone ($98),
*   console BEL ($07), and /t1 SS.ComSt ($28).
*
        mod     eom,name,$11,$81,start,$0400
name    fcs     /TestM7/

* Data area offsets (U = $0000)
my_pid  equ     $00
sig_cnt equ     $01
sig_lst equ     $02
alm_id  equ     $04             ; 2 bytes
t1_path equ     $06
alm_pkt equ     $10             ; 6 bytes
get_pkt equ     $18             ; 6 bytes
vrq_pkt equ     $20             ; 5 bytes (Vi.Cnt, Vi.Rst, Vi.Stat)
bel_buf equ     $28             ; 1 byte
opt_buf equ     $30             ; 32 bytes (SS.Opt)
vrq_arr equ     $60             ; 17 x 5 = 85 bytes for E$Poll table-full test
tmp_cnt equ     $07             ; loop counter

start   clr     sig_cnt,u
        clr     sig_lst,u

        * Get own PID
        os9     $0C             ; F$ID -> A=PID
        sta     my_pid,u

        * Install signal intercept handler
        leax    sig_hdl,pcr
        os9     $09             ; F$Icpt
        lbcs    fail01

        * ---- 1. F$Alarm ($1E) ----
        * 1a. Invalid D=3 -> E$IllArg (187)
        ldd     #$0003
        leax    alm_pkt,u
        os9     $1E             ; F$Alarm
        lbcc    fail02
        cmpb    #187
        lbne    fail02

        * 1b. Set process alarm for 2026-12-11 10:01 (host starts at 10:00:59)
        lda     #126
        sta     alm_pkt+0,u
        lda     #12
        sta     alm_pkt+1,u
        lda     #11
        sta     alm_pkt+2,u
        lda     #10
        sta     alm_pkt+3,u
        lda     #1
        sta     alm_pkt+4,u
        lda     my_pid,u
        ldb     #42             ; signal 42
        leax    alm_pkt,u
        os9     $1E             ; F$Alarm
        lbcs    fail03

        * 1c. Read back via F$Alarm D=2
        ldd     #$0002
        leax    get_pkt,u
        os9     $1E
        lbcs    fail04
        cmpa    my_pid,u
        lbne    fail04
        cmpb    #42
        lbne    fail04
        lda     get_pkt+4,u
        cmpa    #1
        lbne    fail04

        * 1d. Sleep indefinitely until minute alarm delivers signal 42
        ldx     #0
        os9     $0A             ; F$Sleep
        lda     sig_lst,u
        cmpa    #42
        lbne    fail05

        * 1e. Verify alarm now reports $FFFF (fired)
        ldd     #$0002
        leax    get_pkt,u
        os9     $1E
        lbcs    fail06
        cmpd    #$FFFF
        lbne    fail06

        * 1f. Clear alarm (D=0) and verify D==0
        ldd     #$0000
        os9     $1E
        lbcs    fail07
        ldd     #$0002
        leax    get_pkt,u
        os9     $1E
        lbcs    fail07
        cmpd    #$0000
        lbne    fail07

        * 1g. Set bell alarm (D=1) for 10:02 and sleep 65s-worth (wait: 65 ticks
        *     only if host advances; instead set for 10:02 and sleep 3610 ticks)
        lda     #2
        sta     alm_pkt+4,u
        ldd     #$0001
        leax    alm_pkt,u
        os9     $1E
        lbcs    fail08
        ldx     #3610           ; ~60.16 seconds -> crosses 10:02:00
        os9     $0A
        ldd     #$0002
        leax    get_pkt,u
        os9     $1E
        lbcs    fail09
        cmpd    #$FFFF
        lbne    fail09

        * ---- 2. F$TimAlm ($26) ----
        * 2a. One-shot alarm: A=1, B=50, X=10 ticks
        clr     sig_cnt,u
        clr     sig_lst,u
        lda     #1
        ldb     #50
        ldx     #10
        os9     $26             ; F$TimAlm
        lbcs    fail10
        stx     alm_id,u

        * 2b. Query remaining ticks (A=3, X=id) -> Y==10
        lda     #3
        ldx     alm_id,u
        os9     $26
        lbcs    fail11
        cmpy    #10
        lbne    fail11

        * 2c. Sleep indefinitely until signal 50 arrives
        ldx     #0
        os9     $0A
        lda     sig_lst,u
        cmpa    #50
        lbne    fail12

        * 2d. Cyclic alarm: A=2, B=51, X=5 ticks; collect 3 signals then delete
        clr     sig_cnt,u
        clr     sig_lst,u
        lda     #2
        ldb     #51
        ldx     #5
        os9     $26             ; F$TimAlm
        lbcs    fail13
        stx     alm_id,u

cyc_lp  ldx     #0
        os9     $0A
        lda     sig_lst,u
        cmpa    #51
        lbne    fail14
        lda     sig_cnt,u
        cmpa    #3
        blo     cyc_lp

        * Delete cyclic alarm (A=0, X=id) and sleep 12 ticks; count must stay 3
        lda     #0
        ldx     alm_id,u
        os9     $26
        lbcs    fail15
        ldx     #13
        os9     $0A
        lda     sig_cnt,u
        cmpa    #3
        lbne    fail16

        * 2e. F$TimAlm table-full (16 slots -> 17th returns E$TblFul=193) + delete-all (A=0,X=0)
        lda     #16
        sta     tmp_cnt,u
ta_fill lda     #1
        ldb     #52
        ldx     #5000
        os9     $26             ; F$TimAlm
        lbcs    fail33
        dec     tmp_cnt,u
        bne     ta_fill
        * 17th must fail with E$TblFul (193)
        lda     #1
        ldb     #52
        ldx     #5000
        os9     $26
        lbcc    fail33
        cmpb    #193
        lbne    fail33
        * Delete all (A=0, X=0) -> next install must succeed, then delete-all again
        lda     #0
        ldx     #0
        os9     $26
        lbcs    fail34
        lda     #1
        ldb     #52
        ldx     #5000
        os9     $26
        lbcs    fail34
        lda     #0
        ldx     #0
        os9     $26
        lbcs    fail34

        * ---- 3. F$VIRQ ($27) ----
        * 3a. One-shot VIRQ: Vi.Cnt=4, Vi.Rst=0, Vi.Stat=0
        *     Also test duplicate install updates Vi.Cnt in place (no double decrement!)
        ldd     #0
        std     vrq_pkt+2,u
        clr     vrq_pkt+4,u
        ldx     #1              ; non-zero = install
        ldd     #2              ; initial 2 ticks
        leay    vrq_pkt,u
        os9     $27             ; F$VIRQ
        lbcs    fail17
        * Re-install same packet with 4 ticks (updates in place)
        ldx     #1
        ldd     #4
        leay    vrq_pkt,u
        os9     $27
        lbcs    fail17
        ldx     #3              ; sleep 2 ticks -> Vi.Cnt must still be >0 (2, not 0!)
        os9     $0A
        lda     vrq_pkt+4,u
        anda    #$01
        lbne    fail18
        ldx     #4              ; sleep 3 more ticks -> triggers & auto-deletes
        os9     $0A
        lda     vrq_pkt+4,u
        anda    #$01
        lbeq    fail18
        ldd     vrq_pkt+0,u
        lbne    fail18

        * 3b. Cyclic VIRQ: Vi.Cnt=3, Vi.Rst=3, Vi.Stat=$80
        ldd     #3
        std     vrq_pkt+2,u
        lda     #$80
        sta     vrq_pkt+4,u
        ldx     #1
        ldd     #3
        leay    vrq_pkt,u
        os9     $27
        lbcs    fail19
        ldx     #5              ; sleep 4 ticks -> triggers & resets
        os9     $0A
        lda     vrq_pkt+4,u
        anda    #$01
        lbeq    fail20
        * Clear IFlag, keep $80, sleep 4 more ticks -> must trigger again
        lda     #$80
        sta     vrq_pkt+4,u
        ldx     #5
        os9     $0A
        lda     vrq_pkt+4,u
        anda    #$01
        lbeq    fail21
        * Delete VIRQ (X=0, Y=pkt), clear flag, sleep 6 ticks -> must NOT trigger
        ldx     #0
        leay    vrq_pkt,u
        os9     $27
        lbcs    fail22
        lda     #$80
        sta     vrq_pkt+4,u
        ldx     #7
        os9     $0A
        lda     vrq_pkt+4,u
        anda    #$01
        lbne    fail23

        * 3c. F$VIRQ table-full (16 slots -> 17th returns E$Poll=202), then delete all 16
        lda     #16
        sta     tmp_cnt,u
        leay    vrq_arr,u
vq_fill clr     4,y
        ldx     #1
        ldd     #5000
        os9     $27
        lbcs    fail35
        leay    5,y
        dec     tmp_cnt,u
        bne     vq_fill
        * 17th must fail with E$Poll (202)
        clr     4,y
        ldx     #1
        ldd     #5000
        os9     $27
        lbcc    fail35
        cmpb    #202
        lbne    fail35
        * Clean up all 16 VIRQs
        lda     #16
        sta     tmp_cnt,u
        leay    vrq_arr,u
vq_del  ldx     #0
        os9     $27
        lbcs    fail35
        leay    5,y
        dec     tmp_cnt,u
        bne     vq_del

        * ---- 4. SS.Tone ($98) & BEL ($07) on path 1 (/term) ----
        * 4a. Invalid pitch Y=0 -> E$IllArg (187)
        lda     #1
        ldb     #$98            ; SS.Tone
        ldx     #$3F05
        ldy     #0
        os9     $8E             ; I$SetStt
        lbcc    fail24
        cmpb    #187
        lbne    fail24

        * 4b. Invalid pitch Y=$1000 -> E$IllArg (187)
        lda     #1
        ldb     #$98
        ldx     #$3F05
        ldy     #$1000
        os9     $8E
        lbcc    fail25
        cmpb    #187
        lbne    fail25

        * 4c. Valid tone X=$3F05 (vol=63, dur=5 ticks), Y=3840 (~432 Hz)
        *     Must return OK and PRESERVE X == $3F05!
        lda     #1
        ldb     #$98
        ldx     #$3F05
        ldy     #3840
        os9     $8E
        lbcs    fail26
        cmpx    #$3F05
        lbne    fail27

        * 4c2. Early-signal wakeup during SS.Tone must ALSO preserve X == $3F14!
        clr     sig_lst,u
        lda     #1              ; one-shot TimAlm after 2 ticks -> sig 55
        ldb     #55
        ldx     #2
        os9     $26
        lbcs    fail36
        lda     #1
        ldb     #$98            ; SS.Tone for 20 ticks ($14), interrupted at tick 2
        ldx     #$3F14
        ldy     #3840
        os9     $8E
        lbcs    fail36
        cmpx    #$3F14
        lbne    fail36
        lda     sig_lst,u
        cmpa    #55
        lbne    fail36

        * 4d. Write BEL ($07) to path 1 (/term)
        lda     #$07
        sta     bel_buf,u
        lda     #1
        leax    bel_buf,u
        ldy     #1
        os9     $8A             ; I$Write
        lbcs    fail28

        * ---- 5. /t1 SS.ComSt ($28) & SS.Opt ($00) baud/parity updates ----
        lda     #$03            ; UPDAT.
        leax    s_t1,pcr
        os9     $84             ; I$Open
        lbcs    fail29
        sta     t1_path,u

        * SetStat SS.ComSt: Y = $6006 (Even parity, 9600 baud)
        lda     t1_path,u
        ldb     #$28            ; SS.ComSt
        ldy     #$6006
        os9     $8E             ; I$SetStt
        lbcs    fail30

        * GetStat SS.ComSt: must return Y == $6006, B == 0
        lda     t1_path,u
        ldb     #$28
        ldy     #$0000
        os9     $8D             ; I$GetStt
        lbcs    fail31
        cmpy    #$6006
        lbne    fail31
        tstb
        lbne    fail31

        * GetStat SS.Opt -> change PD.PAR ($14) = $20 (Odd), PD.BAU ($15) = $07 (19200) -> SetStat SS.Opt
        lda     t1_path,u
        ldb     #$00            ; SS.Opt
        leax    opt_buf,u
        os9     $8D             ; I$GetStt
        lbcs    fail37
        lda     #$20
        sta     opt_buf+$14,u
        lda     #$07
        sta     opt_buf+$15,u
        lda     t1_path,u
        ldb     #$00            ; SS.Opt
        leax    opt_buf,u
        os9     $8E             ; I$SetStt (must invoke on_comst!)
        lbcs    fail37

        lda     t1_path,u
        os9     $8F             ; I$Close
        lbcs    fail32

        * ---- 6. Leave active F$Alarm, F$TimAlm & F$VIRQ on exit to verify proc_exit cleanup ----
        lda     #126
        sta     alm_pkt+0,u
        lda     #12
        sta     alm_pkt+1,u
        lda     #31
        sta     alm_pkt+2,u
        lda     #23
        sta     alm_pkt+3,u
        lda     #59
        sta     alm_pkt+4,u
        lda     my_pid,u
        ldb     #60
        leax    alm_pkt,u
        os9     $1E             ; F$Alarm for own PID
        lda     #1
        ldb     #61
        ldx     #5000
        os9     $26             ; F$TimAlm
        ldx     #1
        ldd     #5000
        leay    vrq_pkt,u
        os9     $27             ; F$VIRQ

        * All checks passed!
        clrb
        os9     $06             ; F$Exit(0)

* Signal intercept handler: B = signal, U = data ptr
sig_hdl stb     sig_lst,u
        inc     sig_cnt,u
        rti

s_t1    fcc     "/t1"
        fcb     $0D

fail01  ldb     #1
        lbra    die
fail02  ldb     #2
        lbra    die
fail03  ldb     #3
        lbra    die
fail04  ldb     #4
        lbra    die
fail05  ldb     #5
        lbra    die
fail06  ldb     #6
        lbra    die
fail07  ldb     #7
        lbra    die
fail08  ldb     #8
        lbra    die
fail09  ldb     #9
        lbra    die
fail10  ldb     #10
        lbra    die
fail11  ldb     #11
        lbra    die
fail12  ldb     #12
        lbra    die
fail13  ldb     #13
        lbra    die
fail14  ldb     #14
        lbra    die
fail15  ldb     #15
        lbra    die
fail16  ldb     #16
        lbra    die
fail17  ldb     #17
        lbra    die
fail18  ldb     #18
        lbra    die
fail19  ldb     #19
        lbra    die
fail20  ldb     #20
        lbra    die
fail21  ldb     #21
        lbra    die
fail22  ldb     #22
        lbra    die
fail23  ldb     #23
        lbra    die
fail24  ldb     #24
        lbra    die
fail25  ldb     #25
        lbra    die
fail26  ldb     #26
        lbra    die
fail27  ldb     #27
        lbra    die
fail28  ldb     #28
        lbra    die
fail29  ldb     #29
        lbra    die
fail30  ldb     #30
        lbra    die
fail31  ldb     #31
        lbra    die
fail32  ldb     #32
        lbra    die
fail33  ldb     #33
        lbra    die
fail34  ldb     #34
        lbra    die
fail35  ldb     #35
        lbra    die
fail36  ldb     #36
        lbra    die
fail37  ldb     #37
die     os9     $06

        emod
eom     equ     *
