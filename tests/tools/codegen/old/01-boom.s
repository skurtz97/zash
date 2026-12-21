	.section	".text"
L#sec_start0 DS 0H
	.section	".ada"
	.subsection	6
L#sec_start3 DS 0H
L#ada_sec_start0 DS 0H
	.section	".ada"
	.subsection	7
L#ada_static_start0 DS 0H
* PPA4
	.section	".text"
L#PPA4 DS 0H
* Additional Flags
 DC XL4'20000000'
* Flags
*   Bit 13: 1 = 64-bit compile
*   Bits 16-23: 0x02 = C/C++ Debug
 DC XL4'8C070238'
* R/O Static Offset
 DC XL8'0000000000000000'
* R/W Static Offset
 DC XL8'0000000000000000'
* Symbol Offset Table Offset
 DC XL8'0000000000000000'
* CSECT Start Offset
 DC A(L#sec_start0-L#PPA4)
* Code CSECT Size
 DC A(L#sec_end0-L#sec_start0)
* No DWARF Image
 DC XL8'0000000000000000'
* DWARF File Name
 DC XL4'00000000'
L#PPA2 DS 0H
 DC XL1'03'
 DC XL1'00'
 DC XL1'22'
 DC XL1'04'
 DC A(CELQSTRT-L#PPA2)
 DC A(L#PPA4-L#PPA2)
 DC A(L#DVS-L#PPA2)
 DC XL4'00000000'
 DC XL1'85'
 DC XL1'00'
 DC XL2'0000'
L#DVS DS 0H
 DC XL14'F2F0F2F6F1F2F2F0F1F1F1F2F2F6'
 DC XL6'F0F2F0F2F0F0'
 DC XL2'0000'
	.section	".ppa2list"
L#sec_start2 DS 0H
* A(PPA2-CELQSTRT)
 DC A(L#PPA2-CELQSTRT)
* -- Begin function deref
	.section	".text"
 DS 0B
* @deref
* XPLINK Routine Layout Entry
L#EPM_deref_0 DS 0H
* Eyecatcher 0x00C300C500C500
 DC XL7'00C300C500C500'
* Mark Type C'1'
 DC XL1'F1'
* Offset to PPA1
 DC A(L#PPA1_deref_0-L#EPM_deref_0)
* DSA Size 0x0
* Entry Flags
*   Bit 1: 1 = Leaf function
*   Bit 2: 0 = Does not use alloca
 DC XL4'00000008'
deref DS 0H
L#func_begin0 DS 0H
*
* FileNo:1 Line:4 Col:0
 lhi 0,1
L#tmp0 DS 0H
* src/boom.c:5:15
* FileNo:1 Line:5 Col:15 prologue_end
 a 0,0(1)
* src/boom.c:5:5
* FileNo:1 Line:5 Col:5 is_stmt 0
 lgfr 3,0
* src/boom.c:5:5
* FileNo:1 Line:5 Col:5 epilogue_begin
 b 2(7)
L#tmp1 DS 0H
L#func_end0 DS 0H
* PPA1
	.section	".text"
	.subsection	2
L#PPA1_deref_0 DS 0H
* Version
 DC XL1'02'
* LE Signature X'CE'
 DC XL1'CE'
* Saved GPR Mask
 DC XL2'0000'
* Offset to PPA2
 DC A(L#PPA2-L#PPA1_deref_0)
* PPA1 Flags 1
*   Bit 0: 1 = 64-bit DSA
 DC XL1'80'
* PPA1 Flags 2
*   Bit 0: 1 = External procedure
*   Bit 3: 0 = STACKPROTECT is not enabled
 DC XL1'80'
* PPA1 Flags 3
 DC XL1'00'
* PPA1 Flags 4
*   Bit 7: 1 = Name Length and Name
 DC XL1'81'
* Length/4 of Parms
 DC XL2'0002'
* Length/2 of Prolog
 DC XL1'00'
* Alloca Reg + Offset/2 to SP Update
 DC XL1'00'
* Length of Code
 DC A(L#func_end0-L#EPM_deref_0)
* Length of Name
 DC XL2'0005'
* Name of Function
 DC XL5'8485998586'
 DC A(L#EPM_deref_0-L#PPA1_deref_0)
	.section	".text"
L#func_end1 DS 0H
* -- End function
* -- Begin function middle
 DS 0B
* @middle
* XPLINK Routine Layout Entry
L#EPM_middle_0 DS 0H
* Eyecatcher 0x00C300C500C500
 DC XL7'00C300C500C500'
* Mark Type C'1'
 DC XL1'F1'
* Offset to PPA1
 DC A(L#PPA1_middle_0-L#EPM_middle_0)
* DSA Size 0xc0
* Entry Flags
*   Bit 1: 0 = Non-leaf function
*   Bit 2: 0 = Does not use alloca
 DC XL4'000000C0'
middle DS 0H
L#func_begin1 DS 0H
*
* FileNo:1 Line:8 Col:0 is_stmt 1
 stmg 6,8,1872(4)
L#stack_update0 DS 0H
 aghi 4,-192
L#end_of_prologue0 DS 0H
 lhi 8,0
 j L#BB1_2
*   in Loop: Header=BB1_2 Depth=1
L#BB1_1 DS 0H
L#tmp2 DS 0H
* src/boom.c:11:11
* FileNo:1 Line:11 Col:11 prologue_end
 ar 8,0
* src/boom.c:10:42
* FileNo:1 Line:10 Col:42
 la 2,4(2)
* =>This Inner Loop Header: Depth=1
L#BB1_2 DS 0H
* src/boom.c:10:29
* FileNo:1 Line:10 Col:29
 llc 3,0(2)
 lhi 0,1
 lhi 6,1
* src/boom.c:10:5
* FileNo:1 Line:10 Col:5 is_stmt 0
 cije 3,98,L#BB1_5
*   in Loop: Header=BB1_2 Depth=1
 cije 3,0,L#BB1_14
*   in Loop: Header=BB1_2 Depth=1
* src/boom.c:11:30
* FileNo:1 Line:11 Col:30 is_stmt 1
 chi 3,99
 lhi 6,0
 lochie 6,1
*   in Loop: Header=BB1_2 Depth=1
L#BB1_5 DS 0H
* src/boom.c:10:29
* FileNo:1 Line:10 Col:29
 llc 3,1(2)
* src/boom.c:11:11
* FileNo:1 Line:11 Col:11
 ar 8,6
* src/boom.c:10:5
* FileNo:1 Line:10 Col:5
 cije 3,98,L#BB1_8
*   in Loop: Header=BB1_2 Depth=1
 cije 3,0,L#BB1_14
*   in Loop: Header=BB1_2 Depth=1
* src/boom.c:11:30
* FileNo:1 Line:11 Col:30
 chi 3,99
 lhi 0,0
 lochie 0,1
*   in Loop: Header=BB1_2 Depth=1
L#BB1_8 DS 0H
* src/boom.c:10:29
* FileNo:1 Line:10 Col:29
 llc 3,2(2)
* src/boom.c:11:11
* FileNo:1 Line:11 Col:11
 ar 8,0
 lhi 0,1
 lhi 6,1
* src/boom.c:10:5
* FileNo:1 Line:10 Col:5
 cije 3,98,L#BB1_11
*   in Loop: Header=BB1_2 Depth=1
 cije 3,0,L#BB1_14
*   in Loop: Header=BB1_2 Depth=1
* src/boom.c:11:30
* FileNo:1 Line:11 Col:30
 chi 3,99
 lhi 6,0
 lochie 6,1
*   in Loop: Header=BB1_2 Depth=1
L#BB1_11 DS 0H
* src/boom.c:10:29
* FileNo:1 Line:10 Col:29
 llc 3,3(2)
* src/boom.c:11:11
* FileNo:1 Line:11 Col:11
 ar 8,6
* src/boom.c:10:5
* FileNo:1 Line:10 Col:5
 cije 3,98,L#BB1_1
*   in Loop: Header=BB1_2 Depth=1
 cije 3,0,L#BB1_14
*   in Loop: Header=BB1_2 Depth=1
* src/boom.c:11:30
* FileNo:1 Line:11 Col:30
 chi 3,99
 lhi 0,0
 lochie 0,1
 j L#BB1_1
L#BB1_14 DS 0H
* src/boom.c:12:12
* FileNo:1 Line:12 Col:12
* Load deref+8 from offset 8
 lg 6,8(5)
* Load deref from offset 0
 lg 5,0(5)
 basr 7,6
* nopr 0
 bcr 0,0
L#tmp3 DS 0H
* src/boom.c:12:37
* FileNo:1 Line:12 Col:37 is_stmt 0
 sll 3,1
* src/boom.c:12:41
* FileNo:1 Line:12 Col:41
 ar 3,8
* src/boom.c:12:5
* FileNo:1 Line:12 Col:5
 lgfr 3,3
* src/boom.c:12:5
* FileNo:1 Line:12 Col:5 epilogue_begin
 lmg 7,8,2072(4)
 aghi 4,192
 b 2(7)
L#tmp4 DS 0H
L#func_end2 DS 0H
* PPA1
	.section	".text"
	.subsection	2
L#PPA1_middle_0 DS 0H
* Version
 DC XL1'02'
* LE Signature X'CE'
 DC XL1'CE'
* Saved GPR Mask
 DC XL2'0380'
* Offset to PPA2
 DC A(L#PPA2-L#PPA1_middle_0)
* PPA1 Flags 1
*   Bit 0: 1 = 64-bit DSA
 DC XL1'80'
* PPA1 Flags 2
*   Bit 0: 1 = External procedure
*   Bit 3: 0 = STACKPROTECT is not enabled
 DC XL1'80'
* PPA1 Flags 3
 DC XL1'00'
* PPA1 Flags 4
*   Bit 7: 1 = Name Length and Name
 DC XL1'81'
* Length/4 of Parms
 DC XL2'0004'
* Length/2 of Prolog
 DC A(L#end_of_prologue0-middle/2)
* Alloca Reg + Offset/2 to SP Update
 DC A(L#stack_update0-middle/2),XL1'0'
* Length of Code
 DC A(L#func_end2-L#EPM_middle_0)
* Length of Name
 DC XL2'0006'
* Name of Function
 DC XL6'948984849385'
 DC A(L#EPM_middle_0-L#PPA1_middle_0)
	.section	".text"
L#func_end3 DS 0H
* -- End function
* -- Begin function main
 DS 0B
* @main
* XPLINK Routine Layout Entry
L#EPM_main_0 DS 0H
* Eyecatcher 0x00C300C500C500
 DC XL7'00C300C500C500'
* Mark Type C'1'
 DC XL1'F1'
* Offset to PPA1
 DC A(L#PPA1_main_0-L#EPM_main_0)
* DSA Size 0xc0
* Entry Flags
*   Bit 1: 0 = Non-leaf function
*   Bit 2: 0 = Does not use alloca
 DC XL4'000000C0'
main DS 0H
L#func_begin2 DS 0H
*
* FileNo:1 Line:15 Col:0 is_stmt 1
 stmg 6,8,1872(4)
L#stack_update1 DS 0H
 aghi 4,-192
L#end_of_prologue1 DS 0H
 llihh 0,28672
L#tmp5 DS 0H
* src/boom.c:16:55
* FileNo:1 Line:16 Col:55 prologue_end
 lg 2,0(2)
* src/boom.c:16:47
* FileNo:1 Line:16 Col:47 is_stmt 0
 agfr 0,1
 lgr 8,5
* src/boom.c:16:20
* FileNo:1 Line:16 Col:20
* Load middle+8 from offset 24
 lg 6,24(5)
* Load middle from offset 16
 lg 5,16(5)
 lgr 1,0
 basr 7,6
* nopr 0
 bcr 0,0
L#tmp6 DS 0H
 lgr 2,3
* src/boom.c:16:5
* FileNo:1 Line:16 Col:5
* Load @@A00118+8 from offset 40
 lg 6,40(8)
* Load @@A00118 from offset 32
 lg 5,32(8)
 larl 1,L#.str
 basr 7,6
* nopr 0
 bcr 0,0
L#tmp7 DS 0H
* src/boom.c:17:5
* FileNo:1 Line:17 Col:5 epilogue_begin is_stmt 1
 lmg 7,8,2072(4)
 lghi 3,0
 aghi 4,192
 b 2(7)
L#tmp8 DS 0H
L#func_end4 DS 0H
* PPA1
	.section	".text"
	.subsection	2
L#PPA1_main_0 DS 0H
* Version
 DC XL1'02'
* LE Signature X'CE'
 DC XL1'CE'
* Saved GPR Mask
 DC XL2'0380'
* Offset to PPA2
 DC A(L#PPA2-L#PPA1_main_0)
* PPA1 Flags 1
*   Bit 0: 1 = 64-bit DSA
 DC XL1'80'
* PPA1 Flags 2
*   Bit 0: 1 = External procedure
*   Bit 3: 0 = STACKPROTECT is not enabled
 DC XL1'80'
* PPA1 Flags 3
 DC XL1'00'
* PPA1 Flags 4
*   Bit 7: 1 = Name Length and Name
 DC XL1'81'
* Length/4 of Parms
 DC XL2'0004'
* Length/2 of Prolog
 DC A(L#end_of_prologue1-main/2)
* Alloca Reg + Offset/2 to SP Update
 DC A(L#stack_update1-main/2),XL1'0'
* Length of Code
 DC A(L#func_end4-L#EPM_main_0)
* Length of Name
 DC XL2'0004'
* Name of Function
 DC XL4'94818995'
 DC A(L#EPM_main_0-L#PPA1_main_0)
	.section	".text"
L#func_end5 DS 0H
