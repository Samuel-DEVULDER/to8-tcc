* to8-vm.asm 32bit virtual machine for thomson to8.
*
* Lightweight. No banking system here.

* VM dispatch model: U is the instruction-stream pointer. The stream is
* a flat sequence of 2-byte HANDLER ADDRESSES and inline operands. Each
* handler is entered with U pointing at its own operand bytes (the
* dispatching pulu pc consumed the address). A handler eats its operands
* with pulu and dispatches the next opcode either with
* "pulu ...,y ; jmp ,y" (operands + return address in ONE pull) or a
* bare "pulu pc" when nothing of this instruction remains.
*
* All VM state (R0,R1) sits on the DP page (setdp): every access is
* 2-byte direct.

        org     $9000

FPU     set     1
FATMUL  set     1

        setdp   R0hi/256

SKIP1   macro
        fcb     $81     ; CMPA #
        endm

SKIP2_X macro
        fcb     $8e     ; LDX #
        endm

EXTRA   equ     $EC0C
NBANK   equ     $618c
MODELE  equ     $627B

VALTYP  equ     $6105
DBLFLG  equ     $6103

init    jmp     crt0

opST    pulu    b,y
        ldx     #0
R0hi    set     *-2
        stx     b,s
        addb    #2
        ldx     #0
R0lo    set     *-2
        stx     b,s
        jmp     ,y

R1      FDB     0,0

go_vm   puls    u
        pulu    pc

opRET   puls    d,u     ; TODO banking
        pulu    pc

* Unsigned division of R0 by integer pointed by y.
* Remainder in R1, /Quotient in {R0, carry}
UDIV_Y  clra           ; no ldd here in dp
        clrb           ; 1 byte maters
        std     <R1
        std     <R1+2
        ldx     #32
UDIV_l  rol     <R0lo+1
        rol     <R0lo
        rol     <R0hi+1
        rol     <R0hi
        ldd     <R1+2
        rolb
        rola
        std     <R1+2
        rol     <R1+1
        rol     <R1
        subd    2,y
        std     <UDIV_0+1
        ldd     <R1
        sbcb    1,y
        sbca    ,y
        bcs     UDIV_1
        std     <R1
UDIV_0  ldd     #0
        std     <R1+2
UDIV_1  leax    -1,x
        bne     UDIV_l
        rts

* negate R0 or int at "x"
NEG_    com     <R0hi
        com     <R0hi+1
        ldd     #0
        subd    <R0lo
        std     <R0lo
        bcs     NEG_Yx
        inc     <R0hi+1
        bne     NEG_Yx
        inc     <R0hi
        rts

NEG_Y   com     ,y
        com     1,y
        ldd     #0
        subd    2,y
        std     2,y
        bcs     NEG_Yx
        inc     1,y
        bne     NEG_Yx
        inc     ,y
NEG_Yx  rts

* boolean
* ========

* Booleanize R0 to normalized 0/1 (unlike CMP, which leaves a
* sign_class value). Low word tested first - R0+2 nonzero is the
* common case. DELIBERATE fall-throughs: opSNE -> opLDi_1,
* opSEQ -> opLDi_0; the physical block order is part of the logic.
* opSGT/opSLE: bgt works ONLY because ldd clears V - bgt is then
* exactly "high word > 0 signed". Never "simplify" to bpl (always
* taken after an untaken bmi: N=0 already) or bhi (reads the stale
* carry of the subd that produced R0).

opSNE   ldd     <R0lo
        bne     opLDi_1
        ldd     <R0hi
        beq     opLD_LH

opLDi_1 ldd     #1
        std     <R0lo
        clrb
        std     <R0hi
        pulu    pc

opLDi_m1
        ldd     #-1
        bra     opLD_LH

opSEQ   ldd     <R0lo
        bne     opLDi_0
        ldd     <R0hi
        beq     opLDi_1

opLDi_0 ldd     #0
opLD_LH std     <R0lo
opLD_H  std     <R0hi
        pulu    pc

opSGE   lda     <R0hi
        bpl     opLDi_1
        bra     opLDi_0

opSLT   lda     <R0hi
        bmi     opLDi_1
        bra     opLDi_0

opSGT   ldd     <R0hi
        bmi     opLDi_0
        bgt     opLDi_1
        ldd     <R0lo
        beq     opLD_H
        bra     opLDi_1

opSLE   ldd     <R0hi
        bmi     opLDi_1
        bgt     opLDi_0
        ldd     <R0lo
        beq     opLDi_1
        bra     opLDi_0

* Comparison
* ==========

* R0 = sign_class(R0-y): only R0's SIGN and ZERO-NESS are defined
* afterwards (ISA note); magnitude unspecified. On the high-word-
* differing paths only R0[0] ($01/$FF) is written - stale bytes are
* harmless because high!=0 guarantees "not equal", and zero-ness on
* the equal path is exact via opLD_LH (D=0).
* opCMP: bgt/blt right after subd = the CPU's N xor V - exact signed
* order across 16-bit wrap ($7FFF... vs $8000...).
* opUCMP: bcs/bhi - the borrow IS the unsigned order, C survives subd.
* Shared low-word tiebreak opUCMPc: equal high words make the 32-bit
* order IDENTICAL to the unsigned low-word order in both signed and
* unsigned mode - one body serves both families.

opCMP2  pulu    d
        leax    a,s
        leay    b,s
        ldd     ,x
        subd    ,y
        bgt     opCMP_1
        blt     opCMP_m1+2
        ldd     2,x
opUCMPc subd    2,y
        bcs     opCMP_m1
        bhi     opCMP_1
        bra     opLD_LH

opCMP   pulu    b
        leay    b,s
        bra     opCMPa
opCMPi  leay    ,u
        leau    4,u
opCMPa  ldd     <R0hi
        subd    ,y
        bgt     opCMP_1
        blt     opCMP_m1+2
        ldd     <R0lo
        bra     opUCMPc

* stores only sign class. One byteis enough.
opCMP_1 lda     #1
        sta     <R0hi
        pulu    pc
opCMP_m1
        lda     #-1
        sta     <R0hi
        pulu    pc

opUCMP2 pulu    d
        leax    a,s
        leay    b,s
opUCMPb ldd     ,x
        subd    ,y
        bcs     opCMP_m1
        bhi     opCMP_1
        bra     opUCMPc-2

opUCMPi leay    ,u
        leau    4,u
        bra     opUCMPa
opUCMP  pulu    b
        leay    b,s
opUCMPa ldd     <R0hi
        subd    ,y
        bcs     opCMP_m1
        bhi     opCMP_1
        ldd     <R0lo
        bra     opUCMPc

* load
* ====

* LDi: [imm:4][ret:2] eaten by one pulu d,x,y.
* LEA: slot high byte guaranteed 0 (final slots in [0..127]), so
*       leax b,s builds the address from B alone; clrb: A assumed 0.
* LD:   32-bit load through D/X; opSTR0 tail shared with LEA.
* MOV:  operand read IN PLACE (ldd ,u) for the two leax; the final
*       "pulu d,pc" discards it AND dispatches in one instruction.
*
* Three addressing forms per size (slot / pointer-in-R0 / pointer-
* in-stream) converge to one body with X = effective pointer.
* Sign/zero extension is FUSED: the body falls through into the
* opEXT* handler below. SKIP2_X is the trick: executed as "LDX #imm",
* it swallows the FIRST instruction of the EXT handler (2 bytes,
* redundant here - the data is already in D/B) with no branch and
* lands right after it. When opEXT* is dispatched directly from the
* stream, that first instruction runs normally and reloads from R0.
* (opEXTu2 starts with a 3-byte ldd # - nothing redundant to absorb,
* so opLDu2a falls through without a SKIP.)

opLDi   pulu    d,x,y
        std     <R0hi
        stx     <R0lo
        jmp     ,y

opLEA   pulu    b,y
        leax    b,s
        ldd     #0
        bra     opLDi+2

opLD    pulu    b,y
        ldx     b,s
        stx     <R0hi
        addb    #2
        ldx     b,s
        stx     <R0lo
        jmp     ,y


opMOV   pulu    d,y
        ldx     b,s
        stx     a,s
        adda    #2
        addb    #2
        ldx     b,s
        stx     a,s
        jmp     ,y

opLD1m pulu    x,y
        ldb     ,x   ; TODO banking
        bra     opLD1b
opLD1r pulu    y
        ldb     [R0lo]
        bra     opLD1b
opLD1   pulu    b,y
        ldb     [b,s]
opLD1b  sex
        std     <R0lo
        sta     <R0hi+1
        sta     <R0hi
        jmp     ,y
opEXT1  pulu    y
        ldb     <R0lo+1
        bra     opLD1b

opLDu1m pulu    x,y
        ldb     ,x   ; TODO banking
        bra     opLDu1b
opLDu1r pulu    y
        ldb     [R0lo]
        bra     opLDu1b
opLDu1  pulu    b,y
*        addb    #2
        ldb     [b,s]
opLDu1b clra
        std     <R0lo
        clrb
        std     <R0hi
        jmp     ,y
opEXTu1 pulu    y
        ldb     <R0lo+1
        bra     opLDu1b
        
opLD2m  pulu    x,y
        bra     opLD2a
opLD2r  pulu    y
        ldx     <R0lo   ; TODO banking
        bra     opLD2a
opLD2   pulu    b,y
        addb    #2
        ldx     b,s
opLD2a  ldd     ,x
        std     <R0lo
        bpl     opLDu2b
        bra     opLD2c
opEXT2  pulu    y
        ldb     <R0lo
        bpl     opLDu2b        
opLD2c  ldd     #-1
        std     <R0hi
        jmp     ,y

opLDu2m pulu    x,y
        bra     opLDu2a
opLDu2r pulu    y
        ldx     <R0lo   ; TODO banking
        bra     opLDu2a
opLDu2  pulu    b,y
        addb    #2
        ldx     b,s
opLDu2a ldd     ,x      ; TODO banking
        std     <R0lo
opLDu2b ldd     #0
        std     <R0hi
        jmp     ,y

opEXTu2 ldd     #0
        std     <R0hi
        PULU    PC

opLD4r  pulu    y
        ldx     <R0lo   ; TODO banking
        bra     opLD4a
opLD4   pulu    b,y
        addb    #2
        ldx     b,s
        bra     opLD4a
opLD4m  pulu    x,y
opLD4a  ldd     ,x
        ldx     2,x
        std     <R0hi
        stx     <R0lo
        jmp     ,y

* store
opST1m  pulu    x,y
        bra     opST1a
opST1   pulu    b,y
*        addb    #2
        ldx     b,s
opST1a  lda     <R0lo+1
        sta     ,x     ; TODO banking
        jmp     ,y

opST2m  pulu    x,y
        bra     opST2a
opST2   pulu    b,y
        addb    #2
        ldx     b,s
opST2a  ldd     <R0lo
        std     ,x     ; TODO banking
        jmp     ,y

opST4m  pulu    x,y
        bra     opST4a
opST4   pulu    b,y
        addb    #2
        ldx     b,s
opST4a  ldd     <R0hi
        std     ,x
        ldd     <R0lo
        std     2,x
        jmp     ,y

* stack
* =====

* ADJ: leax b,s with B SIGN-extended (8-bit indexed mode) handles both
* prologue (negative frame alloc) and call cleanup (positive release)
* in one instruction;

opADJ   pulu    b,y
        leas    b,s
        jmp     ,y

opPUSH  pulu    b,y
        ldx     b,s
        subb    #2
        ldd     b,s
        pshs    d,x
        jmp     ,y

opPUSHr ldd     <R0hi
        ldx     <R0lo
        pshs    d,x
        pulu    pc

opPUSHi pulu    d,x,y
        pshs    d,x
        jmp     ,y

* call
* ====
*
* U doubles as the VM program counter: a call saves the caller's U
* (pshs d,u - D = bank, TODO) and loads U = callee entry; RET
* restores it. CALLm/CALLr likewise just retarget U, then pulu pc
* dispatches the callee's first opcode.
*
opCALL  pulu    b
        addb    #2
        ldx     b,s     ; TODO banking
        bra     opCALLb
opCALLr ldx     <R0lo
opCALLb pshs    d,u
        leau    ,x      ; TODO banking
        pulu    pc
opCALLm leax    2,u     ; TODO load B with curr BANK
        pshs    d,x
        ldu     ,u
        pulu    pc


* jump
* ====
*
* JRA: "ldu ,u" reloads U straight from the stream (the operand IS
* the new instruction pointer). JRN: "pulu y,pc" discards the target
* operand and dispatches - the not-taken tail shared by all JCC.
* opJGT/opJLE need bgt (not bpl) exactly like opSGT/opSLE above.
*
opJNE   ldd     <R0lo
        bne     opJRA
        ldd     <R0hi
        bne     opJRA
        pulu    y,pc

opJEQ   ldd     <R0lo
        beq     opJEQa
opJNX   pulu    y,pc
opJEQa  ldd     <R0hi
        bne     opJNX

opJRA   ldu     ,u      ; TODO banking
        pulu    pc

opJGE   lda     <R0hi
        bpl     opJRA
        pulu    d,pc    ; D = trash address

opJLT   lda     <R0hi
        bmi     opJRA
        pulu    d,pc

opJGT   ldd     <R0hi
        bmi     opJNX
        bgt     opJRA
        ldd     <R0lo
        bne     opJRA
        pulu    y,pc

opJLE   ldd     <R0hi
        bmi     opJRA
        bgt     opJNX
        ldd     <R0lo
        beq     opJRA
        pulu    y,pc

* arith
* =====
*
* 32-bit add/sub in two halves on the DP page; C carries the
* cross-word carry/borrow (ldd preserves it). opADD: the +1 carry
* propagation is folded into the high operand BEFORE the add, and
* "beq" skips the whole high add when it is a no-op (the common
* small-constant case: high word $0000).

opADDi  leay    ,u
        leau    6,u
        ldx     -2,u
        bra     opADDa

opADD   pulu    b,x
        leay    b,s
opADDa  ldd     <R0lo
        addd    2,y
        std     <R0lo
        ldd     ,y
        bcc     opADDd
        adcb    <R0hi+1
        adca    <R0hi
        std     <R0hi
opADDc  jmp     ,x
opADDd  beq     opADDc
        addd    <R0hi
        std     <R0hi
        jmp     ,x      

opADD2  pulu    d
        leax    a,s
        leay    b,s
        ldd     2,x
        addd    2,y
        std     <R0lo
        ldd     ,x
        adcb    1,y
        adca    ,y
        std     <R0hi
        pulu    pc

opSUB2  pulu    d
        leax    a,s
        leay    b,s
        ldd     2,x
        subd    2,y
        std     <R0lo
        ldd     ,x
        sbcb    1,y
        sbca    ,y
        std     <R0hi
        pulu    pc


opSUB   pulu    b,x
        leay    b,s
        bra     opSUBa
opSUBi  leay    ,u
        leau    6,u
        ldx     -2,u
opSUBa  ldd     <R0lo
        subd    2,y
        std     <R0lo
        ldd     <R0hi
        sbcb    1,y
        sbca    ,y
        std     <R0hi
        jmp     ,x

opLOG   macro
op\02   pulu    d
        leax    a,s
        leay    b,s
        ldd     2,x
        \0B     3,y
        \0A     2,y
        std     <R0lo
        ldd     ,x
op\0a   \0B     1,y
        \0A     ,y
        std     <R0hi
        pulu    pc

op\0i   leay    ,u
        leau    4,u
        bra     op\0b
op\0    pulu    b
        leay    b,s
op\0b   ldd     <R0lo
        \0B     3,y
        \0A     2,y
        std     <R0lo
        ldd     <R0hi
        bra     op\0a
        endm

        opLOG   AND
        opLOG   OR
        opLOG   EOR

* 16x16 multiply, full 32-bit result: diagonal products (33, 22)
* into both words, cross products (23, 32) added into bytes 1..2
* with carry into R0[0]. PREREQUISITE: both HIGH words must be zero
* - guaranteed by the only call site (opMUL1 tests both words
* first); products 13/31 and low halves of 03/12/21/30 are absent.

opMUL16 lda     3,x
        ldb     3,y
        mul
        std     <R0lo
        lda     2,x
        ldb     2,y
        mul
        std     <R0hi
        lda     2,x
        beq     opMULe
        ldb     3,y
        mul
        addb    <R0lo
        stb     <R0lo
        adca    <R0hi+1
        sta     <R0hi+1
        bcc     opMULe
        inc     <R0hi
opMULe  ldb     2,y
        beq     opMULf
        lda     3,x
        mul
        addb    <R0lo
        stb     <R0lo
        adca    <R0hi+1
        sta     <R0hi+1
        bcc     opMULf
        inc     <R0hi
opMULf  pulu    pc

opMUL2  pulu    d
        leax    a,s
        leay    b,s
        bra     opMUL1
opMULi  leay    ,u
        leau    4,u
        bra     opMUL0
opMUL   pulu    b
        leay    b,s
opMUL0  ldd     <R0lo
        std     <R1+2
        ldd     <R0hi
        std     <R1
        ldx     #R1
opMUL1  ldd     ,x
        bne     opMUL3
        ldd     ,y
        beq     opMUL16
        ldb     1,x

*        0123
*        0123
*
*        33*
*      23
*      32
*    13*
*    22
*    31
*  03
*  12
*  21
*  30

CROSSa  macro
        ifeq    FATMUL
        ldd     #\0*256+\1
        bsr     opMULa
        else
        lda     \0,x
        ldb     \1,y
        mul
        addb    <R0lo
        stb     <R0lo
        adca    <R0hi+1
        sta     <R0hi+1
        bcc     opMUL\0\1
        inc     <R0hi
opMUL\0\1
        endc
        endm

CROSSb  macro
        ifeq    FATMUL
        ldd     #\0*256+\1
        bsr     opMULb
        else
        lda     \0,x
        ldb     \1,y
        mul
        addd    <R0hi
        std     <R0hi
        endc
        endm

CROSSc  macro
        ifeq    FATMUL
        ldd     #\0*256+\1
        bsr     opMULc
        else
        lda     \0,x
        ldb     \1,y
        mul
        addb    <R0hi
        stb     <R0hi
        endc
        endm

opMUL3  lda     3,y
        mul
        std     <R0hi

        lda     3,y
        ldb     3,x
        mul
        std     <R0lo

        CROSSa  3,2
        CROSSa  2,3

        CROSSb  2,2
        CROSSb  3,1

        CROSSc  0,3
        CROSSc  1,2
        CROSSc  2,1
        CROSSc  3,0
        pulu    pc

        ifeq    FATMUL
opMULa  lda     a,x
        ldb     b,y
        mul
        addb    <R0lo
        stb     <R0lo
        adca    <R0hi+1
        sta     <R0hi+1
        bcc     opMULd
        inc     <R0hi
opMULd  rts

opMULb  lda     a,x
        ldb     b,y
        mul
        addd    <R0hi
        std     <R0hi
        rts

opMULc  lda     a,x
        ldb     b,y
        mul
        addb    <R0hi
        stb     <R0hi
        rts
        endc
* C99 truncating semantics: save both signs on stack, make operands
* positive (opNEG), run the shared opUDIVy, reapply signs. MOD
* negates the remainder with the DIVIDEND's sign only (C99 %).

opDIV2  pulu    d
        leax    a,s
        leay    b,s
        ldd     ,x
        std     <R0hi
        ldd     2,x
        std     <R0lo
        bra     opDIVa
opDIVi  leay    ,u
        leau    4,u
        bra     opDIVa
opDIV   pulu    b
        leay    b,s
opDIVa  ldb     ,y
        stb     ,-s
        bpl     opDIVb
        jsr     <NEG_
        jsr     <NEG_Y
opDIVb  ldb     <R0hi
        stb     ,-s
        bpl     opDIVc
        jsr     <NEG_
opDIVc  jsr     <UDIV_Y
        rol     <R0lo+1
        rol     <R0lo
        ldd     <R0hi
        rolb
        rola
        comb
        coma
        std     <R0hi
        com     <R0lo
        com     <R0lo+1
        ldb     ,s+
        bpl     opDIVd
        jsr     <NEG_
opDIVd  ldb     ,s+
        bpl     opDIVe
        jsr     <NEG_Y
opDIVe  pulu    pc

opMOD2  pulu    d
        leay    b,s
        leax    a,s
        ldd     ,x
        std     <R0hi
        ldd     2,x
        std     <R0lo
        bra     opMODa
opMODi  leay    ,u
        leau    4,u
        bra     opMODa
opMOD   pulu    d
        leay    b,s
opMODa  ldb     <R0hi   ; real  work starts here
        stb     ,-s     ; save  R0 sign
        bpl     opMODb
        jsr     <NEG_   ; make it positive
opMODb  ldb     ,y
        stb     ,-s     ; save "y" sign
        bpl     opMODc
        jsr     <NEG_Y  ; make "y" positive
opMODc  jsr     <UDIV_Y
        ldd     <R1     ; move remainder to R0
        std     <R0hi
        ldd     <R1+2
        std     <R0lo
        ldb     ,s+     ; restore "y"  sign
        bpl     opMODd
        jsr     <NEG_Y
opMODd  ldb     ,s+     ; get initial sign of R0
        bpl     opMODe
        jsr     <NEG_   ; make (R0%y)of the samesign as R0
opMODe  pulu    pc

opUDIV2 pulu    d
        leax    a,s
        leay    b,s
        ldd     ,x
        std     <R0hi
        ldd     2,x
        std     <R0lo
        bra     opUDIVa
opUDIVi leay    ,u
        leau    4,u
        bra     opUDIVa
opUDIV  pulu    b
        leay    b,s
opUDIVa jsr     <UDIV_Y
        rol     <R0lo+1
        rol     <R0lo
        ldd     <R0hi
        rolb
        rola
        comb
        coma
        std     <R0hi
        com     <R0lo+1
        com     <R0lo
        pulu    pc

opUMOD2 pulu    d
        leay    b,s
        leax    a,s
        ldd     ,x
        std     <R0hi
        ldd     2,x
        std     <R0lo
        bra     opUMODa
opUMODi leay    ,u
        leau    4,u
        bra     opUMODa
opUMOD  pulu    b
        leay    b,s
opUMODa jsr     <UDIV_Y
        ldd     <R1     ; move remainder to R0
        std     <R0hi
        ldd     <R1+2
        std     <R0lo
        pulu    pc

* shift
* =====
*
* Shift amount = low BYTE of the slot (read in place via "ldb b,s" -
* B-offset indexed, no leax needed). Same SKIP2_X trick as the EXT
* family: the fall-through absorbs opSHLi's redundant "pulu d,y".
* Shift itself: binary decomposition - lsr <R1 emits amount bits
* LSB-first into C, each set bit applies the pre-unrolled partial
* shift. Shortcut when one 16-bit half of R0 is zero.

lslR0   macro
        lslb
        rola
        rol     <R0hi+1
        rol     <R0hi
        endm

lsrR0   macro
        lsra
        rorb
        ror     <R0lo
        ror     <R0lo+1
        endm

asrR0   macro
        asra
        rorb
        ror     <R0lo
        ror     <R0lo+1
        endm


opSHL   pulu    b,y
        addb    #3
        LDB     b,s
        SKIP2_X
opSHLi  pulu    b,y
        stb     <R1
        ldd     <R0lo
        beq     opSHL_half
        lsr     <R1
        bcc     opSHL_2
        lslR0
opSHL_2 lsr     <R1
        bcc     opSHL_4
        lslR0
        lslR0
opSHL_4 lsr     <R1
        bcc     opSHL_8
        lslR0
        lslR0
        lslR0
        lslR0
opSHL_8 std     <R0lo
        lsr     <R1
        bcc     opSHL_16
        ldb     <R0lo
        lda     <R0hi+1
        std     <R0hi
        lda     <R0lo+1
        clrb
        std     <R0lo
opSHL_16
        lsr     <R1
        bcc     opSHL_32
        std     <R0hi
        ldd     #0
        std     <R0lo
opSHL_32
        jmp     ,y

opSHL_half
        ldd     <R0hi
        lsr     <R1
        bcc     opSHL_half2
        lslb
        rola
opSHL_half2
        lsr     <R1
        bcc     opSHL_half4
        lslb
        rola
        lslb
        rola
opSHL_half4
        lsr     <R1
        bcc     opSHL_half8
        lslb
        rola
        lslb
        rola
        lslb
        rola
        lslb
        rola
opSHL_half8
        lsr     <R1
        bcc     opSHL_half16
        tfr     b,a
        clrb
opSHL_half16
        lsr     <R1
        bcc     opSHL_half32
        ldd     #0
opSHL_half32
        std     <R0hi
        jmp     ,y

opSHR   pulu    b,y
        addb    #3
        ldb     b,s
        SKIP2_X
opSHRi  pulu    b,y
        stb     <R1
        ldd     <R0hi
        beq     opSHR_half
        lsr     <R1
        bcc     opSHR_2
        lsrR0
opSHR_2 lsr     <R1
        bcc     opSHR_4
        lsrR0
        lsrR0
opSHR_4 lsr     <R1
        bcc     opSHR_8
        lsrR0
        lsrR0
        lsrR0
        lsrR0
opSHR_8 std     <R0hi
        lsr     <R1
        bcc     opSHR_16
        ldb     <R0lo
        lda     <R0hi+1
        std     <R0lo
        ldb     <R0hi
        clra
        std     <R0hi
opSHR_16
        lsr     <R1
        bcc     opSHR_32
        std     <R0lo
opSHR_0 ldd     #0
        std     <R0hi
opSHR_32
        jmp     ,y

opSHR_half
        ldd     <R0lo
        lsr     <R1
        bcc     opSHR_half2
        lsra
        rorb
opSHR_half2
        lsr     <R1
        bcc     opSHR_half4
        lsra
        rorb
        lsra
        rorb
opSHR_half4
        lsr     <R1
        bcc     opSHR_half8
        lsra
        rorb
        lsra
        rorb
        lsra
        rorb
        lsra
        rorb
opSHR_half8
        lsr     <R1
        bcc     opSHR_half16
        tfr     a,b
        clra
opSHR_half16
        lsr     <R1
        bcc     opSHR_half32
        ldd     #0
opSHR_half32
        std     <R0lo
        jmp     ,y

opSAR   pulu    b,y
        addb    #3
        LDB     b,s
        SKIP2_X
opSARi  pulu    b,y
        stb     <R1
        ldd     <R0hi
        beq     opSHR_half
        lsr     <R1
        bcc     opSAR_2
        asrR0
opSAR_2 lsr     <R1
        bcc     opSAR_4
        asrR0
        asrR0
opSAR_4 lsr     <R1
        bcc     opSAR_8
        asrR0
        asrR0
        asrR0
        asrR0
opSAR_8 std     <R0hi
        lsr     <R1
        bcc     opSAR_16
        ldb     <R0lo
        lda     <R0hi+1
        std     <R0lo
        ldb     <R0hi
        sex
        std     <R0hi
opSAR_16
        lsr     <R1
        bcc     opSAR_32
        std     <R0lo
        lbpl    opSHR_0
        ldd     #-1
        std     <R0hi
opSAR_32
        jmp     ,y


        ifne    FPU
* floating point
FACEXP  equ     $614E
FACHO   equ     FACEXP+1
FACSGN  equ     $6156

ARGEXP  equ     $6159
ARGHO   equ     ARGEXP+1
ARGSGN  equ     $6161

opFMOV  ldx     #FACSGN
        ldd     FACEXP-FACSGN,X
        std     ARGEXP-FACSGN,X
        ldd     2+FACEXP-FACSGN,X
        std     2+ARGEXP-FACSGN,X
        ldb     FACSGN-FACSGN,X
        stb     ARGSGN-FACSGN,X
        pulu    pc

opLDG4m pulu    y
        bra     opLDGa
opLDGi  leay    ,u
        leau    4,u
        bra     opLDGa
opLDG   pulu    d
        leay    b,s
opLDGa  ldx     #ARGEXP
        bra     opLDFb

opLDF4m pulu    y
        bra     opLDFa
opLDFi  leay    ,u
        leau    4,u
        bra     opLDFa
opLDF4  pulu    d
        leay    b,s
opLDFa  ldx     #FACEXP

opLDFb  ldd     ,y
        sta     FACSGN-FACEXP,x
        lslb
        rola
        beq     opLDFz
        adda    #2      ; correct bias
        beq     opLDFw
        sta     FACEXP-FACEXP,x
        coma
        rorb            ; set b7
        stb     FACHO-FACEXP,x
        ldd     2,y
        std     1+FACHO-FACEXP,x
        pulu    pc

opLDFw  ldd     #$FFFF          ; maxfloat
        std     FACEXP-FACEXP,x
        std     2+FACEXP-FACEXP,x
        pulu    pc

        clra                    ; zero: FACEXP=0 is the ROM zero marker
opLDFz  sta     FACEXP-FACEXP,x ; (SGN at $12A1 tests FACEXP first; a
        sta     FACHO-FACEXP,x  ; stale exponent reads as non-zero!)
        sta     FACSGN-FACEXP,x
        pulu    pc

opSTF4m pulu    y
        bra     opSTF4a
opSTF4  pulu    d
        leay    b,s
opSTF4a ldx     #FACEXP
        ldd     FACEXP-FACEXP,x
        tstb
        beq     opSTFz+1          ; FACHO==0 -> IEEE +0.0 (the ONLY reliable test)
        suba    #2
        bcs     opSTFz            ; FACEXP was 1 -> underflow, flush to zero
        lslb                      ; B<<=1, drop explicit leading bit into carry (discard)
        lsra                      ; A>>=1, carry_out = ieee exponent's bit0
        rorb                      ; carry_in -> B bit7 : B = byte1
        std     ,y
        lda     FACSGN-FACEXP,x
        anda    #%10000000                ; isolate sign bit
        ora     ,y                ; A |= sign (A's bit7 is 0 after lsra, safe)
        sta     ,y                ; byte0 done
        ldd     1+FACHO-FACEXP,x
        std     2,y               ; bytes 2,3: straight copy
        pulu    pc

opSTFz  clrb
        clra
        std     ,y
        std     2,y
        pulu    pc

opLDG8m pulu    y
        bra     opLDG8a
opLDG8  pulu    d
        leay    b,s
opLDG8a ldx     #ARGEXP
        bra     opLDF8c

opLDF8m pulu    y
        bra     opLDF8b
opLDF8  pulu    d
        leay    b,s
opLDF8b ldx     #FACEXP

opLDF8c ldd     ,y
        sta     FACSGN-FACEXP,x
        anda    #%01111111
        andb    #%11110000
        subd    #0
        beq     opLDFz
        lsra
        rorb
        lsra
        rorb
        lsra
        rorb
        lsra
        rorb
        subd    #1023-128       ;  bias 127
        ble     opLDFz-1
        tsta
        bne     opLDFw
        stb     FACEXP-FACEXP,x

        ldd     3,y
        std     2+FACHO-FACEXP,x
        ldd     1,y
        anda    #%00001111
        ora     #%00010000
opLDF8d lsl     3+FACHO-FACEXP,x
        rol     2+FACHO-FACEXP,x
        rolb
        rola
        bpl     opLDF8d
        std     FACHO-FACEXP,x
        pulu    pc

opSTF8m pulu    y
        bra     opSTF8e
opSTF8  pulu    d
        leay    b,s
opSTF8e ldx     #FACEXP
        clra
        ldb     FACHO-FACEXP,x
        bne     opSTF8f
        std     ,y              ; FACHO==0 -> IEEE double +0.0
        std     2,y
        std     4,y
        std     6,y
        pulu    pc
opSTF8f clrb
        std     6,y
        std     4,y

        ldb     FACEXP-FACEXP,x
        addd    #1023-128       ; D = ieee_biased_exp (11 bits, max 1149, safe)
        lslb                    ; A=exp[10:4], B=exp[3:0]000
        rola
        lslb
        rola
        lslb
        rola
        lslb
        rola
        std     ,y
        lda     #%10000000
        anda    FACSGN-FACEXP,x ; isolate sign
        ora     ,y              ; inject
        sta     ,y              ; store

        lda     2+FACHO-FACEXP,x
        sta     3,y
        ldd     FACHO-FACEXP,x
opSTF8g lsra
        rorb
        ror     3,y
        ror     4,y
        bita    #%11100000
        bne     opSTF8g
        anda    #%00001111
        ora     1,y
        std     1,y
        pulu    pc

* slot-indirect float loads/stores (v8.35.8): the pointer lives in a
* stack slot, at slot+2 (the R0lo half of a spilled R0 - same "addb #2
* / ldx b,s" convention as opLD2/opST2). The handler pulls b = slot
* offset and y = next handler (3 bytes, like the int family), then
* pshu y re-arms the stream so the shared tails' "pulu pc" resumes. The pshu y must come BEFORE "ldy b,s" clobbers y with the
 * pointer: the tails' pulu pc resumes from the pushed word, so
 * pushing after would resume at the pointer itself (executing the
 * store target as code - found via TOJE trace on fprobe).
opLDF4i pulu    b,y
        pshu    y
        addb    #2
        ldy     b,s
        jmp     >opLDFa
opLDG4i pulu    b,y
        pshu    y
        addb    #2
        ldy     b,s
        jmp     >opLDGa
opSTF4i pulu    b,y
        pshu    y
        addb    #2
        ldy     b,s
        jmp     >opSTF4a
opLDF8i pulu    b,y
        pshu    y
        addb    #2
        ldy     b,s
        jmp     >opLDF8b
opLDG8i pulu    b,y
        pshu    y
        addb    #2
        ldy     b,s
        jmp     >opLDG8a
opSTF8i pulu    b,y
        pshu    y
        addb    #2
        ldy     b,s
        jmp     >opSTF8e

* FPU arithmetic. EXTRAMON routines, called through EXTRA ($EC0C).
* Conventions CONFIRMED against BASIC 512 ROM + EXTRAMON manual:
*   - ZERO  = FACEXP==0. The ROM SGN routine ($12A1) does
*             "LDB FACEXP; BEQ -> 0" and never reads FACSGN in that
*             case. MULTGO's dispatch target ($0FDC) BEQs on the same
*             exponent load and RTSes immediately when FAC is zero.
*   - SIGN  = FACSGN bit7, only meaningful when FACEXP!=0.
*   - ARG is the LEFT operand (manual: SUBGO FAC = ARG - FAC, DIVGO
*             FAC = ARG / FAC; trace-verified: BASIC's MOVAF pushes
*             the FIRST operand into ARG and keeps the second in FAC).
*             This matches the to8-gen.c ISA "F = G op F" DIRECTLY -
*             no operand swap needed for any of the four operations.
*
* ISA (to8-gen.c): FADD F=G+F, FSUB F=G-F, FMUL F=G*F, FDIV F=G/F,
* result always in F (=FAC).

* The ROM binary ops CLOBBER ARG (empirically verified, TOJE trace +
* patch tests at the LDB immediate): ADDGO overwrites ARG when the
* exponents differ (in-place alignment shift), SUBGO and DIVGO even
* with equal exponents, SQR uses ARG as scratch. MULTGO/NEGGO/FCMP
* stayed intact on the tested pairs, but the ROM nowhere documents
* any preservation guarantee, and ADDGO's value-dependent clobber is
* exactly the class of silent breakage the codegen cannot model on
* anecdotes. So the VM owns the contract: all four binary ops below
* save/restore the full 5-byte ARG (EXP:HO:MO:LO + SGN) around the
* EXTRA call. Storage = the S stack (pshs/puls): no scratch RAM, no
* register liveness assumptions (R1 stays untouched). Cost ~65 cycles
* on ops that already spend ~830 in the ROM.
opFADD  ldb     #54             ; EXTRA ADDGO: FAC = FAC + ARG (commut.)
        jmp     >FLTOP

opFSUB  ldb     #55             ; EXTRA SUBGO: FAC = ARG - FAC = G - F
        jmp     >FLTOP

opFMUL  ldb     #56             ; EXTRA MULTGO: FAC = ARG * FAC = G * F
        jmp     >FLTOP

opFDIV  ldb     #57             ; EXTRA DIVGO: FAC = ARG / FAC = G / F
        jmp     >FLTOP

* Shared tail: B holds the EXTRA routine number on entry (ldx/ldy/
* lda/pshs do not touch B; the ROM preserves X,Y but may clobber A
* and always returns B = error code - irrelevant here).
FLTOP   ldx     ARGEXP          ; X = ARGEXP:ARGHO
        ldy     ARGHO+1         ; Y = ARGMO:ARGLO
        lda     ARGSGN          ; A = sign byte
        pshs    a,x,y           ; save the 5-byte ARG contract on S
        jsr     >EXTRA
        puls    a,x,y
        sta     ARGSGN
        stx     ARGEXP
        sty     ARGHO+1
        pulu    pc

* FSCALEi: F = F * 2^n, n = signed immediate byte. Add n to the biased
* exponent; result <=0 -> underflow (flush to zero), >255 -> saturate.
opFSCALEi
        pulu    b,y             ; B = n, Y = return
        lda     FACEXP
        tstb
        bpl     opFSCp          ; n >= 0: plain add, C catches >255
        negb                    ; n < 0: A = FACEXP - |n|; borrow = underflow
        pshs    b
        suba    ,s+
        bcs     opFSCz
        sta     FACEXP
        jmp     ,y
opFSCp  pshs    b               ; c6809 lacks ABA: A = A + B
        adda    ,s+
        bcs     opFSCmax
        sta     FACEXP
        jmp     ,y
opFSCz  clra                    ; underflow -> zero (FACEXP=0 = ROM marker)
        sta     FACEXP
        sta     FACHO
        sta     FACSGN
        jmp     ,y
opFSCmax
        lda     #255
        sta     FACEXP
        jmp     ,y

* FCMP: R0 = sign(G - F); F and G both survive, NOTHING is written.
* Direct lexicographic compare, modeled on BASIC 512's own FCOMP
* ($12DF, traced via "PRINT 1.1>2.2"): no arithmetic - zero test,
* signs, exponent, then mantissa bytes. ~25 cycles on the hot path
* vs ~8800 for a SUBGO round-trip. Zero = exponent 0 (a zero F loses
* any exponent compare, so only the zero-vs-zero case needs care).
opFCMP  lda     FACEXP          ; F == 0? (lda, not tst: RMW = +2 cycles,
        bne     opFCMP1         ;  same N/Z flags, A dead here anyway)
        ldb     ARGEXP          ; G == 0 too -> equal
        beq     jpLDi0
        ldb     ARGSGN          ; G<0 -> G-F<0 -> -1 ; G>0 -> +1
        bmi     jpLDim1
        bra     jpLDi1
opFCMP1 ldb     ARGEXP          ; G == 0 (F!=0): G-F = -F
        bne     opFCMP2
        ldb     FACSGN
        bmi     jpLDi1
        bra     jpLDim1
opFCMP2 lda     FACSGN
        eora    ARGSGN          ; bit7 = signs differ?
        bmi     opFCMP3
        lda     FACEXP          ; same sign: magnitude order decides
        cmpa    ARGEXP
        bhi     opFCMPg
        blo     opFCMPl
        lda     FACHO           ; equal exponents: mantissa, MSB first
        cmpa    ARGHO
        bne     opFCMPc
        lda     FACHO+1
        cmpa    ARGHO+1
        bne     opFCMPc
        lda     FACHO+2
        cmpa    ARGHO+2
        bne     opFCMPc
        bra     jpLDi0          ; identical magnitudes -> equal
opFCMPc bhi     opFCMPg
        bra     opFCMPl
* opLDi_1/opLDi_m1 are out of short-branch range from here: branch to
* these local trampolines, which take the extended jump.
opFCMPg lda     FACSGN          ; |F| > |G|: F>0 -> F>G -> -1 ; F<0 -> +1
        bmi     jpLDi1
        bra     jpLDim1
opFCMPl lda     FACSGN          ; |F| < |G|: F>0 -> F<G -> +1 ; F<0 -> -1
        bmi     jpLDim1
        bra     jpLDi1
opFCMP3 lda     FACSGN          ; opposite signs: F's sign decides
        bmi     jpLDi1          ; F<0 -> F<G -> +1
jpLDim1 jmp     <opLDi_m1       ; F>0 -> F>G -> -1
jpLDi0  jmp     <opLDi_0
jpLDi1  jmp     <opLDi_1

* FTOI: R0 = (int32)FAC, C99 truncation toward zero. Pure 6809: the
* EXTRAMON FIXER only knows 16-bit BASIC ints, not our 32-bit R0.
* value = mantissa24 * 2^(FACEXP-152) (24-bit explicit-1 mantissa);
* shift it into place, cap the count, apply the sign at the end.
 * R0 is preloaded mantissa24 << 8 (bytes HO,MO,LO,00), so the
 * exponent offset is 160 (= 152 + 8), the mirror of opITOF's
 * "subb #160". Was #152: every (int)float came out 256x too big
 * ((int)2.7f -> 691, (int)3.7f -> 947; caught on TOJE, alignbug
 * ftoint.c, after gen_cvt_ftoi finally made float->int casts
 * executable at all).
opFTOI  lda     FACEXP
        bne     opFTOI1
        clrb                    ; FACEXP==0 -> 0 (ROM zero marker)
        std     <R0lo
        std     <R0hi
        pulu    pc
opFTOI1 ldd     FACHO           ; 24-bit mantissa into R0 = $00mm:mm:m0
        std     <R0hi
        lda     FACHO+2
        clrb
        std     <R0lo
        lda     FACEXP
        suba    #160            ; A = k (signed); R0 = mantissa24 << 8
        bpl     opFTOIl
        nega                    ; right shift by -k (1..24; cap at 32)
        cmpa    #32
        bls     opFTOIr
        lda     #32
opFTOIr lsr     <R0hi           ; LOGICAL right: mantissa is unsigned
        ror     <R0hi+1
        ror     <R0lo
        ror     <R0lo+1
        deca
        bne     opFTOIr
        bra     opFTOIs
opFTOIl cmpa    #31             ; left shift by k (cap: C UB anyway)
        bls     opFTOIlp
        lda     #31
opFTOIlp
        asl     <R0lo+1
        rol     <R0lo
        rol     <R0hi+1
        rol     <R0hi
        deca
        bne     opFTOIlp
opFTOIs lda     FACSGN          ; sign only now (magnitude is unsigned)
        bpl     opFTOId
        jsr     <NEG_
opFTOId pulu    pc

* ITOF: F0 = (float)R0 (signed int32 -> FAC), round to nearest.
* Normalize |R0| until bit31 set (count b), then
*   FACEXP  = 160 - b           (value = mantissa * 2^(FACEXP-152))
*   mantissa = top 24 bits, rounded on the dropped byte.
opITOF  lda     <R0hi
        bpl     opITOFp
        anda    #$80            ; sign byte: $80 (opLDFb convention), not $FF
        sta     FACSGN
        jsr     <NEG_           ; R0 = |R0|
        bra     opITOFn
opITOFp clra
        sta     FACSGN
opITOFn ldd     <R0hi
        bne     opITOFs
        ldd     <R0lo
        bne     opITOFs
        clra                    ; R0==0 -> F0 = 0 (FACEXP=0 ROM marker)
        sta     FACEXP
        sta     FACHO
        pulu    pc
opITOFs clrb                    ; shift count
opITOFz lda     <R0hi
        bmi     opITOFe         ; bit31 set: normalized
        asl     <R0lo+1
        rol     <R0lo
        rol     <R0hi+1
        rol     <R0hi
        incb
        bra     opITOFz
opITOFe subb    #160            ; b = b - 160 ...
        negb                    ; ... then negate: b = 160 - shift count
        stb     FACEXP
        lda     <R0lo+1         ; dropped byte -> round to nearest
        anda    #$80
        beq     opITOFm
        inc     <R0lo           ; +1 on the 24-bit mantissa
        bne     opITOFm
        inc     <R0hi+1
        bne     opITOFm
        inc     <R0hi
        bne     opITOFm
        ldd     #$8000          ; mantissa hit $1000000: renormalize
        std     <R0hi
        inc     FACEXP
opITOFm lda     <R0hi           ; FACHO..+2 = top 24 bits
        sta     FACHO
        lda     <R0hi+1
        sta     FACHO+1
        lda     <R0lo
        sta     FACHO+2
        pulu    pc

* ITOG: G0 = (float)R0 (signed int32 -> ARG), round to nearest.
* Same conversion as ITOF, result in ARG instead of FAC.
opITOG  lda     <R0hi
        bpl     opITOGp
        anda    #$80            ; sign byte: $80 (opLDFb convention), not $FF
        sta     ARGSGN
        jsr     <NEG_           ; R0 = |R0|
        bra     opITOGn
opITOGp clra
        sta     ARGSGN
opITOGn ldd     <R0hi
        bne     opITOGs
        ldd     <R0lo
        bne     opITOGs
        clra                    ; R0==0 -> G0 = 0 (ARGEXP=0 ROM marker)
        sta     ARGEXP
        sta     ARGHO
        pulu    pc
opITOGs clrb                    ; shift count
opITOGz lda     <R0hi
        bmi     opITOGe         ; bit31 set: normalized
        asl     <R0lo+1
        rol     <R0lo
        rol     <R0hi+1
        rol     <R0hi
        incb
        bra     opITOGz
opITOGe subb    #160            ; b = b - 160 ...
        negb                    ; ... then negate: b = 160 - shift count
        stb     ARGEXP
        lda     <R0lo+1         ; dropped byte -> round to nearest
        anda    #$80
        beq     opITOGm
        inc     <R0lo           ; +1 on the 24-bit mantissa
        bne     opITOGm
        inc     <R0hi+1
        bne     opITOGm
        inc     <R0hi
        bne     opITOGm
        ldd     #$8000          ; mantissa hit $1000000: renormalize
        std     <R0hi
        inc     ARGEXP
opITOGm lda     <R0hi           ; ARGHO..+2 = top 24 bits
        sta     ARGHO
        lda     <R0hi+1
        sta     ARGHO+1
        lda     <R0lo
        sta     ARGHO+2
        pulu    pc

* operand-less zero loads: F = 0.0 / G = 0.0. FACEXP=0 is the marker;
* FACHO/FACSGN cleared too for a clean canonical +0.0.
opLDFi_0
        clra
        sta     FACEXP
        sta     FACHO
        sta     FACSGN
        pulu    pc
opLDGi_0
        clra
        sta     ARGEXP
        sta     ARGHO
        sta     ARGSGN
        pulu    pc

        endc

        echo    VM    size = &(*-init) bytes

* crt0: saves regs, setdp, self-modifying "sts __exit+2" patches the
* return address; EXTRAMON cold-reset + VALTYP/DBLFLG init when FPU.
* Timer: the 10Hz IRQ vector is retargeted to interCLK (CLK = 4-byte
* 1/10s counter); startCLK/stopCLK patch their own orcc/andcc
* immediates to restore exactly the previous IRQ state. opLDCLK
* reads CLK atomically under orcc #$50.

crt0    pshs    d,x,y,u,dp,cc
        ldd     #R0hi&$FF00
        tfr     a,dp
        sts     __exit+2

        clra
        std     CLK     ; clear clock
        std     CLK+1
        tfr     d,x     ; clear ac,av
        pshs    d,x
        pshs    d,x
        ldx     #__exit-2
        pshs    d,x     ; return to __exit

        ifne    FPU
        lda     MODELE
        bne     *+5
        jsr     >EXTRA  ; cold reset of EXTRAMON

        ldd     #4
        sta     >DBLFLG
        stb     >VALTYP
        endc

        bsr     startCLK

        ldu     #_main  ; jmp to main
        pulu    pc
        fdb     __exit
__exit  lds     #0
        bsr     stopCLK
        puls    d,x,y,u,dp,cc,pc

***************************************
* Timer
***************************************
TIMEPT   EQU   $6027
STATUS   EQU   $6019
IRQPT    EQU   $6021
KBIN     EQU   $E830

CLK     FDB     0,0     ; clock register (1/10 sec)

stopCLK orcc    #$50
        ldx     #STATUS
        ldb     ,x
        andb    #%11011111
stopCL1 orb     #0
        stb     ,x
stopCL2 ldd     #0
        std     TIMEPT-STATUS,x
        tfr     cc,b
        andb    #$AF
stopCL3 orb     #0
        tfr     b,cc
        rts

startCLK
        ldx     #STATUS

        ldd     TIMEPT-STATUS,x
        std     stopCL2+1

        ldd     #interCLK
        std     TIMEPT-STATUS,x

        tfr     cc,b
        andb    #$50
        stb     stopCL3+1

        orcc    #$50
        ldb     ,x
        andb    #$20
        stb     stopCL1+1
        ldb     ,x
        orb     #$20
        stb     ,x

        andcc   #$AF
        rts

interCLK
        inc     CLK+3
        bne     interCLK0
        inc     CLK+2
        bne     interCLK0
        inc     CLK+1
        bne     interCLK0
        inc     CLK
interCLK0
        ldx     __clkPtr+2
        beq     interCLK2

        lda     #R0hi/256
        tfr     a,dp

        ldx     ARGEXP          ; saves ARG
        ldy     FACEXP
        ldu     ARGHO+1
        ldd     FACHO+1
        pshs    d,x,y,u

        ldx     <R0hi
        ldu     <R0lo
        lda     ARGSGN
        ldb     FACSGN
        pshs    d,x,u

        ldd     <R1             ; save R1 (UDIV/UMOD scratch)
        ldx     <R1+2
        pshs    d,x

        ldx     #interCLK1-2
        pshs    d,x
        ldu     __clkPtr+2
        pulu    pc
        fdb     interCLK1
interCLK1
        puls    d,x
        std     <R1
        stx     <R1+2
        puls    d,x,u
        stb     FACSGN
        sta     ARGSGN
        stu     <R0lo
        stx     <R0hi
        puls    d,x,y,u
        std     FACHO+1
        stu     ARGHO+1
        sty     FACEXP
        stx     ARGEXP
interCLK2
        jmp     KBIN

__clkPtr
        fdb     0,0

opLDCLK pshs    cc
        orcc    #$50
        ldd     CLK
        ldx     CLK+2
        puls    cc
        std     <R0hi
        stx     <R0lo
        pulu    pc

        echo    CRT0  size = &(*-crt0) bytes

*************************************************************************
* macros
*************************************************************************

* load
LDi_0   macro
        fdb     opLDi_0
        endm
LDi_1   macro
        fdb     opLDi_1
        endm
LDi_m1  macro
        fdb     opLDi_m1
        endm
LDi     macro
        fdb     opLDi,\0,\1
        endm
LEA     macro
        fdb     opLEA
        fcb     \0
        endm
MOV     macro
        fdb     opMOV
        fcb     \0,\1
        endm
LD      macro
        fdb     opLD
        fcb     \0
        endm
LD1     macro
        fdb     opLD1
        fcb     \0+2
        endm
LD2     macro
        fdb     opLD2
        fcb     \0
        endm
LD4     macro
        fdb     opLD4
        fcb     \0
        endm
LD1r    macro
        fdb     opLD1r
        endm
LD2r    macro
        fdb     opLD2r
        endm
LD4r    macro
        fdb     opLD4r
        endm
LD1m    macro
        fdb     opLD1m,\1
        endm
LD2m    macro
        fdb     opLD2m,\1
        endm
LD4m    macro
        fdb     opLD4m,\1
        endm

LDu1    macro
        fdb     opLDu1
        fcb     \0+2
        endm
LDu2    macro
        fdb     opLDu2
        fcb     \0
        endm
LDu1r   macro
        fdb     opLDu1r
        endm
LDu2r   macro
        fdb     opLDu2r
        endm
LDu1m   macro
        fdb     opLDu1m,\1
        endm
LDu2m   macro
        fdb     opLDu2m,\1
        endm

* store
ST      macro
        fdb     opST
        fcb     \0
        endm
ST1     macro
        fdb     opST1
        fcb     \0+2
        endm
ST2     macro
        fdb     opST2
        fcb     \0
        endm
ST4     macro
        fdb     opST4
        fcb     \0
        endm
ST1m    macro
        fdb     opST1m,\1
        endm
ST2m    macro
        fdb     opST2m,\1
        endm
ST4m    macro
        fdb     opST4m,\1
        endm

* stack
ADJ     macro
        fdb     opADJ
        fcb     \0
        endm
PUSH    macro
        fdb     opPUSH
        fcb     2+\0
        endm
PUSHi   macro
        fdb     opPUSHi,\0,\1
        endm
PUSHr   macro
        fdb     opPUSHr
        endm

* subroutine
RET     macro
        fdb     opRET
        endm
CALL_   macro
        fdb     opCALL
        fcb     \0
        endm
CALLm   macro
        fdb     opCALLm,\1
        endm
CALLr   macro
        fdb     opCALLr
        endm

* bool
SEQ     macro
        fdb     opSEQ
        endm
SNE     macro
        fdb     opSNE
        endm
SLT     macro
        fdb     opSLT
        endm
SGT     macro
        fdb     opSGT
        endm
SGE     macro
        fdb     opSGE
        endm
SLE     macro
        fdb     opSLE
        endm

* jump
JRA     macro
        fdb     opJRA,\0
        endm
JEQ     macro
        fdb     opJEQ,\0
        endm
JNE     macro
        fdb     opJNE,\0
        endm
JLT     macro
        fdb     opJLT,\0
        endm
JGT     macro
        fdb     opJGT,\0
        endm
JGE     macro
        fdb     opJGE,\0
        endm
JLE     macro
        fdb     opJLE,\0
        endm


* operations
ADD     macro
        fdb     opADD
        fcb     \0
        endm
*        VM_OFF
*        ldd     2+\0,s
*        addd    <R0lo
*        std     <R0lo
*        ldd     <R0hi
*        adcb    1+\0,s
*        adca    \0,s
*        std     <R0hi
*        VM_ON
SUB     macro
        fdb     opSUB
        fcb     \0
        endm
AND     macro
        fdb     opAND
        fcb     \0
        endm
OR      macro
        fdb     opOR
        fcb     \0
        endm
XOR     macro
        fdb     opEOR
        fcb     \0
        endm
MUL_    macro
        fdb     opMUL
        fcb     \0
        endm
DIV     macro
        fdb     opDIV
        fcb     \0
        endm
MOD     macro
        fdb     opMOD
        fcb     \0
        endm
UDIV    macro
        fdb     opUDIV
        fcb     \0
        endm
UMOD    macro
        fdb     opUMOD
        fcb     \0
        endm
SHL     macro
        FDB     opSHL
        fcb     \0
        endm
SHR     macro
        FDB     opSHR
        fcb     \0
        endm
SAR     macro
        FDB     opSAR
        fcb     \0
        endm
CMP     macro
        fdb     opCMP
        fcb     \0
        endm
UCMP    macro
        fdb     opUCMP
        fcb     \0
        endm

ADDi    macro
        fdb     opADDi,\0,\1
        endm
SUBi    macro
        fdb     opSUBi,\0,\1
        endm
ANDi    macro
        fdb     opANDi,\0,\1
        endm
ORi     macro
        fdb     opORi,\0,\1
        endm
XORi    macro
        fdb     opEORi,\0,\1
        endm
MULi    macro
        fdb     opMULi,\0,\1
        endm
DIVi    macro
        fdb     opDIVi,\0,\1
        endm
MODi    macro
        fdb     opMODi,\0,\1
        endm
UDIVi   macro
        fdb     opUDIVi,\0,\1
        endm
UMODi   macro
        fdb     opUMODi,\0,\1
        endm
SHLi    macro
        FDB     opSHLi
        fcb     \1
        endm
SHRi    macro
        FDB     opSHRi
        fcb     \1
        endm
SARi    macro
        FDB     opSARi
        fcb     \1
        endm
CMPi    macro
        fdb     opCMPi,\0,\1
        endm
UCMPi   macro
        fdb     opUCMPi,\0,\1
        endm

ADD2    macro
        fdb     opADD2
        fcb     \0,\1
        endm
SUB2    macro
        fdb     opSUB2
        fcb     \0,\1
        endm
*        VM_OFF
*        ldd     2+\0,s
*        subd    2+\1,s
*        std     <R0lo
*        ldd     \0,s
*        sbcb    1+\1,s
*        sbca    \1,s
*        std     <R0hi
*        VM_ON
MUL2    macro
        fdb     opMUL2
        fcb     \0,\1
        endm
*        VM_OFF
*        leax    \0,s
*        leay    \1,s
*        ldu     #*+6
*        jmp     opMUL1
DIV2    macro
        fdb     opDIV2
        fcb     \0,\1
        endm
MOD2    macro
        fdb     opMOD2
        fcb     \0,\1
        endm
UDIV2   macro
        fdb     opUDIV2
        fcb     \0,\1
        endm
UMOD2   macro
        fdb     opUMOD2
        fcb     \0,\1
        endm
AND2    macro
        fdb     opAND2
        fcb     \0,\1
        endm
OR2     macro
        fdb     opOR2
        fcb     \0,\1
        endm
XOR2    macro
        fdb     opEOR2
        fcb     \0,\1
        endm
CMP2    macro
        fdb     opCMP2
        fcb     \0,\1
        endm
UCMP2   macro
        fdb     opUCMP2
        fcb     \0,\1
        endm

* cast
EXT1    macro
        fdb     opEXT1
        endm
EXT2    macro
        fdb     opEXT2
        endm
EXTu1   macro
        fdb     opEXTu1
        endm
EXTu2   macro
        fdb     opEXTu2
        endm

        ifne    FPU
* floating point - ops per the to8-gen.c float ISA (v8.0.0+):
* FMOV, LDFi_0/LDGi_0, LDFi/LDGi, LDF4/LDG4/LDF4m/LDG4m, LDF8/LDG8/
* LDF8m/LDG8m, STF4/STF8/STF4m/STF8m, FADD/FSUB/FMUL/FDIV (F = G op F),
* FSCALEi, FCMP (R0 = sign(G-F), F and G survive), FTOI, ITOF, ITOG.
* No FSEQ/FSNE/... family: the compiler emits FCMP then the INTEGER
* SEQ/SNE/SLT/... on R0. No FNEG/FABS/transcendentals: not in the ISA
* (libm territory).

* FPU arithmetic
FADD    macro
        fdb     opFADD
        endm
FSUB    macro
        fdb     opFSUB
        endm
FMUL    macro
        fdb     opFMUL
        endm
FDIV    macro
        fdb     opFDIV
        endm
FSCALEi macro
        fdb     opFSCALEi
        fcb     \0
        endm

* FPU comparison
FCMP    macro
        fdb     opFCMP
        endm

* FPU conversions (pure 6809: EXTRAMON FIXER knows only 16-bit ints)
FTOI    macro
        fdb     opFTOI
        endm
ITOF    macro
        fdb     opITOF
        endm
ITOG    macro
        fdb     opITOG
        endm

* operand-less zero loads
LDFi_0  macro
        fdb     opLDFi_0
        endm
LDGi_0  macro
        fdb     opLDGi_0
        endm

* 2-word inline immediates - the generator renders these big-endian
* IEEE (out_float, v8.35.5), matching how opLDFb/opLDGb read them
LDFi    macro
        fdb     opLDFi,\0,\1
        endm
LDGi    macro
        fdb     opLDGi,\0,\1
        endm

* register transfer (0 operand)
FMOV    macro
        fdb     opFMOV
        endm

* own-slot loads/stores: handler pulls a 2-byte operand (pulu d),
* B = slot offset used by "leay b,s" (signed 8-bit)
LDF4    macro
        fdb     opLDF4,\0
        endm
LDG4    macro
        fdb     opLDG,\0
        endm
STF4    macro
        fdb     opSTF4,\0
        endm

* absolute-address loads/stores: handler pulls Y (pulu y), so the
* address is the SECOND macro argument (\1) - the generator renders
* ARG_SYM as "0,_sym" (v8.16.0/v8.35.1), same convention as ST*m/CALLm
LDF4m   macro
        fdb     opLDF4m,\1
        endm
LDG4m   macro
        fdb     opLDG4m,\1
        endm
STF4m   macro
        fdb     opSTF4m,\1
        endm

* slot-indirect loads/stores (v8.35.8): pointer held in a stack slot,
* single byte operand = slot offset (same convention as ST1/ST2/ST4)
LDF4i   macro
        fdb     opLDF4i
        fcb     \0
        endm
LDG4i   macro
        fdb     opLDG4i
        fcb     \0
        endm
STF4i   macro
        fdb     opSTF4i
        fcb     \0
        endm
LDF8i   macro
        fdb     opLDF8i
        fcb     \0
        endm
LDG8i   macro
        fdb     opLDG8i
        fcb     \0
        endm
STF8i   macro
        fdb     opSTF8i
        fcb     \0
        endm

        endc

* misc
VM_OFF  macro
        fdb     *+2
        endm
VM_ON   macro
        ldu     #*+6
        fcb     $7e     ; JMP $nnnn
        endm
*        jsr     <go_vm
LDCLK   macro
        fdb     opLDCLK
        endm
