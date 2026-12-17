* mod_joy.asm — test_os9_joy's program that reads the joystick (design.md §7 M10).
*
* Prints "READY\r", then for each byte read from path 0 (the harness sets the
* stick and types a key) calls SS.Joy with X = 0, 1, 2, 3 and $FF, and prints
* A, X and Y of each as two hex digits apiece:
*   "aaxxyy aaxxyy aaxxyy aaxxyy aaxxyy\r"
* A 'q' ends it with status 0. An X or Y over 255 ends it with status 2, and an
* error with the error's code.

F$Exit   equ    $06
I$Read   equ    $89
I$Write  equ    $8A
I$GetStt equ    $8D

SS.Joy   equ    $13

         mod    eom,name,$11,$81,start,256
name     fcs    "mod_joy"
         fcb    1

key      equ    0               ; the byte read
idx      equ    1               ; which selector
ptr      equ    2               ; where the line goes on
ja       equ    4               ; SS.Joy's A, X and Y
jx       equ    5
jy       equ    7
out      equ    9               ; the line, 5 x 7 bytes
outlen   equ    5*7

sels     fcb    0,1,2,3,$FF

msg_rdy  fcc    "READY"
         fcb    $0D
len_rdy  equ    *-msg_rdy

hexd     fcc    "0123456789ABCDEF"

start    lda    #1
         leax   msg_rdy,pcr
         ldy    #len_rdy
         swi2
         fcb    I$Write
         bcs    die

loop     clra
         leax   key,u
         ldy    #1
         swi2
         fcb    I$Read
         bcs    die
         lda    key,u
         cmpa   #'q
         beq    done

         leax   out,u
         stx    ptr,u
         clr    idx,u
each     leax   sels,pcr
         ldb    idx,u
         ldb    b,x
         clra
         tfr    d,x             ; X = the selector
         clra                   ; path 0
         ldb    #SS.Joy
         swi2
         fcb    I$GetStt
         bcs    die
         sta    ja,u
         stx    jx,u
         sty    jy,u
         lda    jx,u
         ora    jy,u
         bne    bad
         ldx    ptr,u
         lda    ja,u
         bsr    hex2
         lda    jx+1,u
         bsr    hex2
         lda    jy+1,u
         bsr    hex2
         lda    #$20
         sta    ,x+
         stx    ptr,u
         inc    idx,u
         lda    idx,u
         cmpa   #5
         blo    each
         lda    #$0D            ; the last space ends the line
         sta    -1,x
         lda    #1
         leax   out,u
         ldy    #outlen
         swi2
         fcb    I$Write
         bcs    die
         bra    loop

bad      ldb    #2
         bra    die
done     clrb
die      swi2
         fcb    F$Exit

* A as two hex digits at X, which moves on past them.
hex2     pshs   a
         lsra
         lsra
         lsra
         lsra
         leay   hexd,pcr
         ldb    a,y
         stb    ,x+
         puls   a
         anda   #$0F
         ldb    a,y
         stb    ,x+
         rts

         emod
eom      equ    *
