* mod_worker6809.asm — Reentrant MC6809 OS-9 Program module exercising M2 syscalls.
*
* Parameter byte at ,X selects test mode:
*   'E' <val> : verify initial registers (U==0, DP==0, S==X, Y-X==D), exit <val>
*   'M'       : F$Mem query, expand across 8 KB ($2400), R/W $2100, illegal shrink
*               below S -> E$DelSP (223), legal shrink, exit 0
*   'S'       : F$Icpt + F$Sleep(20); parent wakes with sig 42; verify handler ran
*               with B==42, U==$BEEF, remaining X>0; exit 52
*   'K'       : F$Sleep(0) infinite sleep with no intercept (parent sends S$Kill)
*   'C'       : F$Chain to Worker6309 with "P" (exits with own PID)
*   'U'       : utility syscalls (F$ID, F$SUser, F$TPS, F$Time/F$STime, F$PrsNam,
*               F$CmpNam, F$SchBit/F$AllBit/F$DelBit, F$CRC, F$Link/F$NMLink/F$UnLink,
*               F$PErr); exit 0 on pass
*   'I'       : kernel inspection (F$GBlkMp, F$GModDr+F$CpyMem, F$GPrDsc+F$CpyMem)
*               matching real mfree/mdir/procs; exit 0 on pass
*   'B'       : F$MapBlk / F$ClrBlk (fmapblk.asm, fclrblk.asm): errors, mapping
*               our own data block again, a free block held while mapped;
*               a data block emptied and mapped back; leaves blocks for F$Exit;
*               exit 0 on pass
*
        mod     eom,name,$11,$81,start,$0400
name    fcs     /Worker6809/

* Data area layout (relative to U = $0000)
v_hit   equ     $00
v_sig   equ     $01
v_tmp   equ     $02             ; 6 bytes for time / scratch
v_crc   equ     $08             ; 3 bytes CRC accumulator
v_bmap  equ     $10             ; 4 bytes bitmap (32 bits)
v_buf   equ     $20             ; 64 bytes scratch
v_desc  equ     $100            ; 512 bytes for F$GPrDsc / F$GBlkMp (ends $300)

start   sta     v_tmp,u         ; preserve initial A (hi byte of param_len D)
        clr     v_hit,u
        clr     v_sig,u
        lda     ,x
        cmpa    #'E'
        lbeq    do_echo
        cmpa    #'M'
        lbeq    do_mem
        cmpa    #'S'
        lbeq    do_sleep_sig
        cmpa    #'K'
        lbeq    do_kill_wait
        cmpa    #'C'
        lbeq    do_chain
        cmpa    #'U'
        lbeq    do_utils
        cmpa    #'I'
        lbeq    do_inspect
        cmpa    #'X'
        lbeq    do_extra
        cmpa    #'B'
        lbeq    do_blocks
        ldb     #99
        os9     $06

* ---- 'E' <val>: verify initial register contract (§8 #2) --------------
do_echo
        lda     v_tmp,u         ; restore initial A before checking D == Y - X
        cmpu    #$0000
        bne     fail_e
        pshs    d,x
        tfr     dp,a
        tsta
        bne     fail_e_pop
        tfr     s,d
        addd    #4              ; undo pshs d,x -> original S
        cmpd    2,s             ; original S == X?
        bne     fail_e_pop
        tfr     y,d
        subd    2,s             ; Y - X == D (param_len)?
        cmpd    ,s
        bne     fail_e_pop
        puls    d,x
        ldb     1,x             ; exit status from second parameter byte
        os9     $06
fail_e_pop
        leas    4,s
fail_e
        ldb     #101
        os9     $06

* ---- 'M': F$Mem query / expand > 8 KB / E$DelSP / shrink --------------
do_mem
        ldd     #$0000          ; query current size
        os9     $07             ; F$Mem
        bcs     fail_m1
        cmpd    #$0400          ; initial M$Mem = $0400
        bne     fail_m1
        cmpy    #$0400
        bne     fail_m1

        ldd     #$2380          ; request > 8 KB -> rounds up to $2400 (2 blocks)
        os9     $07             ; F$Mem
        bcs     fail_m2
        cmpd    #$2400
        bne     fail_m2
        cmpy    #$2400
        bne     fail_m2

        lda     #$A5            ; touch second 8 KB block ($2100)
        sta     >$2100
        lda     >$2100
        cmpa    #$A5
        bne     fail_m3

        ldd     #$0100          ; attempt shrink below S (~$03FE) -> must E$DelSP (223)
        os9     $07
        bcc     fail_m4
        cmpb    #223            ; OS9_E_DELSP
        bne     fail_m4

        ldd     #$0500          ; legal shrink back to 1 block ($0500)
        os9     $07
        bcs     fail_m5
        cmpd    #$0500
        bne     fail_m5

        clrb
        os9     $06
fail_m1 ldb     #111
        os9     $06
fail_m2 ldb     #112
        os9     $06
fail_m3 ldb     #113
        os9     $06
fail_m4 ldb     #114
        os9     $06
fail_m5 ldb     #115
        os9     $06

* ---- 'S': F$Icpt + F$Sleep(20) woken early by signal 42 ---------------
do_sleep_sig
        pshs    u
        leax    sig_isr,pcr
        ldu     #$BEEF
        os9     $09             ; F$Icpt
        puls    u
        bcs     fail_s1
        ldx     #20             ; sleep 19 ticks (parent wakes early with sig 42)
        os9     $0A             ; F$Sleep
        bcs     fail_s2
        cmpx    #0              ; must have remaining ticks > 0
        beq     fail_s3
        lda     v_hit,u
        cmpa    #1
        bne     fail_s4
        ldb     v_sig,u
        cmpb    #42
        bne     fail_s5
        addb    #10             ; exit with 52
        os9     $06
fail_s1 ldb     #121
        os9     $06
fail_s2 ldb     #122
        os9     $06
fail_s3 ldb     #123
        os9     $06
fail_s4 ldb     #124
        os9     $06
fail_s5 ldb     #125
        os9     $06

sig_isr
        cmpu    #$BEEF
        bne     sig_isr_bad
        ldx     #$0000
        inc     v_hit,x
        stb     v_sig,x
sig_isr_bad
        rti

* ---- 'K': infinite F$Sleep(0) waiting to be killed --------------------
do_kill_wait
        ldx     #0
        os9     $0A             ; F$Sleep(0) = infinite until signal
        ldb     #130            ; should not return if killed with S$Kill
        os9     $06

* ---- 'C': F$Chain to Worker6309("P") ----------------------------------
do_chain
        lda     #$00            ; any type/lang
        ldb     #$00            ; default mem
        leax    s_w6309,pcr
        ldy     #1
        leau    s_parg,pcr
        os9     $05             ; F$Chain
        ldb     #140            ; only reached if F$Chain failed
        os9     $06

* ---- 'U': Tier A utility syscalls -------------------------------------
do_utils
        * F$TPS -> D == 60
        os9     $25
        lbcs    fail_u1
        cmpd    #60
        lbne    fail_u1

        * F$SUser + F$ID
        ldy     #$0042
        os9     $1C             ; F$SUser
        lbcs    fail_u2
        os9     $0C             ; F$ID
        lbcs    fail_u2
        cmpy    #$0042
        lbne    fail_u2
        tsta
        lbeq    fail_u2

        * F$STime + F$Time
        leax    s_time,pcr
        os9     $16             ; F$STime
        lbcs    fail_u3
        leax    v_tmp,u
        os9     $15             ; F$Time
        lbcs    fail_u3
        lda     v_tmp,u
        cmpa    #126
        lbne    fail_u3
        lda     v_tmp+1,u
        cmpa    #12
        lbne    fail_u3
        lda     v_tmp+2,u
        cmpa    #10
        lbne    fail_u3

        * F$PrsNam on "/d0/Foo.Txt "
        leax    s_path,pcr
        os9     $10             ; F$PrsNam -> "d0", len=2, delim='/'
        lbcs    fail_u4
        cmpb    #2
        lbne    fail_u4
        cmpa    #'/'
        lbne    fail_u4
        tfr     y,x             ; advance to "/Foo.Txt "
        os9     $10             ; F$PrsNam -> "Foo.Txt", len=7, delim=' '
        lbcs    fail_u4
        cmpb    #7
        lbne    fail_u4
        cmpa    #' '
        lbne    fail_u4

        * F$CmpNam (case-insensitive match & mismatch)
        leax    s_cmp1,pcr      ; "foo.txt"
        leay    s_cmp2,pcr      ; "FOO.TX" + ('T'|$80)
        ldb     #7
        os9     $11             ; F$CmpNam -> C=0
        lbcs    fail_u5
        ldb     #6              ; wrong length -> C=1
        os9     $11
        lbcc    fail_u5

        * F$AllBit / F$SchBit / F$DelBit
        clr     v_bmap,u
        clr     v_bmap+1,u
        clr     v_bmap+2,u
        clr     v_bmap+3,u
        leax    v_bmap,u
        ldd     #0
        ldy     #5              ; set bits 0..4
        os9     $13             ; F$AllBit
        lbcs    fail_u6
        ldd     #0
        ldy     #4              ; search for 4 free bits -> bit 5
        pshs    u
        leau    v_bmap+4,u
        os9     $12             ; F$SchBit
        puls    u
        lbcs    fail_u6
        cmpd    #5
        lbne    fail_u6
        ldd     #2
        ldy     #2              ; clear bits 2..3
        os9     $14             ; F$DelBit
        lbcs    fail_u6
        ldd     #0
        ldy     #2              ; search for 2 free bits -> bit 2
        pshs    u
        leau    v_bmap+4,u
        os9     $12             ; F$SchBit
        puls    u
        lbcs    fail_u6
        cmpd    #2
        lbne    fail_u6

        * F$Link / F$NMLink / F$UnLink on DataMod
        lda     #$40            ; OS9_MT_DATA
        leax    s_dmod,pcr
        pshs    u
        os9     $00             ; F$Link -> U=hdr, Y=payload
        lbcs    fail_u7_pop
        lda     ,y              ; payload[0] == 'P'
        cmpa    #'P'
        lbne    fail_u7_pop
        lda     8,y             ; payload[8] == $DE
        cmpa    #$DE
        lbne    fail_u7_pop
        os9     $02             ; F$UnLink (U = hdr)
        puls    u
        lbcs    fail_u7

        lda     #$40
        leax    s_dmod,pcr
        os9     $21             ; F$NMLink (non-mapping)
        lbcs    fail_u8
        lda     #$40
        leax    s_dmod,pcr
        os9     $1D             ; F$UnLoad (balance NMLink)
        lbcs    fail_u8

        * F$PErr(221)
        ldb     #221
        os9     $0F             ; F$PErr
        lbcs    fail_u9

        clrb
        os9     $06

fail_u1 ldb     #151
        os9     $06
fail_u2 ldb     #152
        os9     $06
fail_u3 ldb     #153
        os9     $06
fail_u4 ldb     #154
        os9     $06
fail_u5 ldb     #155
        os9     $06
fail_u6 ldb     #156
        os9     $06
fail_u7_pop
        puls    u
fail_u7 ldb     #157
        os9     $06
fail_u8 ldb     #158
        os9     $06
fail_u9 ldb     #159
        os9     $06

* ---- 'I': F$GBlkMp + F$GModDr + F$GPrDsc + F$CpyMem (real mdir/procs flow) --
do_inspect
        * Expand data area to $1200 so we have room for 2048 B F$GModDr buffer
        ldd     #$1200
        os9     $07             ; F$Mem
        lbcs    fail_i1

        * 1. F$GBlkMp into $0400
        ldx     #$0400
        os9     $19             ; F$GBlkMp -> D=$2000, Y=num_blocks
        lbcs    fail_i1
        cmpd    #$2000
        lbne    fail_i1
        cmpy    #0
        lbeq    fail_i1

        * 2. F$GModDr into $0800 (2048 bytes: $0800..$0FFF)
        ldx     #$0800
        pshs    u
        os9     $1A             ; F$GModDr -> Y=local end, U=sys_base
        lbcs    fail_i2_pop
        sty     $0010           ; save local end
        stu     $0012           ; save sys_base
        puls    u

        * Inspect first module dir entry via exact mdir.asm L0308 + F$CpyMem!
        ldx     #$0800
        cmpx    $0010           ; at least 1 entry?
        lbhs    fail_i2
        ldd     0,x             ; MD$MPDAT
        lbeq    fail_i2
        subd    $0012           ; MD$MPDAT - sys_base
        addd    #$0800          ; local DAT list address in our buffer
        ldx     4,x             ; MD$MPtr
        ldy     #9              ; read 9-byte module header
        pshs    u
        ldu     #$0200          ; dest buffer
        os9     $1B             ; F$CpyMem
        puls    u
        lbcs    fail_i3
        ldd     >$0200          ; must be $87CD!
        cmpd    #$87CD
        lbne    fail_i3

        * 3. F$GPrDsc on our own PID + F$CpyMem (exact procs.asm L02FA flow!)
        os9     $0C             ; F$ID -> A = our PID
        ldx     #$0400          ; 512-byte process descriptor buffer
        os9     $18             ; F$GPrDsc
        lbcs    fail_i4
        cmpa    >$0400          ; P$ID == our PID?
        lbne    fail_i4

        ldd     #$0440          ; D = &desc[P$DATImg]
        ldx     >$0411          ; X = desc[P$PModul]
        ldy     #9
        pshs    u
        ldu     #$0220          ; header dest
        os9     $1B             ; F$CpyMem
        lbcs    fail_i5_pop
        ldd     >$0220          ; $87CD?
        cmpd    #$87CD
        lbne    fail_i5_pop
        ldd     >$0224          ; M$Name offset
        leax    d,x             ; X = P$PModul + M$Name
        ldd     #$0440          ; D = &desc[P$DATImg]
        ldy     #16
        ldu     #$0240          ; name dest
        os9     $1B             ; F$CpyMem
        puls    u
        lbcs    fail_i6
        lda     >$0240          ; 'W' of "Worker6809"
        cmpa    #'W'
        lbne    fail_i6
        lda     >$0246          ; '6' of "Worker6809"
        cmpa    #'6'
        lbne    fail_i6

        clrb
        os9     $06

fail_i1 ldb     #161
        os9     $06
fail_i2_pop
        puls    u
fail_i2 ldb     #162
        os9     $06
fail_i3 ldb     #163
        os9     $06
fail_i4 ldb     #164
        os9     $06
fail_i5_pop
        puls    u
fail_i5 ldb     #165
        os9     $06
fail_i6 ldb     #166
        os9     $06

* ---- 'B': F$MapBlk ($4F) / F$ClrBlk ($50) -------------------------------
* Data is slot 0 (S is in it), this module slot 7.
do_blocks
        ldd     #$1200          ; room for the block map at $0400
        os9     $07             ; F$Mem
        lbcs    fail_b1

        * 1. 0 and 9 blocks are E$IBA (219)
        clrb
        os9     $4F
        lbcc    fail_b1
        cmpb    #219
        lbne    fail_b1
        ldb     #9
        os9     $4F
        lbcc    fail_b1
        cmpb    #219
        lbne    fail_b1

        * 2. our own data block, from P$DATImg, maps at the highest free slot
        os9     $0C             ; F$ID -> A
        ldx     #v_desc
        os9     $18             ; F$GPrDsc
        lbcs    fail_b2
        ldx     v_desc+$40,u    ; P$DATImg slot 0
        stx     v_tmp,u
        ldb     #1
        pshs    u
        os9     $4F             ; F$MapBlk
        tfr     u,y
        puls    u
        lbcs    fail_b2
        cmpy    #$C000
        lbne    fail_b2
        lda     #$A5
        sta     $C300           ; through the new mapping ...
        cmpa    $0300           ; ... is our own data
        lbne    fail_b2

        * 3. a block past the pool is E$IBA
        ldx     #$FFF0
        ldb     #1
        os9     $4F
        lbcc    fail_b3
        cmpb    #219
        lbne    fail_b3

        * 4. F$ClrBlk: not at a slot's start, or over the stack, is E$IBA;
        *    past the eighth slot too; 0 blocks is nothing, whatever U is
        pshs    u
        ldu     #$C001
        ldb     #1
        os9     $50
        puls    u
        lbcc    fail_b4
        cmpb    #219
        lbne    fail_b4
        pshs    u
        ldu     #$0000
        ldb     #1
        os9     $50
        puls    u
        lbcc    fail_b4
        cmpb    #219
        lbne    fail_b4
        pshs    u
        ldu     #$E000
        ldb     #2
        os9     $50
        puls    u
        lbcc    fail_b4
        cmpb    #219
        lbne    fail_b4
        pshs    u
        ldu     #$1234
        clrb
        os9     $50
        puls    u
        lbcs    fail_b4
        lda     $C300           ; still mapped
        cmpa    #$A5
        lbne    fail_b4

        * 5. a free block (F$GBlkMp) is held while mapped, and let go after
        ldx     #$0400
        os9     $19             ; F$GBlkMp -> Y = blocks
        lbcs    fail_b5
        ldx     #$0400
b_find  tst     ,x+
        beq     b_found
        leay    -1,y
        lbeq    fail_b5
        bra     b_find
b_found leax    -$0401,x        ; X = its number
        stx     v_tmp+2,u
        ldb     #1
        pshs    u
        os9     $4F
        tfr     u,y
        puls    u
        lbcs    fail_b5
        cmpy    #$A000
        lbne    fail_b5
        ldx     #$0400
        os9     $19
        ldx     v_tmp+2,u
        tst     $0400,x
        lbeq    fail_b5         ; it is not free while mapped
        pshs    u
        ldu     #$A000
        ldb     #1
        os9     $50             ; F$ClrBlk
        puls    u
        lbcs    fail_b5
        ldx     #$0400
        os9     $19
        ldx     v_tmp+2,u
        tst     $0400,x
        lbne    fail_b5         ; free again

        * 6. slots 1-5 are free and 6 is not: 6 blocks do not fit, 5 go at $2000.
        *    No room is E$MemFul, as in NitrOS-9, even for blocks past the pool
        ldx     #$FFF0
        ldb     #6
        os9     $4F
        lbcc    fail_b6
        cmpb    #207            ; E$MemFul
        lbne    fail_b6
        ldx     #0
        ldb     #5
        pshs    u
        os9     $4F
        tfr     u,y
        puls    u
        lbcs    fail_b6
        cmpy    #$2000
        lbne    fail_b6
        pshs    u
        ldu     #$2000
        ldb     #5
        os9     $50
        puls    u
        lbcs    fail_b6

        * 7. emptied, slot 6 takes the next F$MapBlk; F$Exit lets it go
        pshs    u
        ldu     #$C000
        ldb     #1
        os9     $50
        puls    u
        lbcs    fail_b7
        ldx     v_tmp,u
        ldb     #1
        pshs    u
        os9     $4F
        tfr     u,y
        puls    u
        lbcs    fail_b7
        cmpy    #$C000
        lbne    fail_b7
        lda     $C300
        cmpa    #$A5
        lbne    fail_b7

        * 8. a data block above the stack's may be emptied. As in NitrOS-9
        *    it stays ours, and maps back by number, as Thexder does
        ldd     #$2400          ; data in slots 0-1
        os9     $07
        lbcs    fail_b8
        lda     #$5A
        sta     $2100
        os9     $0C             ; F$ID
        ldx     #v_desc
        os9     $18             ; F$GPrDsc
        lbcs    fail_b8
        ldx     v_desc+$42,u    ; P$DATImg slot 1
        stx     v_tmp+4,u
        pshs    u
        ldu     #$2000
        ldb     #1
        os9     $50             ; F$ClrBlk
        puls    u
        lbcs    fail_b8
        ldx     #$0400
        os9     $19             ; F$GBlkMp
        ldx     v_tmp+4,u
        tst     $0400,x
        lbeq    fail_b8         ; it is still in use
        ldx     v_tmp+4,u
        ldb     #1
        pshs    u
        os9     $4F             ; F$MapBlk, at slot 5 now
        tfr     u,y
        puls    u
        lbcs    fail_b8
        cmpy    #$A000
        lbne    fail_b8
        lda     $A100
        cmpa    #$5A
        lbne    fail_b8

        clrb
        os9     $06

fail_b8 ldb     #188
        os9     $06
fail_b1 ldb     #181
        os9     $06
fail_b2 ldb     #182
        os9     $06
fail_b3 ldb     #183
        os9     $06
fail_b4 ldb     #184
        os9     $06
fail_b5 ldb     #185
        os9     $06
fail_b6 ldb     #186
        os9     $06
fail_b7 ldb     #187
        os9     $06

* ---- 'X': F$CRC, F$SSWI (SWI3+RTI), F$SPrior, F$CRCMod, F$VModul ------
do_extra
        * 1. F$CRC over own module at $E000 (length = [$E002]) -> $80 $0F $E3
        lda     #$FF
        sta     v_crc,u
        sta     v_crc+1,u
        sta     v_crc+2,u
        ldx     #$E000
        ldy     >$E002          ; M$Size of Worker6809
        pshs    u
        leau    v_crc,u
        os9     $17             ; F$CRC
        puls    u
        lbcs    fail_x1
        lda     v_crc,u
        cmpa    #$80
        lbne    fail_x1
        ldd     v_crc+1,u
        cmpd    #$0FE3
        lbne    fail_x1

        * 2. F$SSWI (A=3 -> SWI3 vector) + SWI3 + RTI
        lda     #3
        leax    swi3_hdl,pcr
        os9     $0E             ; F$SSWI
        lbcs    fail_x2
        clr     v_hit,u
        swi3
        lda     v_hit,u
        cmpa    #$55
        lbne    fail_x2

        * 3. F$SPrior on self
        os9     $0C             ; F$ID -> A = our PID
        ldb     #200
        os9     $0D             ; F$SPrior
        lbcs    fail_x3
        ldx     #v_desc         ; verify priority in F$GPrDsc
        os9     $18             ; F$GPrDsc
        lbcs    fail_x3
        lda     v_desc+$0A,u    ; P$Prior
        cmpa    #200
        lbne    fail_x3

        * 4. F$CRCMod report(0)->1, off(1)->0, on(2)->1
        clra
        os9     $55             ; F$CRCMod
        lbcs    fail_x4
        cmpa    #1
        lbne    fail_x4
        lda     #1
        os9     $55
        lbcs    fail_x4
        tsta
        lbne    fail_x4
        lda     #2
        os9     $55
        lbcs    fail_x4
        cmpa    #1
        lbne    fail_x4

        * 5. F$VModul: copy DataMod into our data RAM ($0200), bump name to
        *    "DynMod" (same length 7 -> "DynMod1"), patch parity+CRC via F$CRC,
        *    validate with F$VModul (D=0, X=$0200), then F$UnLoad!
        lda     #$40
        leax    s_dmod,pcr
        pshs    u
        os9     $00             ; F$Link DataMod -> U=hdr
        lbcs    fail_x5_pop
        tfr     u,x             ; X = DataMod header
        ldy     2,x             ; Y = M$Size
        puls    u
        pshs    x,y
        ldy     2,s             ; size
        leau    $0200,u         ; dest = $0200
copy_dm lda     ,x+
        sta     ,u+
        leay    -1,y
        bne     copy_dm
        puls    x,y
        ldu     #$0000
        * Unlink original DataMod (X = hdr)
        pshs    u
        tfr     x,u
        os9     $02             ; F$UnLink
        puls    u
        * Rename "DataMod" at $0200+M$Name to "DynMod1" (keep bit 7 on last byte)
        ldx     >$0204          ; M$Name
        leax    $0200,x
        lda     #'D'
        sta     0,x
        lda     #'y'
        sta     1,x
        lda     #'n'
        sta     2,x
        lda     #'M'
        sta     3,x
        lda     #'o'
        sta     4,x
        lda     #'d'
        sta     5,x
        lda     #'1'|$80
        sta     6,x
        * Recompute 3-byte CRC via F$CRC over (M$Size - 3) bytes and store ~acc
        lda     #$FF
        sta     v_crc,u
        sta     v_crc+1,u
        sta     v_crc+2,u
        ldx     #$0200
        ldd     >$0202          ; M$Size
        subd    #3
        tfr     d,y
        pshs    u
        leau    v_crc,u
        os9     $17             ; F$CRC
        puls    u
        ldx     #$0200
        ldd     >$0202
        subd    #3
        leax    d,x             ; point to trailing 3 CRC bytes
        lda     v_crc,u
        coma
        sta     0,x
        lda     v_crc+1,u
        coma
        sta     1,x
        lda     v_crc+2,u
        coma
        sta     2,x
        * Register via F$VModul (D = 0 -> caller DAT, X = $0200)
        clra
        clrb
        ldx     #$0200
        pshs    u
        os9     $2E             ; F$VModul
        puls    u
        lbcs    fail_x5
        * Link to DynMod1 via F$NMLink then F$UnLoad
        lda     #$40
        leax    s_dynm,pcr
        os9     $21             ; F$NMLink
        lbcs    fail_x6
        lda     #$40
        leax    s_dynm,pcr
        os9     $1D             ; F$UnLoad
        lbcs    fail_x6

        clrb
        os9     $06

swi3_hdl
        lda     #$55
        sta     v_hit,u
        rti

fail_x1 ldb     #171
        os9     $06
fail_x2 ldb     #172
        os9     $06
fail_x3 ldb     #173
        os9     $06
fail_x4 ldb     #174
        os9     $06
fail_x5_pop
        puls    u
fail_x5 ldb     #175
        os9     $06
fail_x6 ldb     #176
        os9     $06

s_dynm  fcs     /DynMod1/

s_w6309 fcs     /Worker6309/
s_parg  fcc     "P"
s_dmod  fcs     /DataMod/
s_time  fcb     126,12,10,17,30,45
s_path  fcc     "/d0/Foo.Txt "
s_cmp1  fcc     "foo.txt"
s_cmp2  fcs     /FOO.TXT/

        emod
eom     equ     *
