***********************************************************************
* ZASHBPX4 - invoke a native AMODE 64 BPX4* callable service from
*            AMODE 64 XPLINK C via CVT -> CSRTABLE -> USS CSR slot.
*
* int ZASHBPX4(unsigned offset, void *const *plist, void *save144);
*
* Per z/OS UNIX System Services: Assembler Callable Services Reference
* (bpxb100_v3r2, Chapter 1 "System control offsets" and Appendix A
* Appendix A Table 36), BPX4xxx services share the same CSR table
* offsets as BPX1xxx; the kernel inspects the caller's AMODE on entry.
* In AMODE 64, R1 points to an array of 64-bit parameter addresses (no
* VL bit; storage may reside above 2 GB) and R13 points to a 144-byte
* doubleword-aligned F4SA save area.
*
* Parameters (64-bit XPLINK):
*   R1 = byte offset in the USS CSR table (multiple of 4, < CSRMAX)
*   R2 = 64-bit address of parameter list (array of 64-bit pointers)
*   R3 = 64-bit address of caller-supplied 144-byte F4SA save area
*
* Returns 0 in R3 if the service was invoked (retval/retcode/rsncode
* are written into the caller's parameter list), or -1 if arguments
* failed validation or the CSR table slot was zero.
*
* This is an ordinary XPLINK function to LE (CELQPRLG / CELQEPLG) and
* saves R4 in CEELCA_SAVSTACK across BASR R14,R15 so LE tracebacks and
* condition handling remain intact if the service abends.
*
* Assemble:  as -mgoff -I CEE.SCEEMAC -o zos_bpx4.o src/zos_bpx4.s
***********************************************************************
PSACVT   EQU   16                  PSA: FLCCVT (31-bit CVT pointer)
CVTCSRT  EQU   544                 CVT: CSRTABLE pointer
CSRUSS   EQU   24                  CSRTABLE: z/OS UNIX callable slot
CSRMAX   EQU   4096                upper bound on service table offset
F4BACK   EQU   128                 F4SA: 64-bit back-chain pointer
F4FWD    EQU   136                 F4SA: 64-bit forward-chain pointer
PSALAA   EQU   1208                PSA: address of the LAA
LAALCA   EQU   88                  LAA: CEELAA_LCA64
SAVSTACK EQU   32                  LCA: CEELCA_SAVSTACK
ZASHBPX4 CELQPRLG DSASIZE=160,BASEREG=NONE
         SYSSTATE AMODE64=YES
         LLGFR R10,R1              zero-extend 32-bit offset
         TMLL  R10,3               must be a multiple of 4
         JNZ   BPXBAD
         CGFI  R10,CSRMAX          reject out-of-range offset
         JNL   BPXBAD
         LTGR  R2,R2               null parameter list?
         JZ    BPXBAD
         LTGR  R3,R3               null save area?
         JZ    BPXBAD
         TMLL  R3,7                save area must be 8-byte aligned
         JNZ   BPXBAD
         LLGT  R15,PSACVT          CVT (bits 0..32 cleared)
         LTGR  R15,R15
         JZ    BPXBAD
         LLGT  R15,CVTCSRT(,R15)   CSRTABLE
         LTGR  R15,R15
         JZ    BPXBAD
         LLGT  R15,CSRUSS(,R15)    z/OS UNIX CSR slot
         LTGR  R15,R15
         JZ    BPXBAD
         LLGT  R15,0(R10,R15)      service entry point (bits 0..32=0)
         LTGR  R15,R15
         JZ    BPXBAD
         LGR   R13,R3              R13 -> caller's 144-byte F4SA
         LGR   R1,R2               R1 -> 64-bit parameter list
         SGR   R0,R0               R0 = 0 (clean)
         STG   R0,F4BACK(,R13)     terminate 64-bit back-chain
         STG   R0,F4FWD(,R13)      terminate 64-bit fwd-chain
         LLGT  R9,PSALAA
         LG    R9,LAALCA(,R9)
         STG   R4,SAVSTACK(,R9)    R4 is not the stack from here
         BASR  R14,R15
         LLGT  R9,PSALAA
         LG    R9,LAALCA(,R9)
         LG    R4,SAVSTACK(,R9)    R4 is the stack again
         MVGHI SAVSTACK(R9),0
         LGHI  R3,0                service invoked
         J     BPXEXIT
BPXBAD   DS    0H
         LGHI  R3,-1               invalid argument or null vector
BPXEXIT  DS    0H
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
