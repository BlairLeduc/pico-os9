* pcalc.asm — PicoCalc resident OS-9 Level 2 `pcalc` utility (M8).
*
* Usage:
*   pcalc                     show display mode, bar, mouse, backlight, battery, RAM
*   pcalc mode 40|53|64|80    switch active window native text mode
*   pcalc bar on|off          toggle 10 px PicoCalc status bar
*   pcalc mouse on|off        toggle keyboard-driven SS.Mouse pointer mode
*   pcalc bkl <16..240>       set LCD backlight brightness
*   pcalc kbkl <0..240>       set keyboard backlight brightness
*   pcalc cpu 6809|6309       set default CPU mode
*   pcalc clock 150|300       set next-boot RP2350 clock MHz
*   pcalc save                write current settings to /os9/os9.ini
*   pcalc bench               run deterministic VM/PSRAM/LCD benchmark
*
* Assembled with: lwasm --format=os9 -o pcalc.os9 src/core/mods/pcalc.asm

SS.PCalc equ    $C0
I$WritLn equ    $8C
I$GetStt equ    $8D
F$Exit   equ    $06

         mod    eom,name,$11,$81,start,1536
name     fcs    "pcalc"
         fcb    1               ; edition 1

prefix   fcc    "pcalc "
pfxlen   equ    *-prefix

start    leay   ,u              ; Y = cmdbuf (U+$0000)
         pshs   x,d             ; save param ptr & len
         leax   prefix,pcr
         ldb    #pfxlen
cp_pfx   lda    ,x+
         sta    ,y+
         decb
         bne    cp_pfx

         puls   d,x             ; D = param len, X = param ptr
         cmpd   #150
         bls    len_ok
         ldd    #150
len_ok   tsta
         bne    cp_arg
         tstb
         beq    term_cmd
cp_arg   lda    ,x+
         cmpa   #$0D
         beq    term_cmd
         sta    ,y+
         subd   #1
         bne    cp_arg
term_cmd lda    #$0D
         sta    ,y

         leax   ,u              ; X = cmdbuf
         leau   160,u           ; U = outbuf (512 bytes)
         ldy    #512            ; Y = outbuf cap
         lda    #1              ; stdout path
         ldb    #SS.PCalc
         swi2
         fcb    I$GetStt
         pshs   cc,b            ; save Carry & err code

* Write each CR-terminated line via I$WritLn so SCF adds LF per PD.ALF
* while redirected files remain pure OS-9 CR-terminated lines.
wr_loop  cmpy   #0
         beq    wr_done
         pshs   y               ; save remaining bytes
         leax   ,u              ; X = line start
         lda    #1
         swi2
         fcb    I$WritLn
         bcs    wr_abort
         cmpy   #0
         beq    wr_abort
         tfr    y,d
         leau   d,u             ; advance U by bytes written
         puls   d               ; D = previous remaining
         pshs   y
         subd   ,s++            ; D = remaining - written
         bls    wr_done
         tfr    d,y
         bra    wr_loop
wr_abort leas   2,s
wr_done  puls   cc,b
         bcc    exit_ok
         swi2
         fcb    F$Exit
exit_ok  clrb
         swi2
         fcb    F$Exit

         emod
eom      equ    *
