; bench_tight.asm — Cache-resident 6809/6309 ALU + indexed loop benchmark (M9).
; Assembled with: lwasm --6809 --format=raw -o bench_tight.bin bench_tight.asm
; Loaded at $0000; scratchpad at $0100..$01FF (256 B); stack at $1F00.
; Runs 256 outer x 256 inner = 65,536 byte-transform iterations (~1.9M cycles),
; leaving a deterministic 16-bit checksum in Y, then traps via SWI2 $06 (F$Exit).

        org     $0000
start:
        lds     #$1F00
        ldx     #$0100          ; initialize 256-byte scratchpad
        clra
initlp:
        sta     ,x+
        inca
        bne     initlp

        ldy     #$1357          ; running 16-bit checksum
        ldu     #256            ; 256 outer passes
outer:
        ldx     #$0100
        ldb     #0              ; 256 inner steps (0 wraps to 0 after 256)
inner:
        lda     ,x
        adda    #17
        eora    #$5A
        lsla
        adca    #0
        sta     ,x+
        leay    a,y
        decb
        bne     inner
        leau    -1,u
        cmpu    #0
        bne     outer

        tfr     y,d             ; checksum in D (and Y)
        swi2
        fcb     $06             ; F$Exit
