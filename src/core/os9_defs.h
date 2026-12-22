/* os9_defs.h — NitrOS-9 Level 2 ABI constants (verified from nitros9 defs/os9.d).
 *
 * Pure C11 definitions; zero Pico SDK dependencies (AGENTS.md).
 */
#ifndef PICO_OS9_DEFS_H
#define PICO_OS9_DEFS_H

#include <stdint.h>

/* ---- System Service Request Codes (F$*, defs/os9.d lines 151-282) ----- */

#define OS9_F_LINK      0x00u   /* Link to Module                          */
#define OS9_F_LOAD      0x01u   /* Load Module from File                   */
#define OS9_F_UNLINK    0x02u   /* Unlink Module                           */
#define OS9_F_FORK      0x03u   /* Start New Process                       */
#define OS9_F_WAIT      0x04u   /* Wait for Child Process to Die           */
#define OS9_F_CHAIN     0x05u   /* Chain Process to New Module             */
#define OS9_F_EXIT      0x06u   /* Terminate Process                       */
#define OS9_F_MEM       0x07u   /* Set Memory Size                         */
#define OS9_F_SEND      0x08u   /* Send Signal to Process                  */
#define OS9_F_ICPT      0x09u   /* Set Signal Intercept                    */
#define OS9_F_SLEEP     0x0Au   /* Suspend Process                         */
#define OS9_F_SSPD      0x0Bu   /* Suspend Process                         */
#define OS9_F_ID        0x0Cu   /* Return Process ID                       */
#define OS9_F_SPRIOR    0x0Du   /* Set Process Priority                    */
#define OS9_F_SSWI      0x0Eu   /* Set Software Interrupt                  */
#define OS9_F_PERR      0x0Fu   /* Print Error                             */
#define OS9_F_PRSNAM    0x10u   /* Parse Pathlist Name                     */
#define OS9_F_CMPNAM    0x11u   /* Compare Two Names                       */
#define OS9_F_SCHBIT    0x12u   /* Search Bit Map                          */
#define OS9_F_ALLBIT    0x13u   /* Allocate in Bit Map                     */
#define OS9_F_DELBIT    0x14u   /* Deallocate in Bit Map                   */
#define OS9_F_TIME      0x15u   /* Get Current Time                        */
#define OS9_F_STIME     0x16u   /* Set Current Time                        */
#define OS9_F_CRC       0x17u   /* Generate CRC                            */

/* Level 2 user calls */
#define OS9_F_GPRDSC    0x18u   /* Get Process Descriptor copy             */
#define OS9_F_GBLKMP    0x19u   /* Get System Block Map copy               */
#define OS9_F_GMODDR    0x1Au   /* Get Module Directory copy               */
#define OS9_F_CPYMEM    0x1Bu   /* Copy External Memory                    */
#define OS9_F_SUSER     0x1Cu   /* Set User ID number                      */
#define OS9_F_UNLOAD    0x1Du   /* Unlink Module by name                   */
#define OS9_F_ALARM     0x1Eu   /* Alarm Call                              */
#define OS9_F_NMLINK    0x21u   /* Non-Mapping Link                        */
#define OS9_F_NMLOAD    0x22u   /* Non-Mapping Load                        */
#define OS9_F_DEBUG     0x23u   /* Drop into debugger                      */
#define OS9_F_TPS       0x25u   /* Return System Ticks Per Second          */
#define OS9_F_TIMALM    0x26u   /* Individual Process Alarm                */

/* System-range calls also exposed where useful */
#define OS9_F_VIRQ      0x27u   /* Install/Delete Virtual IRQ              */
#define OS9_F_VMODUL    0x2Eu   /* Validate Module                         */
#define OS9_F_MAPBLK    0x4Fu   /* Map Specific Block                      */
#define OS9_F_CLRBLK    0x50u   /* Clear Specific Block                    */
#define OS9_F_CRCMOD    0x55u   /* Toggle/Report CRC checking mode         */

/* ---- I/O Service Request Codes (I$*, defs/os9.d lines 288-306) -------- */

#define OS9_I_ATTACH    0x80u
#define OS9_I_DETACH    0x81u
#define OS9_I_DUP       0x82u
#define OS9_I_CREATE    0x83u
#define OS9_I_OPEN      0x84u
#define OS9_I_MAKDIR    0x85u
#define OS9_I_CHGDIR    0x86u
#define OS9_I_DELETE    0x87u
#define OS9_I_SEEK      0x88u
#define OS9_I_READ      0x89u
#define OS9_I_WRITE     0x8Au
#define OS9_I_READLN    0x8Bu
#define OS9_I_WRITLN    0x8Cu
#define OS9_I_GETSTT    0x8Du
#define OS9_I_SETSTT    0x8Eu
#define OS9_I_CLOSE     0x8Fu
#define OS9_I_DELETX    0x90u
#define OS9_I_MODDSC    0x91u

/* ---- File Access Modes (defs/os9.d lines 311-320) --------------------- */

#define OS9_MODE_READ   0x01u
#define OS9_MODE_WRITE  0x02u
#define OS9_MODE_UPDAT  0x03u
#define OS9_MODE_EXEC   0x04u
#define OS9_MODE_PREAD  0x08u
#define OS9_MODE_PWRIT  0x10u
#define OS9_MODE_PEXEC  0x20u
#define OS9_MODE_SHARE  0x40u
#define OS9_MODE_DIR    0x80u
#define OS9_MODE_ISIZ   0x20u

/* ---- Signal Codes (S$*, defs/os9.d lines 325-338) --------------------- */

#define OS9_S_KILL      0u      /* Non-interceptable abort                 */
#define OS9_S_WAKE      1u      /* Wake up sleeping process                */
#define OS9_S_ABORT     2u      /* Keyboard abort                          */
#define OS9_S_INTRPT    3u      /* Keyboard interrupt                      */
#define OS9_S_WINDOW    4u      /* Window change                           */
#define OS9_S_HUP       4u      /* Carrier lost: the same number           */
#define OS9_S_ALARM     5u      /* Process alarm signal                    */

/* ---- Block Map Flags (D.BlkMap, defs/os9.d lines 719-722) ------------- */

#define OS9_BLK_FREE       0x00u
#define OS9_BLK_RAM_IN_USE 0x01u
#define OS9_BLK_MOD_BLOCK  0x02u
#define OS9_BLK_VID_RAM    0x04u
#define OS9_BLK_NOT_RAM    0x80u

/* ---- Module Directory Entry Offsets (MD$*, defs/os9.d lines 735-742) -- */

#define OS9_MD_MPDAT    0u      /* Module DAT Image ptr (2 B BE)           */
#define OS9_MD_MBSIZ    2u      /* Memory Block size (2 B BE)              */
#define OS9_MD_MPTR     4u      /* Module offset in first block (2 B BE)   */
#define OS9_MD_LINK     6u      /* Module Link count (2 B BE)              */
#define OS9_MD_ESIZE    8u      /* Entry size in bytes                     */

/* ---- Module Header Offsets & Fields (M$*, defs/os9.d lines 749-902) --- */

#define OS9_M_ID        0u      /* $87CD sync bytes                        */
#define OS9_M_SIZE      2u      /* Module size in bytes                    */
#define OS9_M_NAME      4u      /* Offset to module name                   */
#define OS9_M_TYPE      6u      /* Type (hi nibble) / Language (lo nibble) */
#define OS9_M_REVS      7u      /* Attributes (hi) / Revision (lo)         */
#define OS9_M_PARITY    8u      /* Header parity byte                      */
#define OS9_M_IDSIZE    9u      /* Universal header size                   */
#define OS9_M_EXEC      9u      /* Execution entry offset                  */
#define OS9_M_MEM       11u     /* Permanent data/stack requirement        */
#define OS9_M_MODE      13u     /* Device driver/descriptor mode           */

#define OS9_M_ID1       0x87u
#define OS9_M_ID2       0xCDu
#define OS9_M_ID12      0x87CDu

#define OS9_TYPE_MASK   0xF0u
#define OS9_LANG_MASK   0x0Fu

#define OS9_MT_PRGRM    0x10u   /* Program module                          */
#define OS9_MT_SBRTN    0x20u   /* Subroutine module                       */
#define OS9_MT_MULTI    0x30u   /* Multi-module                            */
#define OS9_MT_DATA     0x40u   /* Data module                             */
#define OS9_MT_SHELLSUB 0x50u   /* Shell+ sub module                       */
#define OS9_MT_SYSTM    0xC0u   /* System module                           */
#define OS9_MT_FLMGR    0xD0u   /* File manager                            */
#define OS9_MT_DRIVR    0xE0u   /* Device driver                           */
#define OS9_MT_DEVIC    0xF0u   /* Device descriptor                       */

#define OS9_ML_OBJCT    0x01u   /* 6809 object code                        */
#define OS9_ML_ICODE    0x02u   /* BASIC09 I-code                          */
#define OS9_ML_PCODE    0x03u   /* Pascal P-code                           */
#define OS9_ML_CCODE    0x04u   /* C I-code                                */
#define OS9_ML_CBLCODE  0x05u   /* Cobol I-code                            */
#define OS9_ML_FRTNCODE 0x06u   /* Fortran I-code                          */
#define OS9_ML_OBJ6309  0x07u   /* 6309 object code                        */

#define OS9_ATTR_MASK   0xF0u
#define OS9_REVS_MASK   0x0Fu
#define OS9_MA_REENT    0x80u   /* Re-entrant (sharable)                   */
#define OS9_MA_MODPROT  0x40u   /* Write-enable (ModProt)                  */
#define OS9_MA_MODNAT   0x20u   /* 6309 native mode attribute              */

#define OS9_CRC_CON1    0x80u
#define OS9_CRC_CON2    0x0Fu
#define OS9_CRC_CON3    0xE3u

/* ---- Level 2 Process Descriptor Offsets (P$*, defs/os9.d lines 960-1010) */

#define OS9_P_ID        0x00u   /* Process ID (1 B)                        */
#define OS9_P_PID       0x01u   /* Parent ID (1 B)                         */
#define OS9_P_SID       0x02u   /* Sibling ID (1 B)                        */
#define OS9_P_CID       0x03u   /* Child ID (1 B)                          */
#define OS9_P_SP        0x04u   /* Stack pointer (2 B BE)                  */
#define OS9_P_TASK      0x06u   /* Task number (1 B)                       */
#define OS9_P_PAGCNT    0x07u   /* Memory page count (1 B, 256 B pages)    */
#define OS9_P_USER      0x08u   /* User ID (2 B BE)                        */
#define OS9_P_PRIOR     0x0Au   /* Priority (1 B)                          */
#define OS9_P_AGE       0x0Bu   /* Age (1 B)                               */
#define OS9_P_STATE     0x0Cu   /* Status flags (1 B)                      */
#define OS9_P_QUEUE     0x0Du   /* Queue link (2 B BE)                     */
#define OS9_P_IOQP      0x0Fu   /* Prev I/O queue PID (1 B)                */
#define OS9_P_IOQN      0x10u   /* Next I/O queue PID (1 B)                */
#define OS9_P_PMODUL    0x11u   /* Primary module logical addr (2 B BE)    */
#define OS9_P_SWI       0x13u   /* SWI vector (2 B BE)                     */
#define OS9_P_SWI2      0x15u   /* SWI2 vector (2 B BE)                    */
#define OS9_P_SWI3      0x17u   /* SWI3 vector (2 B BE)                    */
#define OS9_P_SIGNAL    0x19u   /* Signal / exit code (1 B)                */
#define OS9_P_SIGVEC    0x1Au   /* Signal intercept vector (2 B BE)        */
#define OS9_P_SIGDAT    0x1Cu   /* Signal intercept data addr (2 B BE)     */
#define OS9_P_DEADLK    0x1Eu   /* Deadlock PID (1 B)                      */
#define OS9_P_DIO       0x20u   /* Default I/O ptrs (16 B)                 */
#define OS9_P_PATH      0x30u   /* I/O path table (16 B)                   */
#define OS9_P_DATIMG    0x40u   /* DAT image (64 B; first 16 B = 8x2 B BE) */
#define OS9_P_LINKS     0x80u   /* Block link counts (32 B; 8x2 B BE)      */
#define OS9_P_NIO       0xA0u   /* Net I/O ptrs (12 B)                     */
#define OS9_P_SELP      0xACu   /* Selected window path (1 B)              */
#define OS9_P_UTICKS    0xADu   /* User ticks (4 B BE)                     */
#define OS9_P_STICKS    0xB1u   /* System ticks (4 B BE)                   */
#define OS9_P_FCALLS    0xB5u   /* F$ call count (4 B BE)                  */
#define OS9_P_ICALLS    0xB9u   /* I$ call count (4 B BE)                  */
#define OS9_P_DATBEG    0xBDu   /* Creation date Y/M/D (3 B)               */
#define OS9_P_TIMBEG    0xC0u   /* Creation time H/M/S (3 B)               */
#define OS9_P_ALARM     0xC3u   /* Alarm info (6 B)                        */
#define OS9_P_SIZE      0x200u  /* 512 bytes                               */

/* Process State Flags (P$State) */
#define OS9_PS_DEAD     0x01u
#define OS9_PS_CONDEM   0x02u
#define OS9_PS_SUSPEND  0x08u
#define OS9_PS_IMGCHG   0x10u
#define OS9_PS_TIMOUT   0x20u
#define OS9_PS_TIMSLEEP 0x40u
#define OS9_PS_SYSSTATE 0x80u

/* ---- Error Codes (E$*, defs/os9.d lines 1250-1331) -------------------- */

#define OS9_E_OK        0u

/* Level 2 windowing / extended errors */
#define OS9_E_IWTYP     183u
#define OS9_E_WADEF     184u
#define OS9_E_NFONT     185u
#define OS9_E_STKOVF    186u
#define OS9_E_ILLARG    187u
#define OS9_E_ICOORD    189u
#define OS9_E_BUG       190u
#define OS9_E_BUFSIZ    191u
#define OS9_E_ILLCMD    192u
#define OS9_E_TBLFUL    193u
#define OS9_E_BADBUF    194u
#define OS9_E_IWDEF     195u
#define OS9_E_WUNDEF    196u

/* Standard NitrOS-9 errors (200-254) */
#define OS9_E_PTHFUL    200u    /* Path Table Full                         */
#define OS9_E_BPNUM     201u    /* Bad Path Number                         */
#define OS9_E_POLL      202u    /* Polling Table Full                      */
#define OS9_E_BMODE     203u    /* Bad Mode                                */
#define OS9_E_DEVOVF    204u    /* Device Table Overflow                   */
#define OS9_E_BMID      205u    /* Bad Module ID                           */
#define OS9_E_DIRFUL    206u    /* Module Directory Full                   */
#define OS9_E_MEMFUL    207u    /* Process Memory Full                     */
#define OS9_E_UNKSVC    208u    /* Unknown Service Code                    */
#define OS9_E_MODBSY    209u    /* Module Busy                             */
#define OS9_E_BPADDR    210u    /* Bad Page Address                        */
#define OS9_E_EOF       211u    /* End of File                             */
#define OS9_E_NES       213u    /* Non-Existing Segment                    */
#define OS9_E_FNA       214u    /* File Not Accessible                     */
#define OS9_E_BPNAM     215u    /* Bad Path Name                           */
#define OS9_E_PNNF      216u    /* Path Name Not Found                     */
#define OS9_E_SLF       217u    /* Segment List Full                       */
#define OS9_E_CEF       218u    /* Creating Existing File                  */
#define OS9_E_IBA       219u    /* Illegal Block Address                   */
#define OS9_E_HANGUP    220u    /* Carrier Detect Lost                     */
#define OS9_E_MNF       221u    /* Module Not Found                        */
#define OS9_E_DELSP     223u    /* Deleting Stack Pointer memory           */
#define OS9_E_IPRCID    224u    /* Illegal Process ID (also E$BPrcID)      */
#define OS9_E_BPRCID    OS9_E_IPRCID
#define OS9_E_NOCHLD    226u    /* No Children                             */
#define OS9_E_ISWI      227u    /* Illegal SWI code                        */
#define OS9_E_PRCABT    228u    /* Process Aborted                         */
#define OS9_E_PRCFUL    229u    /* Process Table Full                      */
#define OS9_E_IFORKP    230u    /* Illegal Fork Parameter                  */
#define OS9_E_KWNMOD    231u    /* Known Module                            */
#define OS9_E_BMCRC     232u    /* Bad Module CRC                          */
#define OS9_E_USIGP     233u    /* Unprocessed Signal Pending              */
#define OS9_E_NEMOD     234u    /* Non-Executable / Non-Existing Module    */
#define OS9_E_BNAM      235u    /* Bad Name                                */
#define OS9_E_BMHP      236u    /* Bad Module Header Parity                */
#define OS9_E_NORAM     237u    /* No System RAM Available                 */
#define OS9_E_DNE       238u    /* Directory Not Empty                     */
#define OS9_E_NOTASK    239u    /* No Available Task Number                */
#define OS9_E_UNIT      240u    /* Illegal Unit                            */
#define OS9_E_SECT      241u    /* Bad Sector Number                       */
#define OS9_E_WP        242u    /* Write Protect                           */
#define OS9_E_CRC       243u    /* Bad Check Sum                           */
#define OS9_E_READ      244u    /* Read Error                              */
#define OS9_E_WRITE     245u    /* Write Error                             */
#define OS9_E_NOTRDY    246u    /* Device Not Ready                        */
#define OS9_E_SEEK      247u    /* Seek Error                              */
#define OS9_E_FULL      248u    /* Media Full                              */
#define OS9_E_BTYP      249u    /* Bad Type                                */
#define OS9_E_DEVBSY    250u    /* Device Busy                             */
#define OS9_E_DIDC      251u    /* Disk ID Change                          */
#define OS9_E_LOCK      252u    /* Record Busy (Locked)                    */
#define OS9_E_SHARE     253u    /* Non-Sharable File Busy                  */
#define OS9_E_DEADLK    254u    /* I/O Deadlock Error                      */

/* ---- Device Types (DT.*, defs/os9.d lines 888-895) -------------------- */

#define OS9_DT_SCF      0u      /* Sequential Character File Manager       */
#define OS9_DT_RBF      1u      /* Random Block File Manager               */
#define OS9_DT_PIPE     2u      /* Pipe File Manager                       */
#define OS9_DT_SBF      3u      /* Sequential Block File Manager           */
#define OS9_DT_NFM      4u      /* Network File Manager                    */
#define OS9_DT_CDFM     5u      /* CD-ROM File Manager                     */
#define OS9_DT_RFM      6u      /* Remote File Manager                     */
#define OS9_DT_PCF      7u      /* PC FAT File Manager                     */

/* ---- GetStat / SetStat Codes (SS.*, defs/os9.d lines 344-455) --------- */

#define OS9_SS_OPT      0x00u   /* Read/Write 32-byte PD.OPT options       */
#define OS9_SS_READY    0x01u   /* Check for Device Ready                  */
#define OS9_SS_SIZE     0x02u   /* Read/Write 32-bit File Size (X:U)       */
#define OS9_SS_RESET    0x03u   /* Device Restore                          */
#define OS9_SS_WTRK     0x04u   /* Device Write Track                      */
#define OS9_SS_POS      0x05u   /* Get File Current Position (X:U)         */
#define OS9_SS_EOF      0x06u   /* Test for End of File                    */
#define OS9_SS_DEVNM    0x0Eu   /* Return Device Name (up to 32 B at [X])  */
#define OS9_SS_FD       0x0Fu   /* Read/Write File Descriptor (Y B at [X]) */
#define OS9_SS_TICKS    0x10u   /* Set Lockout honor duration              */
#define OS9_SS_LOCK     0x11u   /* Lock/Release record                     */
#define OS9_SS_DSTAT    0x12u   /* Display Status / RBF SS.VarSect         */
#define OS9_SS_VARSECT  0x12u   /* Variable Sector Size (RBF GetStat)      */
#define OS9_SS_JOY      0x13u   /* Read Joystick X/Y/buttons (CoCo VTIO)   */
#define OS9_SS_SSIG     0x1Au   /* Send signal on data ready               */
#define OS9_SS_RELEA    0x1Bu   /* Release device / cancel signal          */
#define OS9_SS_ALFAS    0x1Cu   /* Alfa Display Status / RBF SS.Attr       */
#define OS9_SS_ATTR     0x1Cu   /* Change file/dir attributes (RBF SetStt) */
#define OS9_SS_RSBIT    0x1Eu   /* Reserve bitmap sector                   */
#define OS9_SS_FDINF    0x20u   /* Direct FD sector read (RBF GetStat)     */
#define OS9_SS_CURSR    0x25u   /* Cursor info (CoCo)                      */
#define OS9_SS_SCSIZ    0x26u   /* Screen size (X=cols, Y=rows) / SS.DSize */
#define OS9_SS_DSIZE    0x26u   /* Disk size in sectors (RBF GetStat)      */
#define OS9_SS_KYSNS    0x27u   /* Keyboard sense                          */
#define OS9_SS_COMST    0x28u   /* Serial baud/parity                      */
#define OS9_SS_OPEN     0x29u   /* Internal driver open                    */
#define OS9_SS_CLOSE    0x2Au   /* Internal driver close                   */
#define OS9_SS_HNGUP    0x2Bu   /* Hang up phone                           */
#define OS9_SS_FSIG     0x2Cu   /* Send signal on file write               */
#define OS9_SS_RENAME   0x2Du   /* Rename within open parent dir           */
#define OS9_SS_READDIR  0x2Eu   /* Portable next directory entry           */

/* Level 2 Windowing / Graphics / CoCo 3 SS.* codes (defs/os9.d lines 399-437) */
#define OS9_SS_AAGBF    0x80u   /* Allocate additional graphic buffer      */
#define OS9_SS_SLGBF    0x81u   /* Select graphic buffer                   */
#define OS9_SS_MPGPB    0x84u   /* Map/unmap Get/Put buffer into user map  */
#define OS9_SS_WNSET    0x86u   /* High-level window setup (CoWin)         */
#define OS9_SS_MNSEL    0x87u   /* Menu select (CoWin)                     */
#define OS9_SS_SBAR     0x88u   /* Scroll bar position (CoWin)             */
#define OS9_SS_MOUSE    0x89u   /* Get 32-byte mouse packet (Pt.*)         */
#define OS9_SS_MSSIG    0x8Au   /* Send signal on mouse event              */
#define OS9_SS_ASCRN    0x8Bu   /* Allocate application screen             */
#define OS9_SS_DSCRN    0x8Cu   /* Display application screen              */
#define OS9_SS_FSCRN    0x8Du   /* Free application screen                 */
#define OS9_SS_PSCRN    0x8Eu   /* Polymorph application screen            */
#define OS9_SS_SCINF    0x8Fu   /* Get current screen block/geometry info  */
#define OS9_SS_PALET    0x91u   /* Get 16 palette bytes                    */
#define OS9_SS_MONTR    0x92u   /* Get/Set monitor type (0=CMP,1=RGB,2=MN) */
#define OS9_SS_SCTYP    0x93u   /* Get screen type (STy)                   */
#define OS9_SS_GIP      0x94u   /* Global Input Parameters                 */
#define OS9_SS_UMBAR    0x95u   /* Update menu bar                         */
#define OS9_SS_FBRGS    0x96u   /* Get fg (A), bg (B), border (X)          */
#define OS9_SS_DFPAL    0x97u   /* Get/Set 16 default palette bytes        */
#define OS9_SS_TONE     0x98u   /* Generate 6-bit tone                     */
#define OS9_SS_GIP2     0x99u   /* Global Input Parameters #2              */
#define OS9_SS_ANPAL    0x9Au   /* Animate palettes                        */
#define OS9_SS_FNDBF    0x9Bu   /* Find named buffer                       */
#define OS9_SS_FILL     0xA0u   /* Pre-load SCF input buffer               */
#define OS9_SS_HIST     0xA1u   /* History control                         */
#define OS9_SS_PCALC    0xC0u   /* pico-os9 extension: mount/pcalc control */

/* ---- Multi-Vue WindInt Constants (defs/cocovtio.d:415-486) ------------ */
#define OS9_MV_WINSYNC   0xC0C0u /* WN.SYNC validation bytes               */
#define OS9_MV_MAX_MENUS 10u     /* NUMMENS                                */
#define OS9_MV_WN_SIZ    34u     /* WN.SIZ (window descriptor)             */
#define OS9_MV_MN_SIZ    23u     /* MN.SIZ (menu descriptor)               */
#define OS9_MV_MI_SIZ    21u     /* MI.SIZ (menu item descriptor)          */

#define OS9_WT_NBOX      0u      /* No box                                 */
#define OS9_WT_FWIN      1u      /* Framed window                          */
#define OS9_WT_FSWIN     2u      /* Framed window with scroll bars         */
#define OS9_WT_SBOX      3u      /* Shadowed box                           */
#define OS9_WT_DBOX      4u      /* Double box                             */
#define OS9_WT_PBOX      5u      /* Plain box                              */

#define OS9_MID_MOV      1u      /* Move box                               */
#define OS9_MID_CLS      2u      /* Close box                              */
#define OS9_MID_GRW      3u      /* Grow box                               */
#define OS9_MID_SUP      4u      /* Scroll up                              */
#define OS9_MID_SDN      5u      /* Scroll down                            */
#define OS9_MID_SRT      6u      /* Scroll right                           */
#define OS9_MID_SLT      7u      /* Scroll left                            */
#define OS9_MID_TDY      20u     /* Tandy menu (drawn as an icon)          */
#define OS9_MID_CHR      8u      /* Character depressed                    */

/* ---- Screen Types (STy, cowin.asm L07F9 + design.md §6.1) ------------- */

#define OS9_STY_CUR_PROC  0x00u /* Share current process screen            */
#define OS9_STY_TXT_40    0x01u /* CoCo 3 40x24 text (8 fg / 8 bg)         */
#define OS9_STY_TXT_80    0x02u /* CoCo 3 80x24 text (8 fg / 8 bg)         */
#define OS9_STY_GFX_640_2 0x05u /* CoCo 3 640x192 2-color (1 bpp)          */
#define OS9_STY_GFX_320_4 0x06u /* CoCo 3 320x192 4-color (2 bpp)          */
#define OS9_STY_GFX_640_4 0x07u /* CoCo 3 640x192 4-color (2 bpp)          */
#define OS9_STY_GFX_320_16 0x08u /* CoCo 3 320x192 16-color (4 bpp)        */

/* PicoCalc-native extended screen types (design.md §6.1) */
#define OS9_STY_PC_40X32  0x10u /* 16: 40x32 native text (8x10 font)       */
#define OS9_STY_PC_53X32  0x11u /* 17: 53x32 native text (6x10 font)       */
#define OS9_STY_PC_64X32  0x12u /* 18: 64x32 native text (5x10 font)       */
#define OS9_STY_PC_80X32  0x13u /* 19: 80x32 native text (4x10 font)       */
#define OS9_STY_PC_16C    0x14u /* 20: 320x320 16-color (4 bpp)            */
#define OS9_STY_PC_256C   0x15u /* 21: 320x320 256-color (8 bpp)           */
#define OS9_STY_PC_RGB565 0x16u /* 22: 320x320 65536-color (RGB565 16 bpp) */
#define OS9_STY_CUR_DISP  0xFFu /* Share currently displayed screen        */

/* ---- Direct Application Screen Types (SS.AScrn, co3hires.asm DTabl) --- */

#define OS9_ASCRN_640_2   0x00u /* 640x192,  2 colors (1 bpp, 80 B/row, 2 blks)  */
#define OS9_ASCRN_320_4   0x01u /* 320x192,  4 colors (2 bpp, 80 B/row, 2 blks)  */
#define OS9_ASCRN_160_16  0x02u /* 160x192, 16 colors (4 bpp, 80 B/row, 2 blks)  */
#define OS9_ASCRN_640_4   0x03u /* 640x192,  4 colors (2 bpp, 160 B/row, 4 blks) */
#define OS9_ASCRN_320_16  0x04u /* 320x192, 16 colors (4 bpp, 160 B/row, 4 blks) */
#define OS9_ASCRN_MAXTYPE 0x04u

/* ---- Graphics Logic Modes (LSet $1B $2F, grfdrv.asm L06BC) ------------ */

#define OS9_LSET_NONE     0x00u /* Replace (normal put)                    */
#define OS9_LSET_AND      0x01u /* Bitwise AND                             */
#define OS9_LSET_OR       0x02u /* Bitwise OR                              */
#define OS9_LSET_XOR      0x03u /* Bitwise XOR                             */

/* ---- Path Descriptor Option Sizes & Offsets (defs/scf.d, defs/rbf.d) -- */

#define OS9_PD_OPT_SIZE   32u   /* Bytes copied by IOMan SS.Opt GetStat    */
#define OS9_SCF_OPTCNT    26u   /* Bytes copied by SCF SS.Opt SetStat      */

/* SCF PD.OPT relative offsets (0..26, defs/scf.d lines 174-200) */
#define OS9_SCF_DTP       0u
#define OS9_SCF_UPC       1u
#define OS9_SCF_BSO       2u
#define OS9_SCF_DLO       3u
#define OS9_SCF_EKO       4u
#define OS9_SCF_ALF       5u
#define OS9_SCF_NUL       6u
#define OS9_SCF_PAU       7u
#define OS9_SCF_PAG       8u
#define OS9_SCF_BSP       9u
#define OS9_SCF_DEL       10u
#define OS9_SCF_EOR       11u
#define OS9_SCF_EOF       12u
#define OS9_SCF_RPR       13u
#define OS9_SCF_DUP       14u
#define OS9_SCF_PSC       15u
#define OS9_SCF_INT       16u
#define OS9_SCF_QUT       17u
#define OS9_SCF_BSE       18u
#define OS9_SCF_OVF       19u
#define OS9_SCF_PAR       20u
#define OS9_PAR_WINDOW    0x80u /* in it: a CoWin window, not a VDG screen (IT.PAR)  */
#define OS9_PAR_LOWER     0x01u /* a VDG screen has lower case, not inverse capitals  */
#define OS9_SCF_BAU       21u
#define OS9_SCF_D2P       22u   /* 2 B BE */
#define OS9_SCF_XON       24u
#define OS9_SCF_XOFF      25u
/* Note: PD.XOFF is at offset 25, OPTCNT = 26 or 27? Let's count carefully!
 * 0:DTP 1:UPC 2:BSO 3:DLO 4:EKO 5:ALF 6:NUL 7:PAU 8:PAG 9:BSP 10:DEL 11:EOR
 * 12:EOF 13:RPR 14:DUP 15:PSC 16:INT 17:QUT 18:BSE 19:OVF 20:PAR 21:BAU
 * 22..23:D2P (2 B) 24:XON 25:XOFF => next byte is 26! */

/* RBF PD.OPT relative offsets (0..31, defs/rbf.d lines 184-205) */
#define OS9_RBF_DTP       0u
#define OS9_RBF_DRV       1u
#define OS9_RBF_STP       2u
#define OS9_RBF_TYP       3u
#define OS9_RBF_DNS       4u
#define OS9_RBF_CYL       5u    /* 2 B BE */
#define OS9_RBF_SID       7u
#define OS9_RBF_VFY       8u
#define OS9_RBF_SCT       9u    /* 2 B BE */
#define OS9_RBF_T0S       11u   /* 2 B BE */
#define OS9_RBF_ILV       13u
#define OS9_RBF_SAS       14u
#define OS9_RBF_TFM       15u
#define OS9_RBF_EXTEN     16u   /* 2 B BE */
#define OS9_RBF_STOFF     18u
#define OS9_RBF_ATT       19u
#define OS9_RBF_FD        20u   /* 3 B BE */
#define OS9_RBF_DFD       23u   /* 3 B BE */
#define OS9_RBF_DCP       26u   /* 4 B BE */
#define OS9_RBF_DVT       30u   /* 2 B BE */

/* ---- RBF On-Disk Structures (defs/rbf.d lines 256-325) ---------------- */

/* LSN 0 Identification Sector (DD.*) */
#define OS9_DD_TOT        0x00u /* 3 B BE: Total number of sectors         */
#define OS9_DD_TKS        0x03u /* 1 B:    Track size in sectors           */
#define OS9_DD_MAP        0x04u /* 2 B BE: Bytes in allocation bitmap      */
#define OS9_DD_BIT        0x06u /* 2 B BE: Sectors per cluster (bit)       */
#define OS9_DD_DIR        0x08u /* 3 B BE: Root directory FD LSN           */
#define OS9_DD_OWN        0x0Bu /* 2 B BE: Owner ID                        */
#define OS9_DD_ATT        0x0Du /* 1 B:    Disk attributes                 */
#define OS9_DD_DSK        0x0Eu /* 2 B BE: Disk ID                         */
#define OS9_DD_FMT        0x10u /* 1 B:    Disk format (sides/density)     */
#define OS9_DD_SPT        0x11u /* 2 B BE: Sectors per track               */
#define OS9_DD_RES        0x13u /* 2 B BE: Reserved                        */
#define OS9_DD_SIZ        0x15u /* 21 B:   Minimum DD header size          */
#define OS9_DD_BT         0x15u /* 3 B BE: System bootstrap LSN            */
#define OS9_DD_BSZ        0x18u /* 2 B BE: Bootstrap size                  */
#define OS9_DD_DAT        0x1Au /* 5 B:    Creation date (Y M D H M)       */
#define OS9_DD_NAM        0x1Fu /* 32 B:   Volume name (high-bit term)     */
#define OS9_DD_OPT        0x3Fu /* 32 B:   Option area                     */

/* File Descriptor Sector (FD.*) */
#define OS9_FD_ATT        0x00u /* 1 B:    Attributes                      */
#define OS9_FD_OWN        0x01u /* 2 B BE: Owner                           */
#define OS9_FD_DAT        0x03u /* 5 B:    Date last modified (Y M D H M)  */
#define OS9_FD_LNK        0x08u /* 1 B:    Link count                      */
#define OS9_FD_SIZ        0x09u /* 4 B BE: File size in bytes              */
#define OS9_FD_CREAT      0x0Du /* 3 B:    Creation date (Y M D)           */
#define OS9_FD_SEG        0x10u /* Start of 48 x 5-byte segment list       */
#define OS9_FDSL_A        0u    /* 3 B BE: Segment start LSN               */
#define OS9_FDSL_B        3u    /* 2 B BE: Segment length in sectors       */
#define OS9_FDSL_S        5u    /* Segment entry size                      */
#define OS9_FD_MAX_SEGS   48u   /* (256 - 16) / 5                          */

/* Directory Entry (DIR.*) */
#define OS9_DIR_NM        0u    /* 29 B:   Name (high-bit terminated)      */
#define OS9_DIR_NM_MAX    29u
#define OS9_DIR_FD        29u   /* 3 B BE: File descriptor LSN             */
#define OS9_DIR_SZ        32u   /* Directory record size                   */

/* Standard SCF control characters (defs/scf.d lines 124-156) */
#define OS9_C_NULL        0x00u
#define OS9_C_RPET        0x01u /* Ctrl-A repeat last line                 */
#define OS9_C_INTR        0x03u /* Ctrl-C keyboard interrupt               */
#define OS9_C_RPRT        0x04u /* Ctrl-D reprint line (or EOF in some cfg)*/
#define OS9_C_QUIT        0x05u /* Ctrl-E keyboard abort                   */
#define OS9_C_BELL        0x07u /* Ctrl-G bell                             */
#define OS9_C_BSP         0x08u /* Ctrl-H backspace                        */
#define OS9_C_LF          0x0Au /* Line feed                               */
#define OS9_C_FORM        0x0Cu /* Form feed / clear screen                */
#define OS9_C_CR          0x0Du /* Carriage return                         */
#define OS9_C_XON         0x11u /* Ctrl-Q XON                              */
#define OS9_C_XOFF        0x13u /* Ctrl-S XOFF                             */
#define OS9_C_PAUS        0x17u /* Ctrl-W pause                            */
#define OS9_C_DEL         0x18u /* Ctrl-X delete line                      */
#define OS9_C_EOF         0x1Bu /* ESC (classic OS-9 default IT.EOF)       */
#define OS9_C_SPAC        0x20u

/* SCF PD.PAR / PD.BAU definitions (defs/scf.d lines 212-241) */
#define OS9_PAR_NONE      0x00u
#define OS9_PAR_ODD       0x20u
#define OS9_PAR_EVEN      0x60u
#define OS9_PAR_MARK      0xA0u
#define OS9_PAR_SPACE     0xE0u
#define OS9_PAR_MASK      0xE0u

#define OS9_BAU_110       0x00u
#define OS9_BAU_300       0x01u
#define OS9_BAU_600       0x02u
#define OS9_BAU_1200      0x03u
#define OS9_BAU_2400      0x04u
#define OS9_BAU_4800      0x05u
#define OS9_BAU_9600      0x06u
#define OS9_BAU_19200     0x07u
#define OS9_BAU_38400     0x08u
#define OS9_BAU_57600     0x09u
#define OS9_BAU_115200    0x0Au
#define OS9_BAU_MASK      0x0Fu
#define OS9_BAU_STOP2     0x10u
#define OS9_BAU_WORD7     0x20u

/* VIRQ packet offsets (defs/os9.d lines 1114-1120) */
#define OS9_VI_CNT        0u    /* 2 B BE: countdown tick counter          */
#define OS9_VI_RST        2u    /* 2 B BE: reset value for cyclic VIRQ     */
#define OS9_VI_STAT       4u    /* 1 B: bit 7 = auto-reset, bit 0 = IFlag  */
#define OS9_VI_PKSZ       5u
#define OS9_VI_IFLAG      0x01u /* VIRQ triggered flag                     */
#define OS9_VI_RESET      0x80u /* VIRQ auto-reset (cyclic) flag           */

/* ---- Big-endian helpers ----------------------------------------------- */

static inline uint16_t os9_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t os9_be24(const uint8_t *p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}

static inline uint32_t os9_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline void os9_put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static inline void os9_put_be24(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 16) & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)(v & 0xFFu);
}

static inline void os9_put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

#endif /* PICO_OS9_DEFS_H */
