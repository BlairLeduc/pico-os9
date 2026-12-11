* mod_mouse.asm — M8 host test module for SS.Mouse / SS.MsSig / SS.GIP / SS.Relea.
*
* Protocol:
*   1. Installs signal intercept (F$Icpt) storing received signal in `got_sig`.
*   2. Calls SS.GIP (Res=1, Actv=1) and SS.Mouse SetStat (auto_follow=1).
*   3. Arms SS.MsSig (sig = 42) on path 0 (/term).
*   4. Prints "READY\r" on path 1 so the host harness injects Alt+Arrows + Alt+Enter.
*   5. Calls F$Sleep (X=0) waiting for mouse button signal 42.
*   6. Calls SS.Mouse GetStat into 32-byte buffer `pkt`, verifies:
*        Pt.Valid ($00) == 1
*        Pt.Actv  ($01) == 1
*        Pt.CBSA  ($08) == 1
*        Pt.CCtA  ($0A) >= 1
*        Pt.Res   ($17) == 1
*        Pt.AcX   ($18) != 0
*        Pt.AcY   ($1A) != 0
*   7. Arms SS.MsSig again and releases it via SS.Relea ($05).
*   8. Prints "MOUSE_OK\r" and exits with status 0.

F$Exit   equ    $06
F$Sleep  equ    $0A
F$Icpt   equ    $09
I$Write  equ    $8A
I$GetStt equ    $8D
I$SetStt equ    $8E

SS.Relea equ    $1B
SS.Mouse equ    $89
SS.MsSig equ    $8A
SS.GIP   equ    $94

         mod    eom,name,$11,$81,start,512
name     fcs    "mod_mouse"
         fcb    1

got_sig  equ    0               ; 1 byte at U+0
pkt      equ    16              ; 32 bytes at U+16..U+47

msg_rdy  fcc    "READY"
         fcb    $0D
len_rdy  equ    *-msg_rdy

msg_ok   fcc    "MOUSE_OK"
         fcb    $0D
len_ok   equ    *-msg_ok

icpt     stb    got_sig,u
         rti

start    clr    got_sig,u
         leax   icpt,pcr
         swi2
         fcb    F$Icpt
         lbcs   fail1

         * SS.GIP: X = (Res=1 << 8) | (Actv=1), Y = $FFFF
         lda    #0
         ldb    #SS.GIP
         ldx    #$0101
         ldy    #$FFFF
         swi2
         fcb    I$SetStt
         lbcs   fail2

         * SS.Mouse SetStat: X = $FF78 (keep sample, timeout=120), Y = $0001 (auto-follow)
         lda    #0
         ldb    #SS.Mouse
         ldx    #$FF78
         ldy    #$0001
         swi2
         fcb    I$SetStt
         lbcs   fail3

         * Arm SS.MsSig with signal 42
         lda    #0
         ldb    #SS.MsSig
         ldx    #42
         swi2
         fcb    I$SetStt
         lbcs   fail4

         * Tell harness we are ready for Alt+Arrows + Alt+Enter
         lda    #1
         leax   msg_rdy,pcr
         ldy    #len_rdy
         swi2
         fcb    I$Write
         lbcs   fail5

         * Wait indefinitely for signal 42
         ldx    #0
         swi2
         fcb    F$Sleep
         lda    got_sig,u
         cmpa   #42
         lbne   fail6

         * Read 32-byte Pt.* mouse packet
         lda    #0
         ldb    #SS.Mouse
         leax   pkt,u
         swi2
         fcb    I$GetStt
         lbcs   fail7

         lda    pkt+0,u         ; Pt.Valid == 1
         cmpa   #1
         lbne   fail8
         lda    pkt+1,u         ; Pt.Actv == 1
         cmpa   #1
         lbne   fail9
         lda    pkt+8,u         ; Pt.CBSA == 1
         cmpa   #1
         lbne   fail10
         lda    pkt+10,u        ; Pt.CCtA >= 1
         beq    fail11
         lda    pkt+23,u        ; Pt.Res == 1
         cmpa   #1
         lbne   fail12
         ldd    pkt+24,u        ; Pt.AcX != 0
         beq    fail13
         ldd    pkt+26,u        ; Pt.AcY != 0
         beq    fail14

         * Arm SS.MsSig again and cancel with SS.Relea
         lda    #0
         ldb    #SS.MsSig
         ldx    #43
         swi2
         fcb    I$SetStt
         lbcs   fail15

         lda    #0
         ldb    #SS.Relea
         swi2
         fcb    I$SetStt
         lbcs   fail16

         lda    #1
         leax   msg_ok,pcr
         ldy    #len_ok
         swi2
         fcb    I$Write

         clrb
         swi2
         fcb    F$Exit

fail1    ldb    #1
         bra    die
fail2    ldb    #2
         bra    die
fail3    ldb    #3
         bra    die
fail4    ldb    #4
         bra    die
fail5    ldb    #5
         bra    die
fail6    ldb    #6
         bra    die
fail7    ldb    #7
         bra    die
fail8    ldb    #8
         bra    die
fail9    ldb    #9
         bra    die
fail10   ldb    #10
         bra    die
fail11   ldb    #11
         bra    die
fail12   ldb    #12
         bra    die
fail13   ldb    #13
         bra    die
fail14   ldb    #14
         bra    die
fail15   ldb    #15
         bra    die
fail16   ldb    #16
die      swi2
         fcb    F$Exit

         emod
eom      equ    *
