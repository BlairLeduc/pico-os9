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
#define OS9_S_WINDOW    4u      /* Window change / HUP                     */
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

/* ---- Big-endian helpers ----------------------------------------------- */

static inline uint16_t os9_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline void os9_put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static inline void os9_put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

#endif /* PICO_OS9_DEFS_H */
