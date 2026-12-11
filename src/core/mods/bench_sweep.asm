; bench_sweep.asm — 28 KB working-set (>16 KB XIP cache) 6809/6309 benchmark (M9).
; Assembled with: lwasm --6809 --format=raw -o bench_sweep.bin bench_sweep.asm
; Loaded at $0000; 4 x 8 KB DAT slots mapped ($0000..$7FFF = 32 KB); stack $0F00.
; Sweeps $1000..$7FFF (28 KB = 1.75x RP2350 16 KB XIP cache) with 16-bit RMW
; across 8 passes (114,688 word ops = ~2.6M cycles) to force real QSPI PSRAM
; cache refills vs SRAM, leaving deterministic 16-bit checksum in D/Y, then SWI2 $06.

        org     $0000
start:
        lds     #$0F00
        ldx     #$1000          ; seed 28 KB arena ($1000..$7FFF)
        ldd     #$A53C
seedlp:
        std     ,x++
        addd    #$0103
        cmpx    #$8000
        blo     seedlp

        ldy     #$2468          ; running 16-bit checksum
        ldu     #8              ; 8 full passes over 28 KB
outer:
        ldx     #$1000
inner:
        ldd     ,x
        addd    #$1357
        eora    #$5A
        eorb    #$A5
        std     ,x++
        leay    b,y
        cmpx    #$8000
        blo     inner
        leau    -1,u
        cmpu    #0
        bne     outer

        tfr     y,d
        swi2
        fcb     $06             ; F$Exit
