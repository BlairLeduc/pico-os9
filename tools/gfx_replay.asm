* gfx_replay.asm — run on real NitrOS-9 by tools/record-gfx.py: replay the
* records of /d1/in on windows, and log what each did to /d1/out.
*
* A record is op, length (2), payload:
*   1 write payload                    logs W, error
*   2 I$GetStt: code, X (2), Y (2)     logs S, error, D, X, Y
*   3 mouse: X (2), Y (2), buttons A and B, moved; logs nothing
*   4 dump: byte count (2)             logs D, error, then the screen's bytes
*   5 open: slot, path                 logs O, error
*   6 close: slot                      logs O, error
*   7 use the window in slot           logs nothing
*   8 note where this window's screen starts, for op 4; logs nothing
*   9 I$SetStt: code, X (2), Y (2)     logs S, error, D, X, Y
*  10 fill: group, buffer, bytes       logs F, error: SS.MpGPB, copy, unmap
*  11 SS.ScInf                         logs S, error, A and 0, X, Y; then U, 0, U
*  12 poke: offset (2), bytes          logs P, error: into the screen's memory
*  13 VDG screen, by SS.AlfaS          logs V, error, A and 0, the cursor's offset;
*                                      then the screen's 512 bytes, if no error
*  14 VDG graphics, by SS.DStat        logs G, error, A and 0, the graphics cursor's
*                                      X and Y; then the screen's 6144 bytes
*  15 SS.AAGBf                         logs A, error, Y: the buffer's number
* Op 11's X is from where op 8 noted the screen starts, as that depends on what
* else is in the block, and so is op 12's offset. B is the block, likewise.
* Each log entry is 8 bytes.
I$Create equ    $83
I$Open  equ     $84
I$Read  equ     $89
I$Write equ     $8A
I$GetStt equ    $8D
I$SetStt equ    $8E
I$Close equ     $8F
F$Sleep equ     $0A
F$Exit  equ     $06
F$MapBlk equ    $4F
F$ClrBlk equ    $50
SS.ScInf equ    $8F
SS.AlfaS equ    $1C
SS.DStat equ    $12
SS.AAGBf equ    $80
SS.MpGPB equ    $84
G.Mouse equ     $103C       VTIO's mouse packet, in system block 0 (cocovtio.d)
Pt.CBSA equ     8
Pt.AcX  equ     24
G.MseMv equ     $1067

        org     0
inp     rmb     1
outp    rmb     1
cur     rmb     1
slots   rmb     8
op      rmb     1
len     rmb     2
nblk    rmb     1
mapu    rmb     2
orgn    rmb     2
infu    rmb     2
log     rmb     8
buf     rmb     2600
stk     rmb     250
size    equ     .

        mod     eom,name,$11,$81,start,size
name    fcs     /gfx_replay/
inf     fcc     "/d1/in"
        fcb     $0D
ouf     fcc     "/d1/out"
        fcb     $0D

start   clra
        clrb
        std     orgn
        leax    inf,pcr
        lda     #1
        os9     I$Open
        lbcs    die
        sta     inp
        leax    ouf,pcr
        lda     #2
        ldb     #$1B
        os9     I$Create
        lbcs    die
        sta     outp

loop    lda     inp
        leax    op,u
        ldy     #3
        os9     I$Read
        bcs     done
        ldy     len
        beq     nopay
        lda     inp
        leax    buf,u
        os9     I$Read
nopay   lda     op
        cmpa    #1
        lbeq    dowr
        cmpa    #2
        lbeq    dogs
        cmpa    #3
        lbeq    domous
        cmpa    #4
        lbeq    dodump
        cmpa    #5
        lbeq    doopen
        cmpa    #6
        lbeq    doclos
        cmpa    #7
        lbeq    dosel
        cmpa    #8
        lbeq    doorg
        cmpa    #9
        beq     doss
        cmpa    #10
        lbeq    dofill
        cmpa    #11
        lbeq    doinfo
        cmpa    #12
        lbeq    dopoke
        cmpa    #13
        lbeq    dovdg
        cmpa    #14
        lbeq    dogfx
        cmpa    #15
        lbeq    doagb
done    lda     outp
        os9     I$Close
        clrb
        stb     >$FF5F          tells XRoar to stop (record-gfx.py)
die     os9     F$Exit

* Carry and B from the last call into the log, then A as its kind.
seterr  bcs     se1
        clrb
se1     stb     log+1,u
        rts
wlog    sta     log,u
        lda     outp
        leax    log,u
        ldy     #8
        os9     I$Write
        rts

dowr    lda     cur
        ldy     len
        leax    buf,u
        os9     I$Write
        bsr     seterr
        lda     #'W
        bsr     wlog
        lbra    loop

dogs    bsr     stargs
        os9     I$GetStt
        bra     stlog
doss    bsr     stargs
        os9     I$SetStt
stlog   puls    u
        pshs    cc,d
        std     log+2
        stx     log+4
        sty     log+6
        puls    cc,d
        bsr     seterr
        lda     #'S
        bsr     wlog
        lbra    loop

* A status call's registers, and U kept under them.
stargs  puls    x
        pshs    u
        pshs    x
        ldy     buf+3
        ldx     buf+1
        lda     cur
        ldb     buf
        rts

doopen  lda     buf
        pshs    a
        leax    buf+1,u
        lda     #3
        os9     I$Open
        pshs    cc
        sta     cur
        puls    cc
        bsr     seterr
        puls    b
        leax    slots,u
        lda     cur
        sta     b,x
opl     lda     #'O
        bsr     wlog
        lbra    loop

doclos  ldb     buf
        leax    slots,u
        lda     b,x
        os9     I$Close
        lbsr    seterr
        bra     opl

dosel   ldb     buf
        leax    slots,u
        lda     b,x
        sta     cur
        lbra    loop

* As VTIO would have left its packet, then time for CoWin to act on it.
domous  ldb     #1
        ldx     #0
        pshs    u
        os9     F$MapBlk
        tfr     u,y
        puls    u
        lbcs    die
        pshs    cc
        orcc    #$50
        ldd     buf+4
        std     G.Mouse+Pt.CBSA,y
        ldd     buf
        std     G.Mouse+Pt.AcX,y
        ldd     buf+2
        std     G.Mouse+Pt.AcX+2,y
        lda     buf+6
        sta     G.MseMv,y
        puls    cc
        pshs    u
        tfr     y,u
        ldb     #1
        os9     F$ClrBlk
        puls    u
        ldx     #10
        os9     F$Sleep
        lbra    loop

doorg   lda     cur
        ldb     #SS.ScInf
        pshs    u
        os9     I$GetStt
        puls    u
        stx     orgn
        lbra    loop

dodump  lda     cur
        ldb     #SS.ScInf
        pshs    u
        os9     I$GetStt
        puls    u
        bcs     dmperr
        sta     nblk
        pshs    a
        clra
        tfr     d,x
        puls    b
        pshs    u
        os9     F$MapBlk
        tfr     u,y
        puls    u
        bcs     dmperr
        sty     mapu
        ldx     #10             for the cursors to be back on the screen
        os9     F$Sleep
        clrb
        stb     log+1
        lda     #'D
        lbsr    wlog
        ldd     mapu
        addd    orgn
        tfr     d,x
        ldy     buf
        lda     outp
        os9     I$Write
        ldb     nblk
        pshs    u
        ldu     mapu
        os9     F$ClrBlk
        puls    u
        lbra    loop
dmperr  stb     log+1
        lda     #'D
        lbsr    wlog
        lbra    loop

* Map the buffer in, copy the bytes into it, and map it out again.
dofill  lda     cur
        ldb     #SS.MpGPB
        ldx     buf
        ldy     #1
        pshs    u
        os9     I$SetStt
        puls    u
        bcs     filerr
        leay    buf+2,u
        ldd     len
        subd    #2
        beq     fill2
fill1   pshs    d
        lda     ,y+
        sta     ,x+
        puls    d
        subd    #1
        bne     fill1
fill2   lda     cur
        ldb     #SS.MpGPB
        ldx     buf
        ldy     #0
        pshs    u
        os9     I$SetStt
        puls    u
filerr  lbsr    seterr
        lda     #'F
        lbsr    wlog
        lbra    loop

* SS.ScInf gives back U too, so U is kept under the call and swapped for it.
doinfo  lda     cur
        ldb     #SS.ScInf
        pshs    u
        os9     I$GetStt
        pshs    cc,b
        exg     u,y             Y is the caller's U, U the caller's Y
        pshs    u
        ldu     4,s
        sty     infu,u
        puls    y
        puls    cc,b
        leas    2,s
        pshs    cc,b
        sta     log+2,u
        clr     log+3,u
        sty     log+6,u
        tfr     x,d
        subd    orgn,u
        std     log+4,u
        puls    cc,b
        lbsr    seterr
        lda     #'S
        lbsr    wlog
        clr     log+1,u
        ldd     infu,u
        std     log+2,u
        lda     #'U
        lbsr    wlog
        lbra    loop

* Map the screen in, copy the bytes to it, and map it out again.
dopoke  lda     cur
        ldb     #SS.ScInf
        pshs    u
        os9     I$GetStt
        puls    u
        bcs     pokerr
        sta     nblk,u
        pshs    a
        clra
        tfr     d,x
        puls    b
        pshs    u
        os9     F$MapBlk
        tfr     u,y
        puls    u
        bcs     pokerr
        sty     mapu,u
        tfr     y,d
        addd    orgn,u
        addd    buf,u
        tfr     d,x
        leay    buf+2,u
        ldd     len,u
        subd    #2
poke1   pshs    d
        lda     ,y+
        sta     ,x+
        puls    d
        subd    #1
        bne     poke1
        ldb     nblk,u
        pshs    u
        ldu     mapu,u
        os9     F$ClrBlk
        puls    u
pokerr  lbsr    seterr
        lda     #'P
        lbsr    wlog
        lbra    loop

* CoVDG maps the screen in itself, and finds it there the next time.
dovdg   lda     cur
        ldb     #SS.AlfaS
        pshs    u
        os9     I$GetStt
        puls    u
        bcs     vdgerr
        sta     log+2,u
        clr     log+3,u
        stx     mapu,u
        tfr     y,d
        subd    mapu,u
        std     log+4,u
        clr     log+1,u
        lda     #'V
        lbsr    wlog
        ldx     mapu,u
        ldy     #512
        lda     outp
        os9     I$Write
        lbra    loop
vdgerr  stb     log+1,u
        lda     #'V
        lbsr    wlog
        lbra    loop

* CoVDG maps a graphics screen in each time it is asked, so it is let go of here:
* there may be three of them.
dogfx   lda     cur
        ldb     #SS.DStat
        pshs    u
        os9     I$GetStt
        puls    u
        bcs     gfxerr
        sta     log+2,u
        clr     log+3,u
        stx     mapu,u
        sty     log+4,u
        clr     log+1,u
        lda     #'G
        lbsr    wlog
        ldx     mapu,u
        ldy     #6144
        lda     outp
        os9     I$Write
        lbsr    letgo
        lbra    loop
gfxerr  stb     log+1,u
        lda     #'G
        lbsr    wlog
        lbra    loop

doagb   lda     cur
        ldb     #SS.AAGBf
        pshs    u
        os9     I$SetStt
        puls    u
        stx     mapu,u
        sty     log+2,u
        lbsr    seterr
        tst     log+1,u
        bne     agberr
        bsr     letgo
agberr  lda     #'A
        lbsr    wlog
        lbra    loop

letgo   ldb     #1
        pshs    u
        ldu     mapu,u
        os9     F$ClrBlk
        puls    u,pc

        emod
eom     equ     *
        end
