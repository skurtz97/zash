***********************************************************************
* ZASHCSI - call IGGCSI00 (Catalog Search Interface) from AMODE 64
*
* int ZASHCSI(csi_block *block);     #pragma linkage(ZASHCSI, OS)
*
* IGGCSI00 runs AMODE 31 with a standard three-word parameter list.
* zash is 64-bit XPLINK, so sys_zos.c puts everything in one block
* below the bar (struct csi_block; offsets checked by _Static_assert):
*
*   +0    A(reason), A(selection criteria), A(work area) + VL bit
*   +12   72-byte save area handed to IGGCSI00
*   +84   reason area
*   +88   16 doublewords: the caller's R14-R13, saved here
*   +216  return code from IGGCSI00
*
* Entry (OS linkage from 64-bit C, no stack):
*   R1  -> parameter list of doublewords; first is the block address
*   R14 =  return address (64-bit), R15 = entry address
* Exit:
*   R15 =  IGGCSI00's return code, sign-extended
*   R0-R14 as on entry
*
* The glue stores nothing through the caller's R13: under XPLINK the
* caller's save area conventions are not those of OS linkage, so the
* caller's registers are kept in the block instead.  No base register
* is needed (no literals; LINK addresses its own constants with BAS).
*
* The high halves of R2-R13 survive the AMODE 31 call: IGGCSI00 saves
* and restores only low halves, and does not change high halves.  R13
* is reloaded with LLGTR before use in case the high half was dirty.
*
* Assemble:  as -mgoff -o src/zos_csi.o src/zos_csi.s
*
* Assembled and linked into the program object: AMBLIST lists CSECT
* ZASHCSI.  The VERIFY is about running it against a real catalog.
* Check the R1 parameter list format the compiler builds for
* OS linkage under -m64 (doubleword entries, by value), and that the
* CSECT is loaded below 2 GB (RMODE 31) inside the program object.
***********************************************************************
ZASHCSI  CSECT
ZASHCSI  AMODE 64
ZASHCSI  RMODE 31
SAVE     EQU   12                  save area for IGGCSI00
REGS     EQU   88                  caller's R14..R13
RC       EQU   216                 IGGCSI00 return code
         SYSSTATE AMODE64=YES
         LG    1,0(,1)             R1 = block (below the bar)
         STMG  14,13,REGS(1)       save R14,R15,R0..R13 in the block
         LA    13,SAVE(,1)         save area for IGGCSI00
*                                  R1 -> parameter list at block+0
         SAM31
         SYSSTATE AMODE64=NO
         LINK  EP=IGGCSI00
         SYSSTATE AMODE64=YES
         SAM64
         LLGTR 13,13               R13 low half restored by IGGCSI00
         ST    15,RC-SAVE(,13)     keep the return code
         LGR   15,13
         AGHI  15,-SAVE            R15 = block
         LG    14,REGS(,15)        caller's R14
         LMG   0,13,REGS+16(15)    caller's R0..R13
         LGF   15,RC(,15)          return code, sign-extended
         BR    14
         END   ZASHCSI
