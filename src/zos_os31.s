***********************************************************************
* ZASHOS31 - call an AMODE 31 OS-linkage module from AMODE 64 XPLINK
*
* int ZASHOS31(os31_blk *blk);
*
* Used by sys_zos.c to call AMODE 31 OS-linkage MVS services such as
* IGGCSI00 (Catalog Search Interface), BPXWDY2 (BPXWDYN), ASASYMBF
* (system symbol substitution), and CSRSI.  fetch() in AMODE 64 cannot
* load AMODE 31 MVS modules, so this routine switches to AMODE 31,
* LOADs the module once (caching its entry point in EP), invokes it
* with R0=0, R1->PARM, R13->SAVE, R15=EP, and switches back to
* AMODE 64.
*
* All fields live in one caller-supplied block below 2 GB (__malloc31):
*
*   +0    8 fullwords: OS parameter list (VL bit on last word if used)
*   +32   72-byte standard OS save area
*   +104  4-byte CSI reason area (unused by other services)
*   +108  4-byte EPA from LOAD (0 until loaded)
*   +112  4-byte return code (R15 from callee, or NOLOAD)
*   +116  8-byte module name in IBM-1047, blank-padded (for LOAD)
*
* This is an ordinary XPLINK function to LE, with an entry marker, a
* PPA1 and a stack frame from CELQPRLG and CELQEPLG, so tracebacks and
* dumps name it and find its caller.
*
* CEELCA_SAVSTACK holds the stack pointer from before the LOAD until
* after the call.  The service has R4 for itself, and with the field
* zero LE takes whatever is in R4 for the stack: a program check then
* ends the process with no handler run and no CEEDUMP.  LE wants the
* field back to zero afterwards (z/OS LE Vendor Interfaces, "Saving the
* stack pointer").  If the service does not come back, siglongjmp()
* clears it.
*
* Only bits 32-63 of R2-R13 survive an AMODE 31 service, so afterwards
* the block is found from R13, R4 is taken from CEELCA_SAVSTACK, and
* CELQEPLG restores the caller's registers whole.  The save area's
* chain words are zeroed: the caller's frame is above the bar and
* cannot be chained into it.
*
* A null block or one at 2 GB or above returns -1.
*
* CELQPRLG makes the CSECT RMODE ANY, which is below 2 GB, as SAM31
* needs: it branches to the next instruction in 31 bits.
*
* Assemble:  as -mgoff -I CEE.SCEEMAC -o src/zos_os31.o src/zos_os31.s
***********************************************************************
PARM     EQU   0                   8-word OS parameter list
SAVE     EQU   32                  72-byte save area for callee
EP       EQU   108                 EPA from LOAD, 0 until loaded
RC       EQU   112                 return code from callee
NAME     EQU   116                 CL8 module name in IBM-1047
NOLOAD   EQU   16                  failure code when LOAD fails
PSALAA   EQU   1208                PSA: address of the LAA
LAALCA   EQU   88                  LAA: CEELAA_LCA64
SAVSTACK EQU   32                  LCA: CEELCA_SAVSTACK
ZASHOS31 CELQPRLG DSASIZE=160,BASEREG=NONE
         LTGR  R1,R1               null block?
         JZ    ZOSBAD
         SRLG  R0,R1,31            bits 0..32 must be zero (< 2 GB)
         LTGR  R0,R0
         JNZ   ZOSBAD
         LA    R13,SAVE(,R1)       72-byte save area for callee
         SLR   R0,R0
         ST    R0,4(,R13)          terminate 31-bit back-chain
         ST    R0,8(,R13)          terminate 31-bit fwd-chain
         LLGT  R9,PSALAA
         LG    R9,LAALCA(,R9)
         STG   R4,SAVSTACK(,R9)    R4 is not the stack from here
         LLGT  R2,EP-SAVE(,R13)
         LTGR  R2,R2
         JNZ   ZOSCALL
         LA    R3,NAME-SAVE(,R13)
         SAM31
         SYSSTATE AMODE64=NO
         LOAD  EPLOC=(R3),ERRET=ZOSFAIL
         SYSSTATE AMODE64=YES
         SAM64
         LLGTR R13,R13
         ST    R0,EP-SAVE(,R13)
         LLGT  R2,EP-SAVE(,R13)
         LTGR  R2,R2
         JZ    ZOSFAIL
ZOSCALL  DS    0H
         LAY   R1,PARM-SAVE(,R13)  R1 -> parameter list
         SLR   R0,R0               R0 = 0 (clean for OS routines)
         LR    R15,R2              R15 = entry point (OS linkage)
         SAM31
         BASR  R14,R15
         SAM64
         LLGTR R13,R13             clear dirty high half from AMODE 31
         ST    R15,RC-SAVE(,R13)   keep the return code
ZOSRET   DS    0H
         LLGT  R9,PSALAA
         LG    R9,LAALCA(,R9)
         LG    R4,SAVSTACK(,R9)    R4 is the stack again
         MVGHI SAVSTACK(R9),0
         LGF   R3,RC-SAVE(,R13)    return code, sign-extended
         J     ZOSEXIT
ZOSFAIL  DS    0H
         SAM64
         LLGTR R13,R13
         LHI   R15,NOLOAD
         ST    R15,RC-SAVE(,R13)
         J     ZOSRET
ZOSBAD   DS    0H
         LGHI  R3,-1               null or >= 2 GB block
ZOSEXIT  DS    0H
         CELQEPLG

***********************************************************************
* Register equates
***********************************************************************
R0       EQU   0
R1       EQU   1
R2       EQU   2
R3       EQU   3
R4       EQU   4
R5       EQU   5
R6       EQU   6
R7       EQU   7
R8       EQU   8
R9       EQU   9
R10      EQU   10
R11      EQU   11
R12      EQU   12
R13      EQU   13
R14      EQU   14
R15      EQU   15
         END
