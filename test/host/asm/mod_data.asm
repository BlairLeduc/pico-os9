* mod_data.asm — Reentrant OS-9 Data module for M2 F$Link / F$NMLink tests.
*
* Built with: lwasm --6809 --format=os9
*
        mod     eom,name,$40,$81,payload,$0000
name    fcs     /DataMod/
payload fcc     "PICO-OS9"
        fcb     $DE,$AD,$BE,$EF
        emod
eom     equ     *
