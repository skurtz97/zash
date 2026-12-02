***********************************************************************
* ZASHOS31 - call an AMODE 31 OS-linkage module from AMODE 64 XPLINK
*
* int ZASHOS31(os31_blk *blk);      #pragma linkage(ZASHOS31, OS)
*
* Used by sys_zos.c to call IGGCSI00 (Catalog Search Interface) and
* BPXWDY2 (BPXWDYN dynamic allocation).  Both are AMODE 31 OS-linkage
* routines; fetch() in AMODE 64 cannot load AMODE 31 MVS modules, so
* this routine switches to AMODE 31, LOADs the module once (caching its
* entry point in EP), invokes it with R0=0, R1->PARM, R13->SAVE,
* R15=EP, and switches back to AMODE 64.
*
* All fields live in one caller-supplied block below 2 GB (__malloc31):
*
*   +0    3 fullwords: OS parameter list (VL bit on the last word)
*   +12   72-byte standard OS save area
*   +84   4-byte CSI reason area (unused by BPXWDY2)
*   +88   16 doublewords: caller's R14-R13
*   +216  4-byte EPA from LOAD (0 until loaded)
*   +220  4-byte return code (R15 from callee, or NOLOAD)
*   +224  8-byte module name in IBM-1047, blank-padded (for LOAD)
*
* CSECT is RMODE 31 because SAM31 branches to the next instruction
* with the address cut to 31 bits.
*
* Assemble:  as -mgoff -o src/zos_os31.o src/zos_os31.S
***********************************************************************
PARM     EQU   0                   3-word OS parameter list
SAVE     EQU   12                  72-byte save area for callee
REGS     EQU   88                  caller's R14..R13 (16 doublewords)
EP       EQU   216                 EPA from LOAD, 0 until loaded
RC       EQU   220                 return code from callee
NAME     EQU   224                 CL8 module name in IBM-1047
NOLOAD   EQU   16                  failure code when LOAD fails
ZASHOS31 CSECT
ZASHOS31 AMODE 64
ZASHOS31 RMODE 31
         SYSSTATE AMODE64=YES
         LG    R8,0(R1)            R8 = block (below 2 GB)
         STMG  R14,R13,REGS(R8)    save R14,R15,R0..R13 in block
         LA    R13,SAVE(R8)        save area for callee
         LLGT  R2,EP(R8)
         LTR   R2,R2
         JNZ   ZOSCALL
         LA    R3,NAME(R8)
         SAM31
         SYSSTATE AMODE64=NO
         LOAD  EPLOC=(R3),ERRET=ZOSFAIL
         SYSSTATE AMODE64=YES
         SAM64
         ST    R0,EP-SAVE(R13)     R13 = block+SAVE
         LLGT  R2,EP-SAVE(R13)
         LTR   R2,R2
         JZ    ZOSFAIL
ZOSCALL  DS    0H
         LA    R1,PARM(R8)         R1 -> parameter list at block+0
         SLR   R0,R0               R0 = 0 (clean for OS routines)
         LR    R15,R2              R15 = entry point (OS linkage)
         SAM31
         BASR  R14,R15
         SAM64
         ST    R15,RC-SAVE(R13)    keep the return code
ZOSRET   DS    0H
         LGR   R15,R13
         AGHI  R15,-SAVE           R15 = block
         LG    R14,REGS(R15)       caller's R14
         LMG   R0,R13,REGS+16(R15) caller's R0..R13
         LGF   R15,RC(R15)         return code, sign-extended
         BR    R14
ZOSFAIL  DS    0H
         SAM64
         LGHI  R15,NOLOAD
         ST    R15,RC-SAVE(R13)
         J     ZOSRET
         LTORG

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
         END   ZASHOS31
