/* TO8 backend for TCC - single-register pseudo-ASM generator.
 *
 * Version : 8.35.12 (to8-vm.asm opFTOI: fix 256x scale error in float->int)
 *
 * Changelog:
 * - v8.35.12 CORRECTNESS FIX (to8-vm.asm opFTOI): the conversion
 *   preloads R0 with the 24-bit FAC mantissa shifted left by 8
 *   (bytes HO,MO,LO,00) but subtracted #152 from FACEXP - the
 *   value-formula exponent - instead of #160, leaving the <<8 in
 *   place: every runtime (int)float came out 256x too big
 *   ((int)2.7f -> 691 = 0x2B3, (int)3.7f -> 947 = 0x3B3,
 *   (long)(-2.5f*1e6f) -> 0xD9DA6000; reproduced on TOJE with
 *   alignbug ftoint.c). Never seen before because no float->int
 *   conversion had ever executed at runtime: the float Mandelbrot
 *   compares via FCMP, counts iterations in ints, and every (int)
 *   cast in the sources was constant-folded or contoured around.
 *   The gen_cvt_ftoi fix (v8.35.11) made such casts executable and
 *   exposed this immediately. Fix: suba #160, the exact mirror of
 *   opITOF's subb #160; verified (int)2.7f -> 2, (int)1.0f -> 1,
 *   (long)(-2.5f*1e6f) -> -2500000.
 * - v8.35.11 CORRECTNESS FIX (gen_cvt_ftoi): OP_FTOI moves the value
 *   F0 -> R0, but the SValue kept its old r=TREG_F0 while gen_cast()
 *   (tccgen.c) retagged the type to int, so an argument spill
 *   (save_reg_upstack -> store(TREG_F0, int-typed temp)) took the
 *   float store path and picked OP_STF8 on an int slot - an operand
 *   the STF8i macro does not take (c6809 "Expression Error" x6 on
 *   to8-mand.c put_zoom/print_stats casts used directly as call
 *   arguments, e.g. putu((unsigned)(zf + 0.5f))). Assignments
 *   (zh = (int)(...)) only worked by accident: gv(RC_INT) ->
 *   load(TREG_R0, F0-tagged sv) silently emits nothing and FTOI had
 *   already left the value in R0. Worse, a float LVALUE cast
 *   (g((int)v), v a param) never loaded F0 at all: FTOI read a
 *   stale F0 and gfunc_call pushed the raw float bits as the int
 *   (silent wrong code). Fix: gv(RC_FLOAT) first (loads the lvalue,
 *   converts a parked lazy int via OP_ITOF), then e_op(OP_FTOI),
 *   then retag vtop->r = TREG_R0, r2 = VT_CONST. Repro: alignbug
 *   t4 (lvalue, silent garbage), t5 (binary op, STF8), t6
 *   (assignment control, output unchanged).
 * - v8.35.10 CORRECTNESS FIX (to8-vm.asm FLTOP wrapper): the ROM
 *   binary float routines CLOBBER ARG. Empirically verified on the
 *   real machine (TOJE trace + patch tests): ADDGO overwrites ARG
 *   when operand exponents differ (in-place alignment shift),
 *   SUBGO and DIVGO clobber ARG even at equal exponents, SQR uses
 *   ARG as scratch; only MULTGO/NEGGO/FCMP stayed intact on the
 *   tested pairs, and the EXTRAMON manual nowhere documents any
 *   preservation guarantee. to8-gen.c's register model assumed "G
 *   survives float ops" (e.g. for (a+b)*(a+b) the second (a+b)
 *   reused G after the first FADD), so after any binary op the code
 *   stream could read a corrupted G: value-dependent silent
 *   breakage. First victim: to8-mflt.c iterate() - w2=(zr+zi)^2 was
 *   recomputed with a clobbered ARG (cross term halved), giving
 *   wrong orbits everywhere: ~600 interior-black pixels, 12x the
 *   reference asymmetry, distorted boundary in BOTH stripe and
 *   sample modes. Fix: opFADD/opFSUB/opFMUL/opFDIV now jmp to a
 *   shared FLOP tail that saves/restores the 5-byte ARG contract
 *   (EXP:HO:MO:LO + SGN) around the EXTRA call, via pshs/puls on S
 *   (no scratch RAM, no register liveness assumptions). Cost ~65
 *   cycles on ops already spending ~830 in the ROM, +19 VM bytes.
 * - v8.35.9 VM MICRO-OPT (to8-vm.asm opITOFe/opITOGe): the MBF
 *   exponent computation "160 - shift count" was done via the stack
 *   ("pshs b / lda #160 / suba ,s+", 6 bytes, ~15 cycles - the comment
 *   claimed 6809 lacks SBA, but a reverse subtract needs no A at all):
 *   now "subb #160 / negb / stb FACEXP|ARGEXP" (3 bytes, 4 cycles).
 *   B is dead after the store (rounding + mantissa spill use A/D only),
 *   so the result simply stays in B. Saves 3 bytes and ~11 cycles on
 *   every int->float materialization in both FAC and ARG flavors.
 * - v8.35.8 CORRECTNESS FIX (slot-indirect float memory ops): the
 *   float ISA had NO slot-indirect variants. Any float load/store
 *   through a pointer held in a stack slot - p->field inside a
 *   function (the address is computed into R0 then spilled to a temp
 *   slot), VT_LLOCAL floats, register-computed lvalues - emitted an
 *   *m opcode with an ARG_SLOT operand that the LDF4m/LDG4m/STF4m...
 *   macros silently DROPPED (\1 is the ARG_SYM name only): the
 *   assembler saw "fdb opSTF4m," with no operand (c6809 "Missing
 *   Operand" warnings, previously dismissed as benign), and at
 *   runtime the handler's "pulu y" swallowed the NEXT opcode's
 *   address as its pointer, storing FAC into the code stream. First
 *   victim: to8-mflt.c init_conf() - every conf float field stored
 *   0.0, so every pixel computed the degenerate origin (iter=0
 *   everywhere, ss.right[] all zero) and the whole Mandelbrot
 *   rendered black. New OP_LDF4i/OP_LDG4i/OP_LDF8i/OP_LDG8i/
 *   OP_STF4i/OP_STF8i + VM handlers op*4i/op*8i
 *   ("pulu b,y / pshu y / addb #2 / ldy b,s / jmp <shared tail>":
 *   the next handler must be pushed BEFORE "ldy b,s" clobbers y with
 *   the pointer, else the tails' "pulu pc" resumes AT the pointer and
 *   executes the store target as code; caught via TOJE trace on
 *   fprobe) -
 *   the same slot+2 pointer convention as opLD2/opST2, the 16-bit
 *   pointer being the R0lo half of a spilled R0 (opST writes R0hi at
 *   fc and R0lo at fc+2). The generator now emits the i variants for
 *   VT_LLOCAL and temp-spill (register) addressing in to8_load_fg()
 *   and store(); the *m opcodes stay for the VT_CONST/VT_SYM absolute
 *   case (e_op_addr renders "0,_sym"). Peephole groups updated
 *   (writes-R0 whitelist, dead-R0 scan skip list, g_counterpart,
 *   stops_fmov_scan, useless_ldf). Reproduced and isolated with a
 *   throwaway probe (to8-fprobe.c, since deleted): gc.cr/ci/ch/d1/d2
 *   were ALL ZERO with STF4m 16 (missing operand) in init_like;
 *   take_c/take_v/take_i (constant/variable params, ARG_SYM global
 *   stores) were correct.
 * - v8.35.7 CORRECTNESS FIX (D2-A, supersedes D1 v8.35.6 below):
 *   int->float conversion is now LAZY, as the header design always
 *   stated. gen_cvt_itof() emits nothing; a promoted operand stays
 *   r=TREG_R0 holding the raw int, typed float, and converts at load
 *   time: to F via OP_ITOF (want_g=0 fallback, unchanged) or to G via
 *   the new OP_ITOG (want_g=1 non-lvalue case, was an internal error).
 *   This fixes both shapes: "int <op> float" (slow path loads the
 *   left operand into G with ITOG after gv() put the right in F) and
 *   "float <op> int" (the eager conversion used to clobber F - the
 *   left operand - before gen_opf even ran; now nothing is emitted
 *   at promotion). D1's relabels in gen_opf are removed: in lazy
 *   mode a parked operand is NOT in F yet. Companion fix in
 *   store(): a float-typed value still in R0 (parked int) spilled
 *   via save_reg_upstack() now converts with OP_ITOF and takes the
 *   float store path, instead of storing raw int bits that would be
 *   re-read as a float. Same invariant at promotion: an int lvalue
 *   is materialized into R0 by gen_cvt_itof() before the lazy
 *   retag, so load paths never read int storage as float. New
 *   OP_ITOG handler opITOG in to8-vm.asm
 *   (mirror of opITOF writing ARG instead of FAC) + ITOG macro;
 *   peephole groups updated (reads R0, invalidates G, not F).
 * - v8.35.6 CORRECTNESS FIX in gen_opf (D1): an int->float promotion
 *   is eager - gen_cvt_itof() emits OP_ITOF immediately and gen_cast()
 *   (tccgen.c) leaves the SValue in r=TREG_R0, now typed float. The
 *   converted value IS in F, but left_was_f0 only recognised
 *   r==TREG_F0, so "int_expr <op> float" took the slow path:
 *   gv(RC_FLOAT) clobbered F with the right operand, then
 *   to8_load_fg(want_g=1) hit the parked non-lvalue and raised the
 *   internal error (to8-mflt.c:453, "(bx+bw-WIDTH)*step_x"). gen_opf
 *   now relabels a parked left operand r=TREG_F0 before the
 *   FSCALE/fast/slow paths - the eager ITOF already put it in F, so
 *   no new instruction and no temp slot. Guard: the right operand
 *   must not itself be parked (its ITOF would have been emitted
 *   last, leaving F holding the RIGHT value); that mirror shape
 *   ("float <op> int") is untouched. The FSCALE swapped-operand
 *   branch relabels likewise so gv(RC_FLOAT) cannot emit a second,
 *   corrupting ITOF (opITOF normalises R0 in place).
 * - v8.35.5 CORRECTNESS FIX (float immediates): two defects in the
 *   never-before-assembled LDFi/LDGi literal path, first exercised by
 *   to8-mflt.c (the first .c to fold 32-bit float constants inline;
 *   c6809 died 211 times with "Expression Error"):
 *   (a) to8-vm.asm defined the operand-less LDFi_0/LDGi_0 macros but
 *   never the 2-word LDFi/LDGi forms the generator emits. Both added
 *   ("fdb opLDFi,\0,\1", same convention as LDi).
 *   (b) out_float() rendered the host's LITTLE-endian byte pairs (the
 *   v7.40.0 "byte sequence matches host layout, conversion is punted
 *   to the VM" idea) - but the VM reads inline operands BIG-endian:
 *   opLDFb does LDD ,Y on them, exactly like FDB storage and like the
 *   (symmetric, hence never broken) opSTF4/opLDF4 slot memory. The
 *   VM converts IEEE->MBF, but it reads the IEEE bytes big-endian;
 *   LE bytes for 1.0f (00,00,80,3F) load as $0000 = zero, not 1.0f.
 *   out_float/out_double now emit big-endian words: 1.6f ->
 *   "$3fcc,$cccd" (FDB stores 3F CC CC CD). Slots were never affected
 *   (STF4/LDF4 are symmetric) and every folded float constant went
 *   through the now-fixed inline path, so nothing ever depended on
 *   the wrong order at runtime. Verified: to8-mflt.sap assembles
 *   with 000000 errors.
 * - v8.35.3 CORRECTNESS FIX in gfunc_call: arguments evaluated into a
 *   register (e.g. "(conf.max_iter*81920)>>16" left in R0) were pushed
 *   AFTER the next argument's LD4m/LDI had clobbered R0, so the call
 *   received a stale value instead of the computed one. save_regs(0)
 *   now spills every register-backed argument to a temp slot BEFORE the
 *   push loop, so the push at each index reads the real value.
 *   to8-mstripe's init_conf(&conf,(max_iter*81920)>>16,...) now passes
 *   the computed max_iter instead of conf.cr, so max_iter grows by
 *   1.25x per zoom instead of collapsing toward /4.
 *
 * - v8.35.2 HARDENING in to8_render_line: the source-line markers
 *   ("* NNN: <text>") copy the C source line VERBATIM - a control byte
 *   in a C comment (a stray form feed from a script-inserted marker,
 *   as hit while adding the zoom selector) landed raw in the listing
 *   and c6809 died with Expression Error + Bad Label. to8_read_source_line
 *   now maps every byte < 0x20 (tab included) to a space in the marker
 *   text. Cosmetic only.
 *
 * - v8.35.1 CORRECTNESS FIX in to8_render_line's ARG_SYM case: a byte/
 *   word load or store through a CONSTANT pointer with no Sym - the
 *   direct deref "*(unsigned char*)0x606C", as opposed to the working
 *   two-step "unsigned char *k = (unsigned char*)0x606C; *k" - emitted
 *   its address as a SINGLE word ("LDu1m 24684") instead of the 2-word
 *   "0,<value>" form every other ARG_SYM rendering uses. c6809 macro
 *   parameters are 0-based (\0 = first argument) and every address-
 *   carrying macro body reads its operand from \1, so the "0," prefix
 *   doubles as the dummy first argument that shifts the address into
 *   slot 1 (v8.16.0's "generator ALWAYS renders 0,_name for ARG_SYM"
 *   invariant only ever covered the Sym branch; the sym==NULL branch
 *   fell through to a bare out_int). With a single argument the macro's
 *   \1 expanded EMPTY - "fdb opLDu1m," - and c6809 died with
 *   "(1701) Missing Operand" (to8-keycode.c was carrying a pointer-
 *   variable workaround for exactly this). The sym==NULL branch now
 *   renders "0," + out_int16(sym_addend): same 2-word shape as the
 *   symbol branch, value formatted like ARG_IMM's low word. Verified:
 *   to8-keycode.c restored to the direct deref assembles with 000000
 *   errors ("LDu1m 0,24684"); regression to8-dhry/to8-mandel/to8-mblk/
 *   to8-mstripe all 000000 errors.
 *
 * - v8.35.0 CORRECTNESS FIX in to8_flush_pending_data: EVERY pointer
 *   initializer was emitted as raw zeros. tccgen's init_putv
 *   (PTR_SIZE==4 path) queues a R_DATA_PTR relocation (greloc, Elf32_Rel
 *   in sec->reloc) and writes the 4-byte addend (0 for a plain &sym)
 *   into the section; a real backend's linker applies the relocation at
 *   link time, but the TO8 dump renders the section bytes as-is - so
 *   every "const char *tab[] = {...}" came out as endless
 *   "FCB 0,0,0,0". First exposed by the ELIZA port's pointer tables
 *   (responses[37][9], keywords, SWAPS - 333+37+28 pointers, all 0):
 *   responses[k][which] returned NULL, printf dereferenced $0000 and
 *   printed the BASIC ROM banner "BASIC 512 MICROSOFT 1.0" mid-program.
 *   Integer initializers never hit this (no relocation; the elem_size
 *   byte-order correction already handled their little->big endian
 *   swap). Numeric patching is impossible (final addresses belong to
 *   c6809's layout, not this byte stream), so relocated 32-bit words
 *   are now emitted SYMBOLICALLY: "FCB 0,0" (high half; 16-bit VM
 *   address space) + "FDB _sym[+addend]" - FDB is big-endian and its
 *   operand goes through c6809's full expression evaluator, resolving
 *   at assembly time exactly like every code label. The elem_size
 *   byte-order correction skips relocated groups; the obsolete
 *   "pointer initializer not relocated" warning is gone (literal
 *   integer pointers without relocation fall through to the ordinary
 *   correction like ints). Verified: ELIZA's tables now emit
 *   FCB 0,0/FDB _L_xxx pairs for all 398 pointers; c6809 assembles the
 *   listing with 0 errors; on-target: see commit message.
 *
 * - v8.34.1 STAMP FIX: TO8_GEN_VERSION (to8-gen.c, the string stamped by
 *   to8_print_banner into every generated listing as "* TO8 backend X")
 *   was last bumped at v8.30.0 (da366a64) - v8.32.0/v8.33.0/v8.33.1/
 *   v8.34.0 all bumped ONLY the "Version :" comment above, and the
 *   banner kept printing 8.30.0 on 8.33.x/8.34.0 output (double
 *   maintenance, easy to forget). Re-synced to the real version; the
 *   define now carries a keep-in-sync reminder. No codegen change.
 *
 * - v8.34.0 CORRECTNESS+PERF FIX in to8_peephole_merge_adj: v8.33.0's
 *   flush-on-push restored sound arg windows but destroyed the whole
 *   merge: a pending chain dies at EVERY push line, so no chain ever
 *   spans a call sequence and call-heavy functions pay +1..3 instr per
 *   call - merge_adj's entire purpose lost (to8-dhry: 141 ADJs vs the
 *   pre-v8.33.0 listing's 69). Gating the v8.33.0 flush on "the function
 *   contains a LEA" (attempted first) is unsound BOTH ways: the mid-window
 *   flush trigger is NOT the LEA but Guard #1 on ANY in-window ARG_SLOT
 *   line - ST/LD spills (the very Dhrystone "Int_Comp" site: ST 16, no
 *   LEA in sight), PUSH of a local arg (e_push_slot), LEA - so a LEA-free
 *   function re-opens the swept-args bug, while one LEA anywhere
 *   re-enables the flush everywhere and keeps the regression.
 *   Fix: a pending chain RIDES through push windows again (v8.8.0/
 *   v8.22.0 semantics: merging spans call sequences) under a stronger
 *   AND cheaper invariant than v8.33.0's: no flush may MATERIALIZE
 *   between a window's first push and its CALL - the callee reads its
 *   args at fixed offsets from its entry SP (gfunc_prolog), so an ADJ
 *   executing there sweeps the freshly pushed args under it. The scan
 *   tracks the window a pending chain is riding (window_start = its
 *   first PUSH line; closed at the CALL - placed after Guard #1 so an
 *   indirect call's own ARG_SLOT operand still redirects); every flush
 *   that would land mid-window (Guard #1 on an in-window slot line, or
 *   a label/branch - kept sound though structurally absent) is
 *   REDIRECTED right before the window's first push - the last point
 *   where releasing the accumulated windows is still valid (every window
 *   it releases belongs to a call that has fully returned) - and the
 *   slot lines crossed inside the window lose the "+= defer" they got on
 *   the ride (to8_uncompensate_window: the release now executes before
 *   them). Overflow on the window's first push itself degenerates to
 *   v8.33.0's placement with an empty undo range. LEA-captured addresses
 *   stay valid by construction: a LEA crossed while pending is
 *   compensated (+defer -> true address; its target - a frame local - is
 *   released never earlier than in unmerged code), a LEA inside a
 *   redirected window runs with the SP the unmerged code would have.
 *   Merged releases are only ever LATER than unmerged ones, so nothing
 *   live before merging can die earlier.
 *   Verified: mid-window-ADJ invariant grep = 0 occurrences across the
 *   four test-suite listings (to8-dhry/to8-mandel/to8-mblk/to8-mstripe;
 *   the pre-fix listing shows 2 x "ADJ 120" mid-window at the Int_Comp
 *   sites); ADJ counts vs v8.33.1: dhry 141->68, mandel 72->40, mblk
 *   89->47, mstripe 97->64 (below the pre-fix 69/72/89/97: riding chains
 *   merge longer than the old mid-window flushes allowed); the Int_Comp
 *   site now emits the accumulated "ADJ 120" right BEFORE the push
 *   window (pre-fix: between the pushes and the ST - the bug; v8.33.x:
 *   "ADJ 8", chain destroyed). d171f690's src_line re-stamp still applies
 *   (the relocation survives). On-target run (dcmoto): see commit message.
 *
 * - v8.33.1 COSMETIC FIX in to8_materialize_adj: src_line is stamped
 *   only at emission and is never renewed on line moves, so the ADJ
 *   relocated by the v8.33.0 flush rendered the debug marker of the
 *   call it releases at its new position ("* 232: Proc_7..." printed a
 *   second time mid-loop-body before the relocated ADJ 12, "* 237:
 *   Proc_8..." a second time before Proc_1's first push after the
 *   relocated ADJ 16). A debug marker must reflect where the
 *   instruction EXECUTES: the relocated ADJ now adopts the flush
 *   line's stamp (monotonic markers, no oscillating repeats; 345
 *   markers in to8-dhry, down from 419 - all removals were stale
 *   re-stamps). Cosmetic only: the instruction streams of all five
 *   test-suite listings are bit-identical before/after. (Related -
 *   NOT changed: a loop-bottom JRA stamped with the NEXT statement's
 *   line, e.g. the back-edge JRA rendered under "* 237: Proc_8..." in
 *   main_loop, is a pre-existing emission-time artifact: bf->line_num
 *   is lookahead-based, already advanced to the next token when the
 *   closing brace of the while is consumed. Harmless display quirk.)
 *
 * - v8.33.0 CORRECTNESS FIX in to8_peephole_merge_adj (v8.8.0/v8.22.0):
 *   the deferred call-arg release could execute AFTER the pending
 *   pushes of the NEXT call. A merged ADJ flushes at an is_target/
 *   ARG_JMP/ARG_SLOT line; when the flush landed on the ST that the
 *   backend spills between a call's PUSH environ and its CALL - in
 *   Dhrystone's "Int_Comp" struct-deref printf: PUSHr; PUSHi fmt;
 *   [ADJ 120]; ST 16; CALLm - the ADJ swept the freshly pushed
 *   fmt/value off the stack. small_printf then read garbage args and
 *   formatted an unrelated data constant: the totally unconnected
 *   "Execution starts, 50000 runs through Dhrystone" line printed
 *   MID-DUMP in the on-target run (and the few preceding
 *   struct-member label lines vanished - their printfs had eaten
 *   wrong strings too). Plain-scalar printf sites (no interposed
 *   slot line) printed fine, which is why the tail of the dump was
 *   clean.
 *   Fix (the invariant "an ADJ release must not pass pending call
 *   args"): OP_PUSH/PUSH/PUSHi lines now flush the chain, finalizing
 *   the ADJ right BEFORE the first push - exactly where the unmerged
 *   per-call ADJ executed. Merging no longer spans push sequences
 *   (each call gets its own release: +1..3 instr in printf-heavy
 *   functions), which is the price of a sound arg window under the
 *   lazy-ADJ layout. Verified: to8-dhry now emits "ADJ 8" before the
 *   Int_Comp PUSH push window; PUSH->ADJ-before-CALL pattern grep =
 *   0 occurrences across all five test-suite listings; other four
 *   listings show only the same benign ADJ-placement/slot-renumber
 *   shifts.
 *
 * - v8.32.0 CORRECTNESS FIX + consolidation: the CMP and SHL branches of
 *   gen_opi()/gen_opi_shift() still had the v8.18.0 blind spot - a GLOBAL
 *   left operand (VT_CONST|VT_LVAL|VT_SYM, c.i = symbol addend, 0 for a
 *   plain scalar) taken raw as a stack slot. The comparison branch then
 *   emitted spill_and_reload(c1) = "ST temp ; LD 0", whose LD read raw
 *   slot 0 = the RETURN BLOCK ([S0+frame_size], the D+X saved by the
 *   caller's opCALLm): Dhrystone "while (Int_1_Loc < Int_2_Loc)" compiled
 *   to "CMP2 24,12" (and "Enum_Loc == Func_1(...)" to "CMP2 32,12" at
 *   push_depth 8 - same garbage word [S0+24]) - the comment renderer
 *   labels slot 0 exactly "param[-1]" (slot/4 - 1). Every comparison of
 *   two scoping globals thus compared Int_1_Loc's VALUE against garbage
 *   >= 3, the while never executed, and all derived results were wrong.
 *
 *   1) to8_left_const_global(): the address-read remedy (v8.18.0's
 *   "ST temp ; load(TREG_R0, vtop - 1)" pattern) had been duplicated
 *   inline in gen_opi()'s commutative and non-commutative branches;
 *   both now call this one helper, and the CMP/SHL fixes (2) use it
 *   too - so the global-operand remedy exists exactly once for the
 *   four integer branches.
 *
 *   2) Fix applied via the helper: the CMP branch (after its gv(RC_R0);
 *   the true-literal fast paths at the top of the branch are untouched)
 *   and gen_opi_shift()'s non-const-amount path, same test. The left
 *   operand now loads through load()'s VT_SYM dispatch (LD4m 0,_sym),
 *   and since the fused CMP2 form only covers LD+OP pairs of plain
 *   slots, the peephole can no longer freeze a return-block operand
 *   into the listing.
 *
 *   3) TRIPWIRE in slot_desc(): raw slot 0 has NO legal owner (locals/
 *   temps <= -4, params >= +4, struct-return ptr at +4), so any operand
 *   referencing it aborts at compile time with the plausible diagnostic
 *   instead of generating silently wrong code. Rendered operand 0 is
 *   still legal (first word of the locals region). Labels "param[-1]"
 *   and "local[-1]" are now impossible by construction. Tripwire alone
 *   verified: the 4 reference-suite listings stayed bit-identical and
 *   Dhrystone aborted with "dhry_1.c:227 ... in main_loop" (exactly the
 *   bug site) before the fix was applied.
 *
 *   Verified: with the fix, Dhrystone's two comparison sites emit
 *   "LD4m 0,_Int_1_Loc"/"LD4m 0,_Enum_Loc" before "CMP 12"; full test
 *   suite listings bit-identical elsewhere; on-target Dhrystone run
 *   produces correct values. Same class as v8.18.0 (ADD/SUB/MUL/DIV/MOD)
 *   and v8.27.0 (gfunc_call arguments) - now every integer binary-op
 *   operand consumer routes global left operands through load().
 *
 * - v8.30.0 new peephole to8_peephole_useless_jra(): removes a JRA whose
 *   target is the IMMEDIATELY NEXT line -- an unconditional jump to the
 *   fall-through address is a pure no-op transfer. Found on plot_iter():
 *   every compiled ternary tail emits "JRA next" after its taken branch
 *   (JEQ label; ...; JRA end; label: LDi_0; end:) and neither
 *   to8_peephole_jump_inversion() (which removes the JRA *between* a JCC
 *   and its merged target) nor to8_peephole_thread_jumps() (which
 *   retargets, never detects triviality) handles the degenerate case.
 *   Safety: JRA has no side effects (ISA), and jumping to the next line
 *   is observationally identical to falling through -- the target line
 *   KEEPS its is_target mark (other edges may branch to it, and the
 *   mark correctly invalidates the R0 trackers at that point, as it
 *   already did when the JRA was present: the fall-through path reaches
 *   the mark with exactly the same R0 state as the removed jump did).
 *   Runs inside the fixed-point loop (threading can create a new
 *   "JRA next" by retargeting, and removing one can make a chain
 *   collapse), idempotent. ~20 cycles and 5 stream bytes saved per
 *   ternary; fires on every conditional of every program.
 *
 * - v8.29.0 CORRECTNESS FIX: ARG_SYM rendering dropped sym_addend. The
 *   "0,_name" rendering established by v8.15/v8.16 never printed the
 *   symbol's constant offset, so any global access with a NON-ZERO
 *   constant index silently addressed the base: "left8[BLK_H-1]"
 *   (addend 28) compiled to opLD4m,_left8 -- loading left8[0]. Found on
 *   to8-mblk: prev[bx]/prev[bx+BLK_W-1] received the block's BOTTOM
 *   corner values instead of its TOP line, so the next block row's
 *   vertical-continuity test failed on 64 blocks whose columns have a
 *   contour crossing between corner and top (calc 25399 vs PC 24503,
 *   fill 6601 vs 7497 -- delta exactly 64x14). Image unaffected (prev[]
 *   is never plotted); masked forever because every prior global access
 *   had addend 0 (scalars, strings, array bases). Fix: render
 *   "_name+addend" when addend != 0 -- the rendered symbol expression IS
 *   the link-time address, the assembler resolves it, no VM change (the
 *   m-form handlers receive the complete address in X). Covers every
 *   e_op_addr consumer: LD1m..ST4m, LDi sym+off, PUSHi sym+off.
 *
 * - v8.28.0 CORRECTNESS FIX: to8_opcode_name() rendered OP_UDIVi/OP_UMODi
 *   as "DIVi"/"MODi" -- an alias introduced by the v8.11.0 routing fix
 *   itself. The opcode SELECTION chain was verified correct end to end
 *   (diag: TOK_UDIV reaches gen_opi; to8_get_arith_ops maps it to
 *   OP_UDIVi; the v7.39.0 constant-right fast path emits e_op_imm
 *   (OP_UDIVi, c0); slot-form names and asm macros correct) -- the only
 *   transformation between e_op_imm and the .asm text is
 *   to8_opcode_name(), so the rendered "opDIVi" in the fresh listing
 *   proved the alias by logical necessity. The rendered name IS the
 *   link-time selection of the runtime routine: an alias between
 *   distinct opcodes is a real miscompile (same family as v8.18.0-2's
 *   MUL_/MUL_ rename). putu(t/10u) divided -9010 as signed, printing
 *   garbage digits; masked until now because every putu argument stayed
 *   below 2^31, where DIV and UDIV agree. Companion fix in to8-vm.asm:
 *   the UMODi macro emitted opUDIVi (copy-paste) -- would have broken
 *   print_time()'s % the moment the name alias was fixed.
 *
 * - v8.27.0 CORRECTNESS FIX in gfunc_call(): the VT_SYM argument branch
 *   (v7.37.0) pushed the symbol ADDRESS for ANY symbol-bearing argument,
 *   including global-variable lvalues (VT_CONST|VT_LVAL|VT_SYM) which must
 *   be passed BY VALUE. "putu(n_iter)" received &_n_iter and printed the
 *   BSS address ($A46A=42090) while the same n_iter read a few lines later
 *   printed the true count -- the two prints of one variable disagreeing
 *   (calc+fill != 32000) was the tell. Latent since the beginning: strings
 *   (&L.n, no VT_LVAL), locals (VT_LOCAL) and computed args (no VT_SYM)
 *   all masked it; mblk's putu(n_iter) is the first by-value global arg of
 *   the test suite (dhry's Ptr_Glob-by-value likely affected too -- results
 *   unvalidated until now). Fix: address-pushing now requires
 *   !(r & VT_LVAL); e_push_imm likewise guarded against VT_CONST|VT_LVAL
 *   (deref-of-immediate); every remaining lvalue form (global -> LD4m,
 *   *pp with pointer in R0 -> LDxr, spilled VT_LLOCAL -> LD4) routes
 *   through load(TREG_R0, sv) + e_push_r0().
 *
 * - v8.26.2 CORRECTNESS FIX in gen_opi(), completing v8.26.1: a THIRD
 *   left-operand state escaped both the original code and the v8.26.1
 *   normalization -- vtop[-1].r == TREG_R0|VT_LVAL, an lvalue whose
 *   ADDRESS sits in R0 (the working copy of a duplicated lvalue, e.g.
 *   "col[iter] += one" where tccgen duplicates the lvalue and leaves
 *   one copy address-in-R0; also any "*p op x" / "p[i] op x" with the
 *   address computed in R0). The v1 == TREG_R0 pre-spill treated the
 *   R0 content (the ADDRESS) as the operand VALUE: it stored the
 *   address into a temp slot that was then added to the right operand
 *   ("ADD2 24,16" = pointer + one), while the store half of the
 *   compound assign correctly went through VT_LLOCAL/ST4 -- two halves
 *   of one statement disagreeing about what slot 24 holds. Existed
 *   with and without -O (-O only fused the wrong LD into a plausible
 *   ADD2). Fix: new normalization block (a) at the very top of
 *   gen_opi, before the v8.26.1 VT_LLOCAL blocks: if the left operand
 *   is TREG_R0|VT_LVAL, save_reg_upstack(TREG_R0,0) spills and
 *   VT_LLOCAL-marks ALL R0 claimants (the store copy included, whose
 *   ST4 semantics were already correct), then the existing v8.26.1
 *   block materializes the pointed-to value (to8_byte_suffix_ld with
 *   the real pointed-to type) into a fresh slot. Order matters:
 *   block (a) may spill vtop itself, so the right-operand VT_LLOCAL
 *   block runs after it. Result for the repro: ST addr; LD4 value;
 *   ADD one; ST result; ST4 -- the dereference that was missing.
 *   Same family, wider reach than v8.26.1: every binary op whose LEFT
 *   operand is a dereference computed in R0. VT_LOCAL-only paths
 *   unchanged (one flag test, zero instructions).
 *
 * - v8.26.1 CORRECTNESS FIX in gen_opi(): VT_LLOCAL left/right operands
 *   were read as plain value slots. VT_LLOCAL means the slot holds a
 *   POINTER to the operand (save_reg_upstack spill of an lvalue address,
 *   e.g. "col[iter] += one" where both address copies become VT_LLOCAL
 *   slots); the v8.10.0 fast path accepted it but emitted an
 *   unconditional OP_LD (loading the pointer), and the generic branches
 *   (to8_spill_and_reload(c1), ADD c1, compare section, gen_opi_shift)
 *   read c1 the same wrong way - so the bug exists with and without -O;
 *   -O merely made it visible by fusing the wrong LD into a plausible-
 *   looking ADD2. Fix: one normalization at the top of gen_opi, before
 *   every dispatch - each LLOCAL operand's pointed-to value is loaded
 *   (to8_byte_suffix_ld with the REAL pointed-to type, not hardcoded
 *   LD4) into a fresh temp slot and the SValue rewritten as plain
 *   VT_LOCAL, so every existing branch sees what it was written for.
 *   The left-in-R0 pre-spill is hoisted above the normalizations (they
 *   use R0 as scratch); the right operand is normalized first (it owns
 *   R0), with a save_reg(TREG_R0) guard before the left one. VT_LOCAL-
 *   only code paths (div_simple, mul_complex2, all v8.10.0 repros) are
 *   unchanged: two register-flag tests, zero instructions added.
 *
 * - v8.26.0 new peephole to8_peephole_thread_jumps(): a jump (JCC or JRA)
 *   whose target is an unconditional JRA is retargeted to the JRA's own
 *   landing point, chains resolved through consecutive JRAs in one pass.
 *   Saves one executed instruction per taken path threaded through.
 *   Safety: only JRA is traversable (a JCC's branch depends on R0 at ITS
 *   execution point); the walk's step bound handles legal-C JRA cycles
 *   ("A: goto B; B: goto A;" - no unique landing point, `cur` left alone);
 *   a self-looping JRA is a valid landing but equals the current target
 *   (skipped, keeps the fixed point from spinning). The threaded JRA keeps
 *   is_target (may still receive other edges/fall-through) - dead labels
 *   possible, harmless per the v7.30.0 precedent. jmp_target_id >= 1
 *   guards added: 0 = never-backpatched chain, and to8_by_id(0) errors.
 *   Same guards added to to8_peephole_jump_inversion(), which called
 *   to8_by_id() unguarded (latent hard crash if an unresolving jump ever
 *   exists - hardening, possibly unreachable from tccgen today).
 *
 * - v8.25.0 R0-tracking restructured into one-invariant-per-pass passes,
 *   matching the useless_ldf() precedent: to8_peephole_useless_ld() keeps
 *   only the slot tracker, now updated by effect via the new shared
 *   predicates to8_writes_r0()/to8_reads_r0() (ST1-4/PUSHr/JCC/ITOF/F-family
 *   no longer kill the tracker despite never writing R0; raw asm() lines
 *   are a hard barrier - dead_r0_load previously scanned THROUGH them).
 *   New to8_peephole_useless_const(): drops redundant constant re-loads
 *   (LDi ARG_IMM and the LDi_0/1/m1 forms via to8_line_const_load()) across
 *   any window where R0 provably still holds the value - ST/PUSHr/JCC read
 *   R0, ADJ/PUSH/MOV/F-family never touch it. "int a = 0, b = 0;" now emits
 *   one load, not two. n one-tracker passes over one n-tracker pass: unlink
 *   never changes R0, so each pass's tracker survives its own unlinks by
 *   construction - no per-(unlink, tracker) audit, unlike the merged
 *   variant. Cross-pass chains (redundant LD masking a redundant LDi)
 *   converge through the existing fixed-point driver in one extra round;
 *   identical fixed point either way.
 *
 * - v8.24.0 new operand-less constant-load opcodes: LDi_0/LDi_1/LDi_m1
 *   (R0 = 0/1/-1) and LDFi_0/LDGi_01 (F/G = 0.0f), plus
 *   to8_peephole_cst() rewriting the corresponding 2-word LDi (ARG_IMM
 *   only - ARG_SYM is an ADDRESS and never matches) and LDFi/LDGi
 *   (ARG_FIMM) forms under -O. 
 *
 * - v8.23.0 CORRECTNESS FIX: e_op_addr()/e_push_addr() stored a raw `Sym *`
 *   on the line and re-resolved its name via get_tok_str(ln->sym->v, NULL)
 *   at render time - long after creation. If that Sym's backing memory got
 *   freed/reused by a later symbol before render ran, `ln->sym` was a
 *   dangling read: silently returns whatever symbol now occupies that slot,
 *   not the one it was created for. The comment (built immediately at
 *   creation, before anything could be reused) stayed correct throughout,
 *   which is what exposed the bug: rendered operand and comment disagreeing
 *   on the same instruction. Repro: print_time()'s three single-char
 *   literals ("h","m","s") all rendered as `_L_6` (the LAST string literal
 *   in the function) while their comments correctly read L.3/L.4/L.5. Fix:
 *   new `sym_name[32]` field, snapshotted at creation exactly like the
 *   comment already was; render now reads sym_name instead of re-deref'ing
 *   `sym`. `sym` itself is untouched and still used where only pointer
 *   IDENTITY matters (to8_same_float_load, the fmov dedup in
 *   to8_peephole_fmov) - neither dereferences it, so both stay correct.
 *
 * - v8.22.0 CORRECTNESS FIX in to8_peephole_merge_adj (v8.8.0): the four
 *   materialization sites only rewrote candidate->imm_val, leaving the ADJ
 *   at its emission position (right after the last CALL of the chain) while
 *   the "+= defer" bookkeeping applied to crossed slot lines assumed it
 *   executes at the break point. The stack was thus released too early, and
 *   every slot access between the last merged call and the break point
 *   addressed `defer` bytes too high - silently: offsets stay in range and
 *   the misread values look plausible. Repro: any -O function with calls, a
 *   label/jump closing a merge chain, and a local access after it (seen on
 *   mandel's timing printout: "t = readMillis() - t" clobbered t itself).
 *   Fix: new to8_materialize_adj() helper - all four sites now move the ADJ
 *   to the materialization point before writing its immediate; the
 *   end-of-list site needs no move (no slot access follows the last
 *   positive ADJ).
 *
 * - v8.21.0 CORRECTNESS FIX: the v8.10.0 local/local fast path in
 *   gen_opi() (`LD lslot ; <op> rslot`) writes R0 directly, bypassing
 *   gv()/get_reg() and therefore TCC's save_reg() - so a value from an
 *   *enclosing* expression already sitting in R0 could get clobbered
 *   with no spill. Repro: "iter ? (MAX_ITER-iter + ((x^y)&1))>>1 : 0"
 *   lost (MAX_ITER-iter) the moment (x^y) hit this fast path (both
 *   plain locals). Fix: save_reg(TREG_R0) at the top of the fast path
 *   (no-op if R0 isn't otherwise live, so the common case is unaffected).
 *   Same "before any gv()" pattern at ~line 3143 (v7.39.0) likely has
 *   the same bug - not yet audited/fixed.
 *
 * - v8.20.0 two warning suppressions on static/global initializers,
 *   no behavior change:
 *   1) to8_byte_swap_changes_anything: no warning when the byte swap
 *      is a no-op, i.e. bytes are palindromic (0, -1, and other
 *      symmetric values - the swap still runs, just produces the
 *      same bytes).
 *   2) No warning for TCC's anonymous L.N symbols (string literals,
 *      uninlined float/double constants, unresolvable via
 *      to8_find_global_sym_by_name since it skips anonymous syms) -
 *      still uncorrected, just silent now.
 *
 * - v8.19.0 static/global initializer byte order: reliable type detection,
 *   then correction where safe, warning where not. Two changes bundled in
 *   this revision, the second built directly on the first.
 * 
 *   1) NEW to8_find_global_sym_by_name, replacing the previous unreliable
 *      approach of trying to infer a global's C type from its ELF/section
 *      data alone (size and address only, no type info survives that
 *      path). Walks global_stack directly, matching by name (bare name,
 *      stripping a leading '_') and skipping VT_FUNC entries - the same
 *      Sym structure TCC's own front-end already builds and trusts
 *      everywhere else. Confirmed on the to8-tst.c reference case
 *      (f, d, i, sh, s, ch, pi) that lookup succeeds for every symbol and
 *      returns the correct declared CType in each case.
 * 
 *   2) NEW to8_type_is_real_pointer / to8_innermost_elem_type, closing a
 *      confusion between VT_PTR (real pointer, address must be relocated)
 *      and VT_PTR|VT_ARRAY (array, decays to a pointer type in C's type
 *      system but is actually inline byte data with no relocation
 *      involved). Without this distinction, an array of int would have
 *      been misclassified as a pointer and left uncorrected. Arrays now
 *      resolve through to their element type before the byte/pointer/
 *      scalar classification below is applied.
 * 
 *   Combined effect at the to8_flush_pending_data call site: every
 *   initialized global is now classified as byte-only (char/bool, scalar
 *   or array - left untouched, no warning, already correct), a real
 *   pointer (left untouched, tcc_warning: relocation not preserved), or
 *   a recognized multi-byte scalar/array element (short/int/float/
 *   long long/double - byte order corrected at print time via the new
 *   to8_elem_byte_size / to8_emit_fcb_bytes, tcc_warning: byte order
 *   auto-corrected). An unrecognized type or a size that isn't a clean
 *   multiple of its element width falls back to untouched + warning,
 *   never guessed.
 * 
 *   Verified on the full to8-tst.c reference set: `i` (0x01020304) now
 *   emits FCB 1,2,3,4 and `sh` (0x0102) emits FCB 1,2 (both correct
 *   big-endian order, previously reversed), `f` and `d` emit their IEEE
 *   bytes correctly reordered as a single 4- and 8-byte group
 *   respectively, `s` (char[4]) and `ch` (char) are emitted unchanged
 *   with no warning, and `pi` (pointer) is left unchanged with its
 *   warning intact. Byte-order correction only reorders bytes already
 *   present - it does not perform the separate, still-pending IEEE to
 *   EXTRAMON float format conversion (documented at v7.20.0 above),
 *   which remains the responsibility of the real 6809 LDF/LDG/STF/STG
 *   implementation.
 *
 * - v8.18.0 four independent changes bundled in this revision.
 *
 *   1) CORRECTNESS FIX in gen_opi() - a global variable's value was
 *   silently replaced by 0 whenever it appeared as the "constant" side
 *   of a commutative or non-commutative arithmetic op. The "v1 ==
 *   VT_CONST" tests (deciding whether the left operand can be folded
 *   into a single-instruction immediate form) checked only VT_VALMASK,
 *   never excluding VT_SYM. A global's SValue also satisfies VT_CONST
 *   (its address is link-time-known) while carrying VT_SYM - c1 (.c.i)
 *   in that case holds the symbol's addend (0 for a plain scalar),
 *   never its runtime value. "5 * Int_1_Loc" compiled to "LDi 5 ; MULi
 *   0" instead of loading Int_1_Loc's real value and multiplying by 5.
 *
 *   Fixed by splitting each "v1 == VT_CONST" check into two cases: a
 *   true literal (!(vtop[-1].r & VT_SYM), unchanged, still folds to a
 *   single e_op_imm) and a global symbol (vtop[-1].r & VT_SYM, new:
 *   spill the right operand already in R0, call load(TREG_R0, vtop -
 *   1) - the SAME dispatch function used everywhere else in this
 *   backend to resolve any SValue correctly by type/addressing-mode -
 *   then combine via the slot form). Applies to the commutative branch
 *   (ADD, MUL, AND, OR, XOR) and the non-commutative branch (SUB, DIV,
 *   MOD), which had the identical blind spot.
 *
 *   Confirmed on Dhrystone: "Int_3_Loc = 5 * Int_1_Loc - Int_2_Loc;"
 *   (Int_1_Loc=2, Int_2_Loc=3) now correctly compiles to a genuine
 *   LD4m _Int_1_Loc before the multiply, producing Int_3_Loc=7 instead
 *   of silently computing against a phantom 0. Verified without -O to
 *   rule out any peephole-pass involvement - this is a gen_opi()-level
 *   bug, present with or without optimization.
 *
 *   2) OP_MUL's rendered mnemonic changed from "MUL" to "MUL_". The
 *   real 6809 has a native MUL instruction (unsigned 8x8->16 multiply,
 *   D = A*B) - this backend's own OP_MUL mnemonic (R0 *= slot) collided
 *   textually with it. Renamed the VM-side macro (to8-vm.asm) and
 *   to8_opcode_name()'s string together, so every generated listing and
 *   every .asm invocation of the VM-level multiply now reads MUL_,
 *   never MUL. No other arithmetic mnemonic in the family (ADD, SUB,
 *   AND, OR, XOR, DIV, MOD, UDIV, UMOD, SHL, SHR, SAR, CMP, UCMP) needed
 *   this treatment - none of them collide with a native 6809 opcode.
 *
 *   3) OP_SBR/OP_SBRi/OP_SBRr renamed to OP_CALL/OP_CALLm/OP_CALLr. Pure
 *   renaming, no behavior change - SBR ("subroutine branch") is
 *   replaced by the more standard CALL naming throughout: the enum,
 *   to8_opcode_name(), bare_comment(), slot_comment(), addr_comment(),
 *   the peephole whitelists (to8_stops_fmov_scan(),
 *   to8_peephole_useless_ldf()), and the corresponding to8-vm.asm
 *   macros/labels (opSBR* -> opCALL*, SBR/SBRi/SBRr -> CALL/CALLm/
 *   CALLr). Every previously generated listing showing SBR/SBRi/SBRr is
 *   textually stale under this revision - same call semantics, new
 *   name only.
 *
 *   4) OP_LD1U/OP_LD2U/OP_LD1Ur/OP_LD2Ur/OP_EXT1U/OP_EXT2U renamed to
 *   OP_LDu1/OP_LDu2/OP_LDu1r/OP_LDu2r/OP_EXTu1/OP_EXTu2. The U
 *   (unsigned) marker moves from a trailing suffix to immediately
 *   after the LD/EXT root, ahead of the size digit - purely a naming
 *   convention shift for readability (LDu1 reads as "load unsigned, 1
 *   byte" instead of "load 1 byte, unsigned" via LD1U), no behavior
 *   change. Applies uniformly to the enum, to8_opcode_name(),
 *   to8_size_name(), slot_comment(), addr_comment(), bare_comment(),
 *   to8_bytesuffix_ld()/to8_bytesuffix_ldr(), every peephole pass that
 *   pattern-matches on these opcodes by name (to8_peephole_dead_r0_
 *   load(), to8_peephole_ld_deref(), to8_peephole_ext()), and the
 *   to8-vm.asm macros (LD1U/LD1Ur -> LDu1/LDu1r, etc.).
 *
 * - v8.17.0 fixed load() and store() calling slot-only opcodes with a
 *   global symbol's address instead of a slot number. Fixed by adding
 *   LD1m/LD1Um/LD2m/LD2Um/LD4m/ST1m/ST2m/ST4m - a dedicated family for
 *   fixed global addresses resolved at link time, mirroring the
 *   already-established float m family (LDF4m/LDG4m/STF4m/STG4m).
 *   Like their float counterparts, these are NOT a dual-mode "slot-or-
 *   symbol" variant of the plain family - LDF4/LD1/etc. read/write a
 *   SLOT only, LDF4m/LD1m/etc. read/write a fixed GLOBAL ADDRESS only;
 *   each opcode has exactly one addressing role, never both.
 *   load()/store()'s VT_CONST branches now emit a single dedicated
 *   instruction each.
 *   VM-side handlers for the new integer opcodes still need to be
 *   written in to8-vm.asm, mirroring LDF4m/STF4m's existing structure -
 *   tracked as a follow-up, not yet implemented.
 *
 * - v8.16.0 removed the per-opcode whitelist for the "0," high-word
 *   prefix on symbol-address operands (ARG_SYM) - it started as an
 *   OP_LDi-only special case (v8.15.0), then grew to cover the *i
 *   family after ADDi with global[index] surfaced the same bug, and
 *   would have missed the float dereference family (LDF4m/LDG4m/LDF8m/
 *   LDG8m/STF4m/STG4m/STF8m/STG8m) too, none of which are *i-suffixed
 *   yet all carry a symbol+offset address exactly like LDi/PUSHi.
 *   An address is a 32-bit value by the ISA's own definition, so its
 *   rendering width cannot depend on the opcode carrying it - the
 *   generator now ALWAYS renders "0,_name" for ARG_SYM, no exceptions.
 *   Correspondingly, every VM handler receiving a symbol-sourced
 *   address must pop both words and use only the low one (this flat,
 *   no-banking memory model never needs the high word, always 0) -
 *   opCALLm fixed (pulu d,x instead of pulu x); the LDF4m/LDG4m/LDF8m/
 *   LDG8m/STF4m/STG4m/STF8m/STG8m family needs the same audit and is
 *   tracked as a follow-up, not yet verified against the new 2-word
 *   emission. 
 *
 * - v8.15.0 fixed ARG_SYM rendering: the "0," high-word prefix was
 *   hardcoded to OP_PUSHi only, so OP_LDi with a symbol operand (e.g.
 *   loading the address of a global buffer used to fake malloc, like
 *   m1/m2 in the Dhrystone port) rendered as a single word ("opLDi,_m1")
 *   instead of two ("opLDi,0,_m1") - inconsistent with OP_LDi's own
 *   plain-immediate form, which has always rendered as 2 words since
 *   v7.40.0. Both forms represent the same 32-bit value per the ISA
 *   comment ("R0 = immediate, OR R0 = address of a global symbol - a
 *   compile/link-time-known value either way"), so they must occupy the
 *   same width. Fixed by extending the "0," prefix condition to OP_LDi
 *   alongside OP_PUSHi. OP_CALLm (and other jump/call-target opcodes)
 *   deliberately left untouched - a call target is a resolved label, not
 *   a 32-bit VM value, and correctly renders as a single word.
 *
 * - v8.14.1 added out_comment_sep(), used wherever a line comment's ';'
 *   is emitted after out_pad_to(TO8_COMMENT_COL). out_pad_to() is a no-op
 *   once g_col has already reached or passed the target column (e.g.
 *   after a long symbol name), which left the ';' glued directly to the
 *   previous character with no separating whitespace - some assemblers
 *   require at least one blank before a comment marker and reject lines
 *   like "foo*;comment" outright. out_comment_sep() pads normally when
 *   there's room, and falls back to a single explicit space otherwise,
 *   guaranteeing the separator in both cases.
 *
 * - v8.14.0 fixed to8_flush_pending_data silently skipping every symbol
 *   in a .bss section (SHT_NOBITS) - uninitialized globals like Int1Loc
 *   in dhry2.c never appeared in the generated asm at all. Fixed by
 *   walking bss symbols too and emitting explicit "FCB 0,0,0,..." for
 *   their full size, instead of reading (nonexistent) backing bytes from
 *   sec->data. Chosen over RMB specifically because it also guarantees
 *   zero-initialization at assemble time, with no need for a separate
 *   crt0 bss-clear loop - C's requirement that uninitialized globals
 *   start at 0 is satisfied directly by the emitted bytes. Trade-off:
 *   larger object file (zeros are now stored, not just reserved) - an
 *   acceptable cost given this backend's pseudo-asm/pedagogical nature. 
 *
 * - v8.13.0 fixed "Function X has too many slots" false failures caused
 *   by to8_peephole_merge_adj (v8.8.0) deferring ADJ releases too far.
 *   Two independent overflow paths existed, both landing in out_slot's
 *   signed-byte range check - fixed together, since either alone still
 *   left the other failing (confirmed on dhry_1.c: main, offset=236 with
 *   neither guard, offset=172 with only the slot guard, 0 with both).
 *   1) Slot guard: applying `defer` to an ARG_SLOT/ARG_SLOT2 crossed
 *      while a release is pending can push g_frame_size+slot+push_depth
 *      out of range, especially in large-frame functions where the base
 *      offset alone is already close to the limit.
 *   2) ADJ guard: the merged ADJ's own immediate is rendered through the
 *      same out_slot check (leas n,s shares the 6809's signed-byte
 *      postbyte with ordinary ,s addressing) - a long chain of merged
 *      calls with no local access in between can overflow defer with
 *      no ARG_SLOT ever crossing it to trigger guard 1.
 *   Fix: both cases now flush the pending candidate immediately -
 *   materializing what's safely accumulated so far - instead of letting
 *   defer grow unchecked. Costs at most one extra ADJ per overflow point,
 *   in exchange for never emitting an out-of-range offset.
 *
 * - v8.12.0 two runtime asm fixes found while testing esc(GFX_MODE_BM4).
 *   1) PUSHi macro referenced only \0 (its own first param, literal 0)
 *      and hardcoded an extra 0 before it, discarding \1 (the actual
 *      value) entirely - every push of a non-trivial constant as a
 *      function-call argument silently became opPUSHi,0,0. Masked until
 *      now because cursor(0)/border(0) happen to genuinely push 0. Fixed
 *      to reference both: fdb opPUSHi,\0,\1.
 *   2) opUMODi branched to opMODa (the SIGNED routine) instead of
 *      opUMODa - a leftover from copy-pasting opMODi's definition
 *      without updating the label. unsigned int % constant would
 *      silently apply signed-division sign correction, wrong for any
 *      operand above INT_MAX. opUDIVi/opUDIV2/opUMOD2 were unaffected -
 *      only this one label was mistyped. Fixed: bra opUMODa.
 *
 * - v8.11.0 fixed TOK_UDIV/TOK_UMOD being routed to the same OP_DIV/OP_MOD
 *   as signed division in to8_get_arith_ops - confirmed by direct compiler
 *   output showing udiv_simple/umod_simple emitting DIV2/MOD2, identical
 *   to their signed counterparts, meaning any unsigned operand above
 *   INT_MAX was divided/modulo'd as if negative.
 *
 *   The runtime side (opUDIV/opUDIV2/opUDIVi and opUMOD/opUMOD2/opUMODi
 *   in the 6809 asm library) was already present and correct - both share
 *   opUDIVy the same way opDIV/opMOD do, opUDIV applies an unconditional
 *   bit-fixup on the raw quotient (an artifact of the shift-subtract
 *   algorithm, not a sign correction), opUMOD just copies the remainder
 *   from R1. These routines sat unused: the gap was entirely on the
 *   compiler side, with no OP_UDIV/OP_UMOD (nor _i/_2 variants) in the
 *   opcode enum, so to8_get_arith_ops had nowhere to route TOK_UDIV/
 *   TOK_UMOD except back to the signed opcodes.
 *
 *   Added OP_UDIV/OP_UMOD/OP_UDIVi/OP_UMODi/OP_UDIV2/OP_UMOD2 to the enum,
 *   routed TOK_UDIV/TOK_UMOD to them in to8_get_arith_ops, added them to
 *   to8_op2_variant (LD+op -> OP2 fusion, same rationale as v8.9.0's
 *   DIV/MOD fix) so the v8.10.0 two-slot fast path also benefits unsigned
 *   ops, and added their mnemonics/comments to to8_opcode_name/op2_comment.
 *
 *   udiv_simple(a,b){return a/b;} now compiles to UDIV2 4,8; RET (2
 *   instructions, correct for all unsigned values) instead of the
 *   incorrect DIV2 4,8; RET.
 *
 * - v8.10.0 new fast path in gen_opi for the case where BOTH operands are
 *   plain, unmodified local slots (VT_LOCAL/VT_LLOCAL, no symbol). Checked
 *   right after v1/c1 capture, before any gv() call - gv(RC_INT) on the
 *   right operand would otherwise force it into R0 and erase the fact
 *   that it already lived at a stable, directly-addressable slot.
 *
 * - v8.10.0 new fast path in gen_opi for the case where BOTH operands are
 *   plain, unmodified local slots (VT_LOCAL/VT_LLOCAL, no symbol). Checked
 *   right after v1/c1 capture, before any gv() call - gv(RC_INT) on the
 *   right operand would otherwise force it into R0 and erase the fact
 *   that it already lived at a stable, directly-addressable slot.
 *
 *   Before this fix, a non-commutative op with two simple slot operands
 *   (e.g. "a / b", "a % b", "a - b") unconditionally went through
 *   to8_spill_and_reload: right operand forced into R0 by the generic
 *   gv(RC_INT) call, then spilled to a fresh temp slot so the left
 *   operand could be reloaded into R0 for the (order-sensitive) op.
 *   div_simple(a,b){return a/b;} compiled to 5 instructions: ADJ -4;
 *   MOV temp,b; DIV2 a,temp (fused by to8_peephole_op2, see v8.9.0);
 *   ADJ 4; RET. Commutative ops never paid this cost, since reordering
 *   is free for them - mul_simple(a,b){return a*b;} was already 2
 *   instructions (MUL2 b,a; RET).
 *
 *   The new fast path emits LD left ; <op> right directly for BOTH
 *   commutative and non-commutative ops uniformly - neither operand is
 *   ever routed through R0 in a way that would need a later role swap,
 *   so there's nothing commutativity-specific left to handle here. The
 *   existing to8_peephole_op2 still performs the final LD+OP -> OP2
 *   fusion exactly as before, unchanged. div_simple now compiles to 2
 *   instructions (DIV2 a,b; RET), matching mul_simple.
 *
 *   Symmetric to the v7.39.0 fix (kept, unmodified, right below this
 *   block), which handles the case of a constant right operand for
 *   non-commutative ops without spilling it to a temp first. The two
 *   fast paths are mutually exclusive by construction (one requires the
 *   right operand to be a slot, the other requires it to be a constant)
 *   so their relative order doesn't affect correctness.
 *
 * - v8.9.0 enabled OP_DIV2/OP_MOD2 in to8_op2_variant, closing a gap found
 *   while auditing which enum opcodes were actually reachable from genopi.
 *   Both were already declared in the ISA (OP_DIV2, R0 = slotA / slotB;
 *   OP_MOD2, R0 = slotA % slotB) and documented in the enum comment, but
 *   to8_op2_variant explicitly excluded OP_DIV/OP_MOD from the LD+OP ->
 *   OP2 fusion that to8_peephole_op2 performs for every other commutative
 *   and comparison opcode - the original comment worried about "division
 *   by zero trap, quotient AND remainder coupled on the future real 6809
 *   implementation". That concern is real for the eventual native 6809
 *   codegen, but irrelevant at this pseudo-asm level: fusing LD slotA;
 *   DIV slotB into DIV2 slotA,slotB changes neither the division-by-zero
 *   behavior (still undefined in C either way) nor the quotient/remainder
 *   coupling (opDIV/opMOD in to8-vm.asm already compute both independently
 *   via the shared opUDIVy helper, regardless of fusion). The real 6809
 *   backend will need to re-examine this fusion on its own terms when it
 *   exists - noted in a comment left in place.
 *
 *   Two related gaps fixed at the same time, found by the same audit:
 *   1) to8_opcode_name had no case for OP_DIV2/OP_MOD2 - since nothing
 *      ever produced them, this silently fell through to the "?" default
 *      and would have printed a broken mnemonic the moment fusion was
 *      enabled. Added "DIV2"/"MOD2".
 *   2) op2_comment had the same gap - added "R0 = %s / %s" and
 *      "R0 = %s %% %s" comment templates, matching the style of every
 *      other OP2 variant.
 *
 *   Confirmed via full audit of every enum opcode against its emission
 *   site that OP_FSGN is the only remaining intentionally-unreachable
 *   opcode - explicitly marked "reserved, not yet emitted" in the ISA
 *   comment, with no peephole or genopf path anywhere near it, unlike
 *   OP_DIV2/OP_MOD2 which had a real (if disabled) production path.
 *   Left untouched - it awaits a future genopf shortcut for x<0?-x:x-style
 *   idioms, not a fusion gap.
 *
 * - v8.8.0 new peephole to8_peephole_merge_adj, called once after the
 *   fixed-point loop (not idempotent, would double-correct push_depth
 *   on re-entry). Merges chains of positive ADJ (call-arg releases)
 *   into the last one of the chain, carrying the cumulative amount -
 *   the last survives, not the first, so SP is never released before
 *   the corresponding args are actually popped.
 *
 *   ARG_SLOT/ARG_SLOT2 operands crossed while a release is pending get
 *   push_depth bumped by the deferred amount, keeping local/parameter
 *   addressing correct (covers OPCALL-via-slot too, no special case
 *   needed). ARG_JMP or a jump target resets/finalizes the pending
 *   candidate immediately, since a taken branch could skip the
 *   instruction meant to perform the deferred release.
 *
 *   Negative ADJ (prologue frame allocation) is left untouched: it's
 *   already accounted for separately via gframesize, and folding it
 *   into defer would corrupt any access happening before the first
 *   call. Comment is regenerated on the surviving ADJ to avoid a
 *   stale "sp += N".
 * 
 * - v8.7.0 two fixes.
 *   1) Labels are now globally unique: to8_render_line prints
 *      "_<funcno>_<id>" (hex, new helper to8_print_local_label)
 *      instead of bare "_<id>". gnextid resets to 0 per gfuncprolog,
 *      so two functions could reuse the same label text once
 *      concatenated - caused "Multiply Defined Symbol". to8_func_no
 *      is a per-function serial, incremented once in gfuncprolog,
 *      never reset - cheap and collision-free across the whole file.
 *   2) to8_peep_hole_ext now mutates cur in place instead of
 *      allocating a new to8line and unlinking cur - same fix as
 *      to8peepholemov (v7.31.1), to8peepholeldderef (v7.24.0),
 *      to8peepholecommute (v7.25.1). Old version dropped cur's label
 *      if cur was a jump target, since the fused line had no redirect
 *      back to cur's id. !cur->istarget removed accordingly.
 *      !nxt->istarget unchanged, still required for the symmetric case.
 * 
 * - v8.6.1: use '*' for comments instead of ';'
 *
 * - v8.6.0: to8_peephole_float_store_dup() now performs a real forward
 *   scan instead of firing only on strictly adjacent STF4/STF8 pairs -
 *   same limitation and same fix as v8.5.0's to8_peephole_fmov()
 *   extension, reusing the identical to8_stops_fmov_scan() helper.
 *  
 *   Found while reviewing mandel3()'s chained assignment
 *   "x = y = x2 = y2 = 0;": the front-end emits four consecutive STF4
 *   stores, but to8_peephole_mov()'s own LD/ST fusion had already
 *   turned "x2 = y2" into a MOV between the first and third STF4,
 *   breaking the strict adjacency the old store-dup pass required.
 *   "STF4 8 (y2) ; MOV 12,8 (x2) ; STF4 16 (y) ; MOV 20,16 (x)" left
 *   the second STF4 (slot 16) unconverted, since its only adjacent
 *   neighbor going backward was a MOV, not a STF4.
 *  
 *   With the scan, "STF4 16" now finds "STF4 8" past the intervening
 *   MOV (transparent - it never touches F) and becomes "MOV 16,8".
 *   The existing do/while in to8_peephole_run() converges this over
 *   two internal iterations: pass 1 still only catches the directly-
 *   reachable STF4 for a given cur; pass 2, run because pass 1 already
 *   reported changed=1, resumes from the same cur with the newly-
 *   created MOV now transparent, reaching the next STF4 in the chain.
 *   No changes needed to the driver loop itself.
 *  
 *   Example (mandel3(), x=y=x2=y2=0):
 *       STF4    8       ; y2 = F
 *       MOV     12,8    ; x2 = y2
 *       STF4    16      ; y = F
 *       MOV     20,16   ; x = y
 *   becomes:
 *       STF4    8       ; y2 = F
 *       MOV     12,8    ; x2 = y2
 *       MOV     16,8    ; y = y2
 *       MOV     20,16   ; x = y
 *
 * - v8.5.0: to8_peephole_fmov() now performs a real forward scan
 *   instead of firing only on strictly adjacent lines. The v8.4.0
 *   version required "LDF* X ; LDG* X" back-to-back; any intervening
 *   instruction - even a plain integer comparison or a conditional
 *   jump with no side effect on F - silently defeated the fusion.
 *
 *   Reuses the same "does this opcode write F" classification already
 *   established in to8_peephole_useless_fload() (v8.1.x), factored out
 *   as to8_stops_fmov_scan(): LDF* /FADD/FSUB/FMUL/FDIV/FSCALEi/ITOF (all
 *   redefine F) and CALL/CALLm/CALLr (opaque - the callee may use F/G
 *   arbitrarily) stop the scan. Everything else - STF4/STF8/STF4m/
 *   STF8m (read F, never write it), FCMP/FSGN/FTOI (read F, write only
 *   R0), all integer instructions, and every jump (reads only R0's
 *   sign) - is transparent and the scan continues through it.
 *
 *   !scan->is_target stops the scan for the usual reason: a jump
 *   landing directly on the G-load may arrive with F holding a value
 *   unrelated to the LDF* this pass is tracking.
 *
 *   Example:
 *       LDF4    24      ; F = x
 *       CMP2    8,4     ; unrelated integer comparison
 *       JGE     @47     ; unrelated conditional jump
 *       LDG4    24      ; G = x
 *   becomes:
 *       LDF4    24      ; F = x
 *       CMP2    8,4
 *       JGE     @47
 *       FMOV            ; G = F
 *   a fusion the strictly-adjacent v8.4.0 version could never reach.
 *
 * - v8.4.0: new peephole to8_peephole_fmov(). Collapses "LDF* X ;
 *   LDG* X" (F loaded first, then G loaded with the IDENTICAL address
 *   or immediate value right after) into "LDF* X ; FMOV" - the second
 *   memory load is replaced by a cheap register-to-register copy
 *   (G := F), avoiding a redundant memory access for a value F already
 *   holds.
 *   
 *   Found while reviewing mandel()'s self-multiply pattern (x*x, y*y):
 *   gen_opf()'s left-operand loading (to8_load_fg) has no way to know,
 *   at codegen time, that the left and right operands of an expression
 *   like "x*x" happen to be the exact same slot - it loads each
 *   occurrence independently, once into F (the right operand, via
 *   gv(RC_FLOAT)) and once into G (the left operand). The two loads are
 *   structurally identical (same opcode family, same slot/symbol/
 *   immediate), and F already holds the value the second load would
 *   fetch again from memory.
 *   
 *   Implemented via to8_g_counterpart(), a small table pairing each F
 *   load opcode with its G equivalent (OP_LDFi/OP_LDGi, OP_LDF4/OP_LDG4,
 *   OP_LDF8/OP_LDG8, OP_LDF4m/OP_LDG4m, OP_LDF8m/OP_LDG8m). The pass only
 *   fires on DIRECTLY ADJACENT lines (nxt == cur->next) - unlike most
 *   other peepholes in this file, no scanning loop is needed, since
 *   adjacency alone guarantees nothing else could have touched F in
 *   between. The only remaining hazard is a jump landing directly on
 *   the second load (skipping the first): guarded by the usual
 *   !nxt->is_target check, same precedent as to8_peephole_mov()/
 *   to8_peephole_ld_deref().
 *   
 *   One-directional by construction: OP_FMOV only ever computes
 *   G := F, never the reverse, so "LDG* X ; LDF* X" (G loaded first)
 *   is NOT touched by this pass - there is no "F := G" opcode to
 *   express that direction, consistent with G being write-only/never a
 *   result destination throughout this backend's F/G design (see the
 *   v8.0.0 changelog entry above).
 *   
 *   Example (mandel(), x*x):
 *       LDF4    24      ; F = x
 *       LDG4    24      ; G = x
 *       FMUL            ; F = G * F
 *   becomes:
 *       LDF4    24      ; F = x
 *       FMOV            ; G = F
 *       FMUL            ; F = G * F
 *   trading one memory read for one register-to-register copy.
 *   
 *   Runs under -O only, like every other peephole pass in this file
 *   (gated by tcc_state->optimize via to8_peephole_run()'s early
 *   return). Complementary to, not overlapping with,
 *   to8_peephole_useless_fload() (v8.1.x): that pass removes a
 *   redundant RELOAD into the SAME register that already holds the
 *   value; this one propagates a value ALREADY in F across to G
 *   instead of re-fetching it from memory.
 *
 * - v8.3.0: Extended optim to replace STF8 by the two MOV.
 *
 * - v8.2.0: Peephole optim to replace STF4 by the faster MOV.
 *
 * - v8.1.0: Added FSCALEi.
 *
 * - v8.0.0: MAJOR BREAKING CHANGE - the single shared float accumulator
 * F0 (width tracked externally by the caller) is replaced by two
 * dedicated registers, F and G, on three orthogonal axes: register
 * (F/G), width (4=float/8=double), addressing mode (i=immediate,
 * plain=own-slot value, m=pointer/symbol dereference). All binary
 * arithmetic is now pure register-to-register: F = G op F, result
 * always landing in F. G is write-only from this backend's
 * perspective - loadable from immediate/slot/pointer, but never
 * storable back to memory and never a result destination.
 *
 * Motivation: reviewing a generated mandel() listing (2026-08-21)
 * found two classes of redundant instructions inherent to the old
 * single-accumulator design: (1) spilling a literal constant to a
 * temp slot purely to satisfy CMPF/CMPG's slot-only comparison
 * operand, and (2) spilling a just-loaded value to a temp slot
 * purely to re-read it as the second operand of ADDF/MULF/etc. in
 * self-combining expressions like x*x. Both patterns are structurally
 * impossible once the two operands live in independent registers.
 *
 * Immediates are now 32-bit float only (OP_LDFi/OP_LDGi) - there is
 * no 8-byte immediate form. This backend's F/G registers are 32-bit
 * only; "double" only ever exists in memory. A double C constant is
 * never baked into an instruction: it is always read through memory
 * (OP_LDF8m/OP_LDG8m) and narrowed to the register's actual 32-bit
 * representation by the eventual real 6809 implementation of those
 * opcodes, symmetric to the existing IEEE<->EXTRAMON conversion
 * already documented at OP_LDF4/OP_LDF8 above. OP_STF8/OP_STF8m widen
 * back to 8-byte IEEE on the way out. to8_render_line()'s ARG_FIMM
 * case is simplified accordingly: it always renders a 2-word float
 * (out_float()), never the old 4-word out_double() path, since
 * ARG_FIMM is now exclusively used by OP_LDFi/OP_LDGi.
 *
 * OP_TSTF (R0 = sign(F)) is reserved in the ISA for a future
 * peephole/codegen shortcut on the extremely common x==0/x>0/x<0 and
 * if(x) idioms; gen_opf() does not emit it yet in this revision.
 *
 * G is deliberately kept OUT of TCC's register-class system (no
 * TREG_G, no RC_G bit in reg_classes[]) - TCC's binary-op codegen
 * never materializes the LEFT operand into a register before calling
 * gen_opf() (only the RIGHT operand, via gv(RC_FLOAT)), so a TCC-
 * visible G would gain nothing; worse, G's write-only/non-storable
 * nature would violate the symmetry TCC's generic allocator assumes
 * of any register class it manages, echoing the R1 lesson from
 * v7.38.0 (a second integer register that was fully wired into the
 * class system and turned out to be entirely dead code in practice).
 *
 * Real correctness fix folded into this rewrite: the old gen_opf()'s
 * comparison branch only reloaded the LEFT operand into the register
 * when it was VT_LOCAL/VT_LLOCAL - a left operand that was itself a
 * VT_CONST (e.g. "3.0 < x") silently compared the RIGHT operand
 * against itself, since no reload ever happened. The new
 * to8_load_fg() helper (shared with load()) handles VT_LOCAL/
 * VT_LLOCAL/VT_CONST uniformly, so this gap no longer exists.
 *
 * to8_peephole_dead_r0_load()'s whitelist is updated to the new F/G
 * opcode names. OP_CMPF and OP_TSTF remain deliberately EXCLUDED from
 * it, exactly like the old OP_CMPF/OP_CMPG were - both write a signed
 * result into R0 and must stop the dead-load scan like any other
 * R0-writing instruction.
 *
 * BREAKING: every previously generated listing is invalid under this
 * revision - OP_LDF/OP_LDG/OP_STF/OP_STG/OP_ADDG/OP_SUBG/OP_MULG/
 * OP_DIVG/OP_CMPG no longer exist, and OP_LDF4/OP_LDF8/OP_STF4/OP_STF8
 * change MEANING (own-slot value instead of pointer dereference - the
 * old dereference role moves to the new *m-suffixed opcodes). This is
 * why this revision bumps the MAJOR version instead of a patch/minor
 * bump.
 * 
 * - v7.40.0: imm/fimm operand rendering now splits into 16-bit words
 *   instead of printing a single decimal number, matching the target's
 *   native word size. ARG_IMM (plain int immediates, e.g. OP_LDi,
 *   OP_ADDi) always renders as 2 words (a C int is 32 bits = 2*16).
 *   ARG_FIMM renders as 2 words for float (OP_LDFi, 32 bits) or 4
 *   words for double (OP_LDGi, 64 bits) - the word count follows the
 *   operand's own width, not a fixed rule.
 *
 *   Each word is extracted via mask/shift on a fixed-width unsigned
 *   integer obtained through memcpy(&bits, &v, sizeof bits) - not
 *   through raw byte-pointer arithmetic - to make the extraction
 *   itself trivially correct and self-documenting (bits & 0xFFFF,
 *   bits >> 16, etc.), regardless of host byte order.
 *
 *   For float/double specifically, v8.35.5 REVERSED the word order
 *   (this superseded the original v7.40.0 decision to keep the host's
 *   little-endian byte sequence and "punt" byte-order to the VM: the
 *   VM's opLDFb/opLDGb do convert IEEE->MBF, but they read the IEEE
 *   bytes BIG-ENDIAN - LDD ,Y - exactly like FDB storage and the
 *   symmetric opSTF4/opLDF4 slot memory, so little-endian bytes for
 *   1.0f (00,00,80,3F) actually loaded as $0000 = zero). The words
 *   are now built from the REVERSED byte pairs, each pair still read
 *   as a big-endian 16-bit value: since FDB stores each word
 *   big-endian at consecutive addresses, 1.6f (LE bytes
 *   CD,CC,CC,3F) renders as $3fcc,$cccd and FDB stores the
 *   big-endian IEEE sequence 3F,CC,CC,CD in 6809 memory.
 *
 *   out_int16() picks decimal or $hex per-word, whichever renders
 *   SHORTER (both candidates are formatted and compared by string
 *   length, not a fixed magnitude threshold - see its own comment).
 *
 * - v7.39.0: new fast path in gen_opi() for non-commutative ops (SUB,
 *   DIV, MOD, and their unsigned UDIV/UMOD variants) with a constant
 *   RIGHT-hand operand - the extremely common "variable - constant"
 *   shape (e.g. "d - 1", "p - 1", "i % 10", "return d-1;").
 *
 * - v7.38.0: removed all dead code related to the virtual R1 register.
 *   RC_INT has been #define'd to RC_R0 alone since early on, which means
 *   gv(RC_INT) can never return TREG_R1 - no caller of load()/store()
 *   ever forces r == TREG_R1 explicitly either. Every branch conditioned
 *   on TREG_R1 was therefore unreachable dead code, confirmed by
 *   re-testing swap()/copy()/f()/g()/h()/mul_complex2()/__qsort(): all
 *   listings are byte-for-byte identical before and after this cleanup.
 *
 *   Removed:
 *   - RC_R1 and the TREG_R1 enum value (NB_REGS: 3 -> 2, reg_classes[]
 *     now holds only RC_R0/RC_FLOAT).
 *   - to8_r1_slot() and its backing r1_shadow_slot/r1_shadow_valid
 *     shadow-slot machinery.
 *   - load()'s TREG_R0<->TREG_R1 short-circuit pair, and its whole
 *     save_slot mechanism (it existed solely to preserve R0 across the
 *     r == TREG_R1 case at function exit).
 *   - store()'s three "if (r == TREG_R1) e_op_slot(OP_LD, ...)" reload
 *     guards, and the from_pool/addr_slot ternaries in both the float
 *     store branch and the fr != TREG_R0 indirect-store branch.
 *   - gen_opi_shift()/gen_opi(): four "(v1 == TREG_R1) ? to8_r1_slot()
 *     : c1" ternaries collapsed to plain "c1", since v1 can only ever
 *     be TREG_R0 or a VT_CONST/slot value at those points.
 *
 *   Purely a simplification/readability pass - zero effect on emitted
 *   code, since none of this logic was ever exercised. R1 remains
 *   documented in the "Architecture" note below purely as a historical
 *   marker of the original two-integer-register design that was never
 *   completed; a future backend revision may either resurrect it as a
 *   real second register or drop the architecture comment entirely.
 *
 * - v7.37.0: gfunc_call() argument-pushing loop - the VT_SYM branch
 *   (pure symbol-address argument, e.g. &L.3 for a string literal)
 *   used to materialize the address in R0 via e_op_addr(OP_LDi, ...)
 *   then push_r0(). Replaced with a direct e_push_addr(sym, c) call,
 *   saving 1 instruction per call site (puts("...") and any &symbol
 *   argument). to8_render_line()'s ARG_SYM case already renders any
 *   opcode generically, including PUSHi - no rendering change needed.
 *
 * - v7.36.0: fix gfunc_prolog() struct-return test. VT_STRUCT (7) is a
 *   VT_BTYPE enum value, not an isolated bit - "t & VT_STRUCT" matched
 *   any return type whose low bits overlap 0b111 (int, char, short,
 *   ptr...), reserving a bogus extra PTR_SIZE before the first param
 *   and shifting every param[] index by one. void-returning functions
 *   (VT_VOID=0) were immune, which is why _copy/_swap looked fine while
 *   _h/_f/_g/mul_simple didn't. Fixed: (func_vt.t & VT_BTYPE) == VT_STRUCT.
 * 
 * - v7.35.0: local[] and param[] indices in listing comments are now
 *   plain slot counts (byte offset / TO8_STACK_ALIGN), 0-based,
 *   instead of raw byte offsets. The first local (slot == -4) shows
 *   as local[0]; the first parameter (slot == PTR_SIZE, right after
 *   the return address) shows as param[0]. Gaps in the sequence are
 *   accepted wherever a value wider than one 4-byte slot is involved
 *   (a double/long long local, or a hidden struct-return pointer
 *   reserving param slot 0) - the goal is only to avoid showing raw
 *   multiples of TO8_STACK_ALIGN in the comment text, not to
 *   guarantee a gap-free sequence.
 *
 * - v7.34.0: CORRECTNESS FIX in gfunc_prolog()'s parameter address
 *   computation. The loop over function parameters did
 *   `addr += size; sym_push(..., addr);` - incrementing addr by the
 *   CURRENT parameter's own size BEFORE recording its offset, so
 *   every parameter's stored address pointed past its own storage
 *   instead of at its start. For f(char *s, char *d), s was recorded
 *   at offset 8 instead of 4, and d at offset 12 instead of 8 - each
 *   parameter shifted upward by its own width, cumulatively across
 *   all parameters of a function.
 *
 *   Fix: swap the two statements so sym_push() records addr BEFORE
 *   it is advanced for the next parameter - the standard "use, then
 *   advance" pattern, matching the stack layout at function entry
 *   (<return address> <1st arg> <2nd arg> ..., all on 4-byte slots,
 *   no saved frame pointer since this backend never pushes one).
 *
 *   This changes every displayed parameter slot number and every
 *   ADD/LD/ST/MOV instruction referencing a parameter across all
 *   existing listings - expected, since the old addresses were wrong,
 *   not just displayed differently.
 *
 * - v7.33.1: fixed a real bug in source-line tracking (introduced in
 *   v7.32.0's metadata refactor) affecting every to8_line created
 *   from inline asm() text. to8_append() read file->line_num to
 *   stamp ln->src_line, but for lines created via
 *   to8_emit_raw_asm_n() (called from asm_opcode() in to8-stubs.c),
 *   file could still point at the ":asm:" pseudo-BufferedFile opened
 *   by tcc_assemble_inline() - a fresh buffer whose line_num starts
 *   at 1, unrelated to the real source line of the asm() call.
 *
 *   Symptom: the first raw-text line of any asm()-only function (or
 *   the first asm() statement in a function) got src_line = 1. At
 *   render time, file had already moved back to the real source file,
 *   so to8_read_source_line() correctly read ITS line 1 - producing a
 *   plausible-looking but completely wrong marker (verbatim text from
 *   the first line of the file, e.g. another function's declaration).
 *
 *   Fix: when computing ln->src_line in to8_append(), walk file->prev
 *   past any BufferedFile named ":asm:" before reading line_num -
 *   the exact same defensive pattern asm_opcode() itself has used
 *   since v7.20.0, for the identical underlying reason (tcc_assemble_
 *   inline()'s virtual :asm: buffer is not the real enclosing file
 *   and must never be trusted blindly for position information).
 *
 *   Verified: _putc and _test_asm (both asm()-only bodies) now show
 *   their correct source lines (L111/L112, L116-L119) with the actual
 *   __native_asm(...) call text, instead of a stale line 1 marker
 *   borrowed from an unrelated earlier function.
 *
 * - v7.33.0: variable name recovery for slot_desc(), gated behind -g.
 *   Without -g, listings are byte-for-byte identical to before this
 *   feature existed ("local[N]"/"param[N]").
 *
 *   With -g, slot_desc() resolves the real declared name of a local
 *   variable or parameter when available, by walking local_stack for
 *   a matching Sym (matched on Sym.c, the same stack offset used by
 *   SValue for VT_LOCAL/VT_LLOCAL access; named via Sym.v through
 *   get_tok_str()). Compiler-generated temporaries (to8_temp_alloc)
 *   have no matching Sym and fall back gracefully to the previous
 *   "local[N]"/"param[N]" text.
 *
 *   Lookups go through a fixed 32-entry LRU cache (to8_slot_cache)
 *   rather than a bounded pre-built table, so there is no cap on the
 *   number of distinct variables a function can have - only the cache
 *   hit rate varies with locality, never coverage. The cache is reset
 *   once per function in gfunc_prolog(), since slot numbers are reused
 *   across functions (loc starts at 0 each time).
 *
 *   This is a debug-listing convenience only: it never affects
 *   optimization, instruction selection, or generated code, exactly
 *   like the -g source-line markers it complements.
 *
 * - v7.32.0: source-line markers are now stored as metadata on each
 *   real instruction and emitted only during final listing rendering
 *   when -g is enabled. Previously, each marker was inserted as a
 *   synthetic raw-text/OP_NOP line while the instruction list was
 *   being built.
 *
 *   This removes the possibility for source comments to affect
 *   peephole passes, instruction IDs, label numbering, target
 *   resolution, or final instruction counts. The optimized instruction
 *   list is therefore identical with and without -g; -g changes only
 *   the rendered listing.
 *
 *   Source markers are emitted when the source line changes and are
 *   reset at the beginning of every function. The source text is read
 *   at render time from the original source file. If the file or line
 *   cannot be read, rendering degrades gracefully to "; L<n>".
 *
 *   A source marker belongs to the first surviving instruction associated
 *   with that source line. If peephole optimization removes or fuses
 *   instructions, the marker follows the surviving instruction naturally
 *   because it is attached to the instruction metadata rather than to a
 *   separate list node.
 *
 *   Also fixed the LD/ST-to-MOV peephole representation: fused MOV
 *   instructions now retain the correct two-slot representation and
 *   regenerated comment, so listings show both operands and the correct
 *   destination/source description.
 *
 * - v7.31.1: BUGFIX in to8_peephole_mov() - removed the overly
 *   conservative !cur->is_target guard that silently blocked the
 *   LD/ST -> MOV fusion (and the LD X;ST X redundant-store removal)
 *   on every loop header, since a do-while-style loop's back-edge
 *   target always lands on the FIRST instruction of the loop body -
 *   exactly the cur position this pass wants to fuse. Confirmed via
 *   a controlled test: reverting the unrelated -g source-line-marker
 *   changes made NO difference, isolating the real cause to this
 *   single guard, unrelated to the source-marker investigation of
 *   v7.30.0/v7.31.0.
 *   Fix: jump targets are resolved by id via to8_by_id(), never by
 *   opcode or content, so a label attached to cur's id stays valid
 *   no matter what instruction ends up AT that id. Same precedent
 *   already established by to8_peephole_ld_deref() in v7.24.0 -
 *   fuse IN PLACE on cur (reusing its id/is_target) instead of
 *   allocating a new line and discarding cur:
 *     - LD A;ST B, A!=B -> cur becomes MOV B,A directly, nxt (the ST)
 *       is unlinked. cur's label, if any, now correctly marks the
 *       MOV instead of the LD it replaced.
 *     - LD X;ST X (pure redundant self-store) -> if cur is a jump
 *       target it cannot simply be deleted (nothing would be left
 *       to land on), so cur is turned into a harmless OP_NOP
 *       placeholder instead, and only nxt is unlinked. Still saves
 *       one instruction (the ST) even in the labeled case, rather
 *       than skipping the optimization entirely.
 *   !nxt->is_target is UNCHANGED and remains required: a jump landing
 *   directly on the ST (skipping the LD) relies on R0 already holding
 *   the right value at that entry point - fusing away nxt in that
 *   case would leave the jump with nowhere valid to land.
 *   Net effect: MOV fusion and redundant-store elimination now fire
 *   correctly on loop headers (while/do-while bodies), a very common
 *   shape (_f, _g, _copy, _puts all have this exact pattern) that was
 *   silently missing this optimization since to8_peephole_mov() was
 *   introduced.
 *
 * - v7.31.0: new source-line comment markers, gated behind -g. When the
 *   user passes -g, to8_maybe_emit_source_line() - called from
 *   to8_append() (the single choke point for every emitted instruction) -
 *   prints "; L<n>: <source text>" whenever file->line_num changes since
 *   the last marker, reusing the EXISTING to8_emit_raw_asm() raw-text
 *   passthrough (no new rendering code). Without -g, behavior is
 *   UNCHANGED - listings look exactly as before this feature existed.
 *   Deliberately reuses tcc_state->do_debug rather than introducing a
 *   new backend-specific command-line flag: source-line correlation is
 *   conceptually debug info, and -g is the standard, already-documented
 *   way to ask a compiler for it.
 *   Source text is read fresh from disk on each line change (fopen+
 *   fgets, no caching) - this is a debug listing tool, not a hot path,
 *   so simplicity was chosen over performance. Tracking resets per
 *   function (gfunc_prolog) so the first statement of a new function
 *   always gets its own marker.
 *   Known limitations, all accepted: one marker per physical source
 *   line (not per C statement); macro-expanded lines report the macro
 *   USE site; a moved/deleted source file degrades gracefully to
 *   "; L<n>" with no text, never a hard error.
 *
 * - v7.30.0: new peephole to8_peephole_jump_inversion(). Collapses the
 *   common "JCC label1 ; JMP label2 ; label1:" pattern into a single
 *   inverted branch "J!CC label2", dropping the now-redundant JMP and
 *   its target label. Found while reviewing __qsort()'s partition/
 *   recursion listing (2026-08-19): every early-return-style "if
 *   (cond) goto A; goto B; A:" shape TCC emits for compound
 *   conditions and loop exits paid for an extra unconditional jump
 *   that was never needed - the SAME control-flow decision can always
 *   be expressed as a single complemented conditional jump straight
 *   to B, since "goto A" immediately falling through to "A:" is a
 *   no-op by construction. Implemented via to8_invert_jcc(), a
 *   straight table of the six JEQ/JNE/JLT/JGT/JLE/JGE complements
 *   (no signedness ambiguity - the SAME opcode already encodes
 *   signed vs unsigned via the OP_CMP/OP_UCMP choice that produced
 *   the flag-less R0 sign check upstream, so inversion is always
 *   exact, never approximate). Only fires when the JCC's target is
 *   EXACTLY the instruction right after the JMP (the "label1"
 *   immediately following, not some other unrelated jump-to-same-
 *   place coincidence), so no dataflow analysis is needed - purely
 *   structural, unconditionally safe. Leaves "label1:" itself in
 *   place (it may still be a target of OTHER jumps elsewhere in the
 *   function) - dead, unreferenced labels are harmless and left for
 *   a future dedicated dead-label cleanup pass, not this one's job.
 *   Expected to save 1 instruction per such pattern in __qsort() and
 *   similar branch-heavy functions; no effect on straight-line code
 *   like copy()/swap().
 *
 * - v7.29.1: fix to8_peephole_useless_ld() to correctly handle ST1/ST2/ST4.
 *  These opcodes write R0 to memory via a pointer in the slot argument,
 *  but do NOT read R0 - so R0's value is preserved. However, the slot
 *  argument holds the ADDRESS, not the value, so we must NOT update
 *  r0_holds_slot with it. This allows removing redundant LDs after
 *  indirect stores, saving 1 instruction on copy() R0-only (21 -> 20).
 *
 * - v7.29.0: cleanup + new peephole to8_peephole_dead_r0_load().
 *   1) Removed all temporary fprintf(stderr, ...) instrumentation added
 *      during the 2026-08-18 swap() debugging session (LOAD entry,
 *      LOAD deref, BACKEND store, STORE about to materialize, INDIRECT
 *      store [fr==R0]/[fr!=R0] traces). The fix they were built to
 *      prove stays in place - only the debug output is gone.
 *
 *   2) CORRECTNESS FIX in store()'s "v->r & VT_LVAL" branch, case
 *      fr == TREG_R0: the previous 3-instruction dance (ST value_slot ;
 *      LD fc ; stop value_slot) had the ST1/ST2/ST4 operands INVERTED -
 *      it left the ADDRESS in R0 and the VALUE in the slot argument,
 *      exactly backwards from the documented ISA semantics
 *      ("*(char*)slot = R0" - address in slot, value in R0). Confirmed
 *      by an instrumented trace on swap(): the generated ST1 would have
 *      written the destination address, truncated to a byte, THROUGH a
 *      bogus "pointer" built from the actual byte value being written.
 *      Fixed: R0 already holds the VALUE (load(r, vtop) placed it there
 *      just above) and fc already holds the ADDRESS (save_reg_upstack's
 *      reliable spill) - the whole dance collapses to a single
 *      "e_op_slot(stop, fc)", no temp needed. swap() drops from 41 to
 *      37 instr (no -O) / 30 instr (-O).
 *
 *   3) New peephole to8_peephole_dead_r0_load(): removes a dead integer
 *      load (LD/LD1/LD1U/LD2/LD2U/LD4, slot form) when a later R0-
 *      writing load of the same family is reached with no intervening
 *      read of R0 and no jump target crossed. Uses a WHITELIST of
 *      opcodes provably transparent to R0 (MOV, NOP, ADJ, PUSH/PUSHi,
 *      and the whole F0-only float family) - any opcode NOT in this
 *      list stops the scan, so omitting a transparent one only loses
 *      an optimization, never changes semantics. Catches the residual
 *      "LD fc ; LD src_slot ; ST1/ST2/ST4 ..." pattern left by point 2
 *      above, where the first LD (reloading the destination address)
 *      is immediately made moot by the very next LD (reloading the
 *      source value). Runs under -O only (peephole passes are gated by
 *      tcc_state->optimize); expected to remove 2 more instructions
 *      from swap() -O (one per pointer assignment in the loop body).
 *
 * - v7.28.0: CRITICAL BUGFIX in to8_spill_and_reload().
 *   The old version reloaded the left operand from a potentially wrong
 *   slot (c1), causing miscompilation of expressions like a*b + c*d.
 *   Example bug: mul_complex2(a,b,c,d) computed (a*b) + ((a*b)*c) instead
 *   of (a*b) + (c*d). Fixed by requiring callers to pass the EXACT left
 *   operand slot, and asserting 4-alignment before use.
 *   Affects gen_opi() for all commutative ops (ADD, MUL, AND, OR, XOR)
 *   and CMP/UCMP. Thanks to extensive testing with mul_complex2 test case.
 *
 * - v7.27.0: new peephole to8_peephole_useless_ld() replaces the old
 *   to8_peephole_dead_ld(). Removes redundant LD slot when R0 already
 *   holds 'slot' (after prior LD/ST of same slot). Unlike the old version,
 *   uses conservative forward scan: only LD/ST preserve tracking; all other
 *   instructions (arithmetic, MOV to tracked slot, labels) invalidate it.
 *
 * - v7.26.0: fuse "LD slotA ; OP slotB" into "OP2 slotA,slotB"
 *
 * - v7.25.1: to8_peephole_commute() no longer removes the leading
 *   "ST T" when fusing "ST T ; LD S ; <op> T" -> "<op> S". Real bug
 *   found in a generated __qsort() listing (2026-08-16): the "ST T"
 *   is NOT always a dead spill temp created by to8_spill_and_reload()
 *   - it can just as well be an ordinary store to a REAL, live local
 *   variable (e.g. "i = i + 1;" immediately followed, in the very
 *   next C statement, by an unrelated "... * i" that happens to read
 *   the same slot). The old v7.25.0 pass deleted BOTH the ST and the
 *   LD, silently discarding the increment whenever that coincidence
 *   occurred - i never got updated in memory again, breaking the
 *   partition loop. Fix: only the "LD S" is redundant. Right after
 *   "ST T" (T = R0 = X), R0 STILL holds X, so "<op> T" can become
 *   "<op> S" directly - R0 op S == X op S == (since <op> is
 *   commutative) S op X == S op T's stored value. The ST is now
 *   ALWAYS kept: if T is a live variable, its value is correctly
 *   preserved for later reads; if T is a genuine dead spill temp,
 *   the kept ST is merely a harmless, never-read extra instruction.
 *   Either way the transform is unconditionally correct - no
 *   liveness analysis or "is this a real temp" tagging needed at
 *   all, which is strictly simpler than the is_temp_spill flag
 *   approach considered and discarded earlier in this session.
 *   `!cur->is_target` is no longer required either, since `cur`
 *   (the ST) is never unlinked anymore - only `nxt` (the LD) is,
 *   so its `!nxt->is_target` guard is the only one still needed.
 *
 * - v7.25.0: new peephole pass to8_peephole_commute(). Found while
 *   reviewing a generated listing (2026-08-16): int f(char*a,
 *   unsigned short*b){return *a+*b;} produced
 *     ST T   ; spill *b (currently in R0) into temp T
 *     LD S   ; reload *a from its slot S into R0
 *     ADD T  ; R0 += T -> R0 = *a + *b
 *   even though R0 already held the correct *b value right before
 *   the ST. Since +/*&|^ are all commutative, this exact 3-line
 *   spill-reload-add dance (emitted by to8_spill_and_reload(), called
 *   from gen_opi()'s commutative branch whenever the front-end still
 *   thinks the left operand is sitting in R0 at that point) collapses
 *   to a single "ADD S" - R0 already has the right value, no need to
 *   touch it before adding the other operand's slot directly.
 *   SUPERSEDED by v7.25.1 above: the original version also deleted
 *   the ST, which is unsafe in general (see v7.25.1 entry). Applies
 *   to ADD, MUL, AND, OR, XOR (the same set to8_is_commutative() in
 *   gen_opi() already restricts itself to) - never to SUB/DIV/MOD/
 *   CMP, which are not commutative and would change the computed
 *   value if reordered this way.
 *
 * - v7.24.0: to8_peephole_ld_deref() no longer requires `!cur->is_target`
 *   before fusing "LD slot" + "LD1r/LD1Ur/LD2r/LD2Ur/LD4r" into a
 *   single "LD1/LD1U/LD2/LD2U/LD4 slot". A loop-header LD immediately
 *   after a label (the extremely common "while (*p) { ... p++; }"
 *   shape) never got fused before, because the pass required BOTH
 *   `cur` (the LD) and `nxt` (the LDxr) to be non-targets. Fusing
 *   keeps `cur`'s id/position (only `nxt` is unlinked), so any label
 *   attached to `cur` stays attached to the SAME instruction, which
 *   now performs the combined load+dereference - no jump can ever
 *   land "in the middle" of the fused pair, since the only dangerous
 *   case (something jumps directly to `nxt`, skipping the LD) is
 *   still excluded by keeping the `!nxt->is_target` check.
 *
 * - v7.23.0: __native_asm() (the gfunc_call()-interception compiler
 *   intrinsic added in v7.21.0) has been REMOVED, per the 2026-08-16
 *   testing session decision to go back to plain asm("...") as the
 *   sole raw-text passthrough mechanism. The real duplication bug
 *   that motivated part of the exploration turned out to be in
 *   asm_opcode() itself (to8-stubs.c), not something inherent to
 *   asm() - see to8-stubs.c's v7.23.0 changelog entry for the actual
 *   fix (a precise, buffer-scoped dedup key). __native_asm() may come
 *   back later if a genuinely global-scope (outside any function)
 *   raw-text mechanism turns out to be needed - asm() already
 *   supports that via asm_global_instr(), which __native_asm() could
 *   never support since it's an ordinary function call, only legal
 *   inside a function body.
 *
 * - v7.20.0: documented (comment only, near OP_LDF/OP_LDG/OP_STF/
 *   OP_STG below) the floating-point endianness/format architecture
 *   decision: this backend and tccgen.c deliberately do NOT touch
 *   the IEEE-754 bytes TCC's common front-end writes for float/
 *   double constants (host-native, little-endian). Converting to/
 *   from the target's actual runtime float format (EXTRAMON FAC/ARG,
 *   for now) is the responsibility of the eventual REAL 6809
 *   implementation of LDF/LDG/STF/STG - the one place the C type is
 *   known with certainty (a .fcb dump or ELF symbol walk cannot
 *   reliably tell a float apart from an int/pointer of the same
 *   size).
 *
 * - v7.19.0: gen_le16(v)/gen_le32(v) are now MACROS, defined in the
 *   TARGET_DEFS_ONLY block (the ONLY part of this backend included
 *   BEFORE tccgen.c in the ONESOURCE build), redirecting to
 *   gen_be16_impl()/gen_be32_impl() (to8-stubs.c). TO8 (6809) is
 *   __BIG_ENDIAN__, but gen_le16/gen_le32 were copy-pasted from a
 *   little-endian backend and wrote low-byte-first. NOTE: does not
 *   affect float/double constant bytes - see v7.20.0 above.
 *
 * - v7.18.0: three cleanups on top of 7.17.0:
 *   1) gfunc_epilog()'s frame-release ADJ now goes through
 *      to8_adjust(frame_size) (which already no-ops on n==0) instead
 *      of a hand-rolled to8_append() - no more useless "ADJ 0" for
 *      functions with no locals.
 *   2) to8_flush_pending_data() added, dumping rodata/data section
 *      contents as FCB directives (wrapped 8 bytes/line), with a
 *      trailing "; --- end of asm ---" marker; nocode_wanted (left at
 *      DATA_ONLY_WANTED after the last function) is saved/cleared/
 *      restored around it; cur_text_section is stale/NULL by the
 *      time tcc_gen_finish() runs, so it's pointed at `text_section`
 *      and `ind` resynced to its data_offset before writing;
 *      `cur_text_section->data_offset` is resynced to `ind` at the
 *      very end too, or the FCB bytes get silently truncated at
 *      final .o serialization (g() never updates data_offset itself).
 *   3) `symtab_section`/`text_section`/`cur_text_section` must be
 *      referenced BARE (no "s1->" prefix) - tcc.h #defines them as
 *      convenience macros expanding to "tcc_state->...".
 *
 * - v7.17.0: VLA support removed entirely, on top of the 7.16.0
 *   signed/unsigned sub-word load fix. gen_vla_alloc() now calls
 *   tcc_error() instead of emitting OP_ADJr (removed from the ISA).
 *   Fully compliant with C11, where VLAs are an optional feature
 *   (this backend advertises __STDC_NO_VLA__). gen_vla_sp_save()/
 *   gen_vla_sp_restore() are KEPT as harmless stubs - tccgen.c
 *   references them unconditionally at link time even though
 *   gen_vla_alloc() always rejects the VLA first.
 *
 * - v7.16.0: fixed a real correctness bug found while testing
 *   tst_ext() (int f(char *a, unsigned short *b) { return *a + *b; }).
 *   load() emitted OP_LD1/OP_LD2 for char/short lvalues but NEVER
 *   sign- or zero-extended the upper 24/16 bits of R0 afterwards.
 *   Fixed by baking extension into the load opcode itself:
 *   - OP_LD1 / OP_LD2 / OP_LD1r / OP_LD2r = load + SIGN-extend.
 *   - OP_LD1U / OP_LD2U / OP_LD1Ur / OP_LD2Ur = load + ZERO-extend.
 *   - VT_BOOL always routes to the unsigned form (LD1U/LD1Ur).
 *
 * - v7.15.0 and earlier: see prior versions (float/double ISA split,
 *   raw inline-asm passthrough, etc.)
 *
 * Architecture:
 *   R0 = real integer accumulator (also REG_IRET).
 *   R1 = VIRTUAL integer register, memory-backed shadow slot.
 *   F0 = float/double accumulator (also REG_FRET) - width is tracked
 *        by the CALLER (gen_opf, load, store), never by F0 itself.
 *   NO status/flags register of any kind, for EITHER integers or
 *   floats. OP_CMP/OP_UCMP/OP_CMPi/OP_UCMPi and OP_CMPF/OP_CMPG ALL
 *   write a SIGNED integer directly into R0. Every S../J.. opcode
 *   that follows just reads the sign of whatever is currently in R0.
 *
 * Naming convention:
 * - "i" suffix = opcode is FULLY resolved with NO extra runtime
 *   memory access: a plain immediate, a symbol's ADDRESS (LDi,
 *   CALLm), or a float/double VALUE baked directly into the
 *   instruction (LDFi, LDGi).
 * - "r" suffix = opcode takes NO ARGUMENT but reads/writes R0 as
 *   the family's register-operand form (PUSHr, CALLr, LD1r/LD1Ur/
 *   LD2r/LD2Ur/LD4r).
 * - plain vs "U"-suffixed pair (integer family only) = signed vs
 *   unsigned. Applies to compares (CMP vs UCMP, CMPi vs UCMPi) and
 *   to sub-word loads (LD1 vs LD1U, LD2 vs LD2U, LD1r vs LD1Ur,
 *   LD2r vs LD2Ur): the "U" form zero-extends into R0, the plain
 *   form sign-extends.
 * - "F"/"G" suffix (float family only) = operates on a 4-byte
 *   float slot (F) or an 8-byte double slot (G). Applies to the
 *   own-slot load/store (LDF/STF vs LDG/STG), the arithmetic family
 *   (ADDF/SUBF/MULF/DIVF vs ADDG/SUBG/MULG/DIVG), the comparison
 *   (CMPF vs CMPG), and the immediates (LDFi vs LDGi).
 * - "4"/"8" numeric suffix (float DEREFERENCE family only, LDF4/
 *   LDF8/STF4/STF8) = size of the POINTEE behind a slot-held
 *   pointer or a real mutable symbol - a genuinely different axis
 *   from the F/G own-value suffix.
 * - no suffix (integer family) = opcode takes a SLOT (LD, ST, ADD,
 *   CMP, PUSH, CALL...).
 *
 * Output format (once per compiled file):
 *   ; TO8 backend <version>
 *   ; out: <outfile> src: <filename>
 *   ; cmd: <argv...>            (only if argc/argv are non-empty)
 *   then, per function:
 *   _funcname:                  ; N instr           (peephole made no change)
 *   _funcname:                  ; N instr (M before -O)  (peephole reduced M to N)
 *   @lN:
 *           MNEMONIC <arg>      ; <comment>          at fixed column
 *   then, once, at the very end (see to8_flush_pending_data()):
 *   _symbol:                    ; N bytes (data)
 *           FCB     <byte>,<byte>,...   (wrapped 8 per line)
 *   ; --- end of asm ---
 */

#ifdef TARGET_DEFS_ONLY

#define NB_REGS 2
#define NB_ASM_REGS 0
#define CONFIG_TCC_ASM

#define RC_R0    0x0001
#define RC_FLOAT 0x0004
#define RC_INT   RC_R0
#define RC_IRET  RC_R0
#define RC_FRET  RC_FLOAT

enum {
    TREG_R0 = 0,
    TREG_F0 = 1,
    TREG_MEM = 0x20
};

#define REG_IRET TREG_R0
#define REG_FRET TREG_F0

#define REG_IRE2 VT_CONST
#define REG_FRE2 VT_CONST

#define PTR_SIZE      4
#define LDOUBLE_SIZE  8
#define LDOUBLE_ALIGN 8
#define MAX_ALIGN     8

#define PROMOTE_RET

/* v7.19.0: TO8 (6809) is __BIG_ENDIAN__. gen_le16/gen_le32 are
 * called from common tccgen.c code assuming little-endian byte
 * order; redirected here (the ONLY part of this backend included
 * BEFORE tccgen.c in the ONESOURCE build) to big-endian-correct
 * implementations, without touching a single line of common tccgen.c
 * code.
 *
 * Does NOT cover float/double constant bytes (see the big comment
 * near OP_LDF/OP_LDG below) - those go through a completely
 * different, common-code path that never calls gen_le16/gen_le32. */
ST_FUNC void gen_be16_impl(int v);
ST_FUNC void gen_be32_impl(int v);
#define gen_le16(v) gen_be16_impl(v)
#define gen_le32(v) gen_be32_impl(v)

#define TO8_STACK_ALIGN 4

#else

/* v8.34.1: stamped by to8_print_banner into every generated listing -
 * KEEP IN SYNC with the "Version :" line at the top of this file (the
 * v8.32.0..v8.34.0 bumps forgot it; see header changelog). */
#define TO8_GEN_VERSION "8.35.12"

/* must be defined before gfunc_prolog/epilog call them */
ST_FUNC void gen_bounds_prolog(void) {}
ST_FUNC void gen_bounds_epilog(void) {}

#define USING_GLOBALS
#include "tcc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>

ST_DATA const char * const target_machine_defs =
    "__TO8__\0"
    "__BIG_ENDIAN__\0"
    "__STDC_NO_VLA__\0";

ST_DATA const int reg_classes[NB_REGS] = {
    RC_R0,
    RC_FLOAT,
};

/* ===================================================================
 * The entire instruction set, in one place, with its semantics.
 * "slot" always means a stack-frame memory location (a local
 * variable or parameter). "R0"/"F0" are the two accumulators.
 *
 * There is NO flags register, for integers or floats. OP_CMP/OP_UCMP/
 * OP_CMPi/OP_UCMPi and OP_CMPF/OP_CMPG ALL write a SIGNED integer
 * directly into R0. Every S../J.. opcode that follows just reads the
 * sign of whatever is currently in R0.
 * =================================================================== */

typedef enum {
    OP_NOP,   /* no-op */
    
    /* load/store */
    OP_LDi,   /* R0 = immediate, OR R0 = address of a global symbol
                 (a compile/link-time-known value either way). */
    OP_LEA,   /* R0 = address of slot */

    OP_MOV,   /* dst_slot = src_slot, WITHOUT touching R0 - fusion of LD+ST */

    /* fixed-constant loads: the value is baked into the opcode itself,
     * rendered with NO operand words. The "_<k>" suffix = constant VALUE,
     * as opposed to the bare size digits of LD1/LD2/LD4/LDF4/LDF8. */
    OP_LDi_0,  /* R0 = 0  (operand-less form of "LDi 0")  */
    OP_LDi_1,  /* R0 = 1  (operand-less form of "LDi 1")  */
    OP_LDi_m1, /* R0 = -1 (operand-less form of "LDi -1") */
    
    OP_LD,    /* R0 = slot (4-byte load) */

    OP_LD1,   /* R0 = (int)*(signed char)slot - byte load, SIGN-extend */
    OP_LD1r,  /* R0 = (int)*(signed char)R0 - dereference pointer ALREADY in R0, SIGN-extend */
    OP_LD1m,  /* R0 = (int)*(signed char*)imm */

    OP_LDu1,  /* R0 = (int)*(unsigned char)slot - byte load, ZERO-extend */
    OP_LDu1r, /* R0 = (int)*(unsigned char)R0 - dereference pointer ALREADY in R0, ZERO-extend */
    OP_LDu1m, /* R0 = (int)*(unsigned char*)imm */

    OP_LD2,   /* R0 = (int)(signed short)*(short*)slot - halfword load, SIGN-extend */
    OP_LD2r,  /* R0 = (int)(signed short)*(short*)R0 - dereference, SIGN-extend */
    OP_LD2m,  /* R0 = (int)*(signed short*)imm */

    OP_LDu2,  /* R0 = (int)(unsigned short)*(short*)slot - halfword load, ZERO-extend */
    OP_LDu2r, /* R0 = (int)(unsigned short)*(short*)R0 - dereference, ZERO-extend */
    OP_LDu2m, /* R0 = (int)*(unsigned short*)imm */
 
    OP_LD4,   /* R0 = *(int*)slot (word-sized memory load; already full width) */
    OP_LD4r,  /* R0 = *(int*)R0 */
    OP_LD4m,  /* R0 = *(int*)imm */

    OP_ST,    /* slot = R0 (4-byte store) */
    
    OP_ST1,   /* *(char*)slot = R0 (byte-sized memory store via pointer in slot) */
    OP_ST2,   /* *(short*)slot = R0 (halfword-sized memory store) */
    OP_ST4,   /* *(int*)slot = R0 (word-sized memory store) */
    
    OP_ST1m,  /* *(char*)imm = R0 */
    OP_ST2m,  /* *(short*)imm = R0 */
    OP_ST4m,  /* *(int*)imm = R0 *

    /* stack */
    OP_ADJ,   /* SP += n if n<0 => allocate otherwise release */
    OP_PUSH,  /* push slot's value onto the call-argument stack */
    OP_PUSHi, /* push an immediate onto the call-argument stack */
    OP_PUSHr, /* push R0 onto the call-argument stack */

    /*  subroutine */
    OP_RET,   /* return from the current function */
    OP_CALL,  /* call the function pointer held in slot */
    OP_CALLm, /* call the function named by symbol */
    OP_CALLr, /* call the function pointer held in R0 */

    /* bool */
    OP_SEQ,   /* R0 = (R0 == 0) ? 1 : 0 */
    OP_SNE,   /* R0 = (R0 != 0) ? 1 : 0 */
    OP_SLT,   /* R0 = (R0 < 0) ? 1 : 0 */
    OP_SGT,   /* R0 = (R0 > 0) ? 1 : 0 */
    OP_SLE,   /* R0 = (R0 <= 0) ? 1 : 0 */
    OP_SGE,   /* R0 = (R0 >= 0) ? 1 : 0 */

    /* jump */
    OP_JRA,   /* unconditional: goto target */
    OP_JEQ,   /* if (R0 == 0) goto target */
    OP_JNE,   /* if (R0 != 0) goto target */
    OP_JLT,   /* if (R0 < 0) goto target */
    OP_JGT,   /* if (R0 > 0) goto target */
    OP_JLE,   /* if (R0 <= 0) goto target */
    OP_JGE,   /* if (R0 >= 0) goto target */

    /* arith */
    OP_ADD,   /* R0 += slot */
    OP_SUB,   /* R0 -= slot */
    OP_AND,   /* R0 &= slot */
    OP_OR,    /* R0 |= slot */
    OP_XOR,   /* R0 ^= slot */
    OP_MUL,   /* R0 *= slot */
    OP_DIV,   /* R0 /= slot */
    OP_MOD,   /* R0 %= slot */
    OP_UDIV,  /* R0 = (unsigned)R0 / slot */
    OP_UMOD,  /* R0 = (unsigned)R0 % slot */
    OP_SHL,   /* R0 <<= slot */
    OP_SHR,   /* R0 >>= slot (logical/unsigned) */
    OP_SAR,   /* R0 >>= slot (arithmetic/signed) */
    OP_CMP,   /* R0 = sign(R0 - slot), SIGNED subtraction. */
    OP_UCMP,  /* R0 = sign(R0 -u slot), UNSIGNED subtraction. */

    OP_ADDi,  /* R0 += immediate */
    OP_SUBi,  /* R0 -= immediate */
    OP_ANDi,  /* R0 &= immediate */
    OP_ORi,   /* R0 |= immediate */
    OP_XORi,  /* R0 ^= immediate */
    OP_MULi,  /* R0 *= immediate */
    OP_DIVi,  /* R0 /= immediate */
    OP_MODi,  /* R0 %= immediate */
    OP_UDIVi, /* R0 = (unsigned)R0 / imm */
    OP_UMODi, /* R0 = (unsigned)R0 % imm */
    OP_SHLi,  /* R0 <<= immediate */
    OP_SHRi,  /* R0 >>= immediate (logical/unsigned) */
    OP_SARi,  /* R0 >>= immediate (arithmetic/signed) */
    OP_CMPi,  /* R0 = sign(R0 - immediate), SIGNED */
    OP_UCMPi, /* R0 = sign(R0 -u immediate), UNSIGNED */

    OP_ADD2,   /* R0 = slotA + slotB   (fusion de "LD slotA ; ADD slotB") */
    OP_SUB2,   /* R0 = slotA - slotB */
    OP_MUL2,   /* R0 = slotA * slotB */
    OP_DIV2,   /* R0 = slotA / slotB */
    OP_MOD2,   /* R0 = slotA % slotB */
    OP_UDIV2,  /* R0 = (unsigned)slotA / slotB */
    OP_UMOD2,  /* R0 = (unsigned)slotA % slotB */
    OP_AND2,   /* R0 = slotA & slotB */
    OP_OR2,    /* R0 = slotA | slotB */
    OP_XOR2,   /* R0 = slotA ^ slotB */
    OP_CMP2,   /* R0 = sign(slotA - slotB), SIGNED */
    OP_UCMP2,  /* R0 = sign(slotA -u slotB), UNSIGNED */

    /* cast */
    OP_EXT1,  /* R0 = (int)(signed char)R0 */
    OP_EXT2,  /* R0 = (int)(signed short)R0 */
    OP_EXTu1, /* R0 = (int)(unsigned char)R0 */
    OP_EXTu2, /* R0 = (int)(unsigned short)R0 */
    OP_FTOI,  /* R0 = (int)F0 */
    OP_ITOF,  /* F0 = (float/double)R0 */
    OP_ITOG,  /* G0 = (float/double)R0 */

    /* ===============================================================
     * ARCHITECTURE NOTE - floating-point storage format:
     *
     * The 4/8 raw bytes referenced by LDF/LDG/STF/STG below are
     * written by TCC's common front-end (tccgen.c's gv(), for any
     * float/double constant that can't be used as an immediate
     * operand -> init_put_v()) as plain IEEE-754, in the HOST's
     * native (little-endian) byte order. This backend deliberately
     * does NOT rewrite them at the .fcb-dump or ELF-symbol level:
     * doing so would require GUESSING which 4/8-byte symbols are
     * floats, which is not reliably knowable from ELF symbol info
     * alone (size and address only, no C type info survives to
     * that point).
     *
     * The C type IS known with certainty right here, at the point
     * LDF/LDG/STF/STG are chosen instead of LD/LD4 - so converting
     * between IEEE-754 (as stored) and the target's actual runtime
     * float format is the responsibility of the eventual REAL 6809
     * implementation of these four opcodes, not of this pseudo-asm
     * generator and not of tccgen.c.
     *
     * Decision (2026-08-15): start with EXTRAMON's native FAC/ARG
     * format (already in ROM on the TO8, zero link cost), documented
     * in the EXTRAMON manual: 1-byte excess-128 exponent + mantissa
     * with an EXPLICIT leading "1" bit (24 bits for float/VALTYP=4,
     * 56 bits for double/VALTYP=8, zero-padded past the 53 IEEE
     * double significant bits) + a separate sign byte (bit 7 only).
     * Conversion formulas (verified against the EXTRAMON manual's own
     * worked example, 100 decimal -> exponent $87/135, mantissa
     * $C80000):
     *   FACEXP (float)  = ieee_biased_exponent + 2
     *   FACEXP (double) = ieee_biased_exponent - 894
     *   mantissa = (1 << ieee_mantissa_bits) | ieee_mantissa,
     *              left-shifted by 3 extra bits for double
     *              (56-bit EXTRAMON field vs 53 IEEE sig. bits)
     *   sign = IEEE sign bit -> bit 7 of FACSGN/ARGSGN
     * LDF/LDG must convert IEEE -> EXTRAMON on load into FAC/ARG;
     * STF/STG must convert EXTRAMON -> IEEE (little-endian) on store
     * back to the slot. Watch for FACEXP overflow/underflow: EXTRAMON's
     * 1-byte exponent covers roughly 2^-128..2^127, far narrower than
     * IEEE double's 2^-1022..2^1023 range.
     *
     * An alternative, faster+smaller-but-not-ROM-resident format
     * (LBFP, Lennart Benschop's 6809 floating point package - see
     * github.com/6809/sbc09, basic/fbasic.asm) was evaluated and
     * benchmarked faster than EXTRAMON (7465 vs 8752 cycles on a
     * reference calculation) but deliberately deferred: EXTRAMON's
     * zero integration cost (no library to link) wins for now.
     * =============================================================== */

    OP_FMOV,  /* G = F (register-to-register transfer, no memory access) */

    OP_LDFi_0, /* F = 0.0f (operand-less form of "LDFi 0.0") */
    OP_LDGi_0, /* G = 0.0f */
    
    OP_LDFi,  /* F = <float literal>, baked directly into the instruction */
    OP_LDGi,  /* G = <float literal>, baked directly into the instruction */
    OP_LDF4,  /* F = slot (own-slot value, as float, 4 bytes) */
    OP_LDG4,  /* G = slot (own-slot value, as float, 4 bytes) */
    OP_LDF8,  /* F = slot (own-slot value, as double, 8 bytes; narrowed) */
    OP_LDG8,  /* G = slot (own-slot value, as double, 8 bytes; narrowed) */
    OP_LDF4m, /* F = *(float*)imm */
    OP_LDG4m, /* G = *(float*)imm */
    OP_LDF8m, /* F = *(double*)imm */
    OP_LDG8m, /* G = *(double*)imm */
    OP_LDF4i, /* F = *(float*)slot (pointer held in stack slot, +2) */
    OP_LDG4i, /* G = *(float*)slot (pointer held in stack slot, +2) */
    OP_LDF8i, /* F = *(double*)slot (narrowed) */
    OP_LDG8i, /* G = *(double*)slot (narrowed) */

    OP_STF4,  /* slot = F (own-slot value, as float) */
    OP_STF8,  /* slot = F (own-slot value, as double; widened) */
    OP_STF4m, /* *(float*)slot-or-symbol = F */
    OP_STF8m, /* *(double*)slot-or-symbol = F (widened) */
    OP_STF4i, /* *(float*)slot = F (pointer held in stack slot, +2) */
    OP_STF8i, /* *(double*)slot = F (widened) */
    
    /* operations */
    OP_FADD,     /* F = G + F */
    OP_FSUB,     /* F = G - F */
    OP_FMUL,     /* F = G * F */
    OP_FDIV,     /* F = G / F */
    OP_FSCALEi,  /* F = F * 2^n */
    OP_FCMP,     /* R0 = sign(G - F) (F and G both survive) */
    OP_FSGN,     /* R0 = sign(F) (F survives; reserved, not yet emitted) */
} to8_opcode;

static const char *to8_opcode_name(to8_opcode op)
{
    switch (op) {
    case OP_NOP: return "NOP"; 

    case OP_MOV: return "MOV";
    
    case OP_LD:  return "LD"; 
    case OP_ST:  return "ST"; 

    case OP_LDi: return "LDi";    
    case OP_LEA: return "LEA";
    
    case OP_LD1:  return "LD1"; 
    case OP_LD1r: return "LD1r"; 
    case OP_LD1m: return "LD1m"; 

    case OP_LD2:  return "LD2"; 
    case OP_LD2r: return "LD2r"; 
    case OP_LD2m: return "LD2m"; 

    case OP_LD4:  return "LD4"; 
    case OP_LD4r: return "LD4r"; 
    case OP_LD4m: return "LD4m"; 

    case OP_LDu1:  return "LDu1"; 
    case OP_LDu1r: return "LDu1r"; 
    case OP_LDu1m: return "LDu1m"; 

    case OP_LDu2:  return "LDu2"; 
    case OP_LDu2r: return "LDu2r"; 
    case OP_LDu2m: return "LDu2m"; 
    
    case OP_ST1:   return "ST1";
    case OP_ST2:   return "ST2";
    case OP_ST4:   return "ST4";
    
    case OP_ST1m:  return "ST1m";
    case OP_ST2m:  return "ST2m";
    case OP_ST4m:  return "ST4m";

    case OP_ADJ:   return "ADJ";
    
    case OP_PUSH:  return "PUSH"; 
    case OP_PUSHi: return "PUSHi"; 
    case OP_PUSHr: return "PUSHr";
    
    case OP_RET:   return "RET";
    case OP_CALL:  return "CALL_"; 
    case OP_CALLm: return "CALLm"; 
    case OP_CALLr: return "CALLr";
    
    case OP_SEQ: return "SEQ"; 
    case OP_SNE: return "SNE"; 
    case OP_SLT: return "SLT"; 
    case OP_SGT: return "SGT";
    case OP_SLE: return "SLE"; 
    case OP_SGE: return "SGE";
 
    case OP_JRA: return "JRA"; 
    case OP_JEQ: return "JEQ"; 
    case OP_JNE: return "JNE";
    case OP_JLT: return "JLT"; 
    case OP_JGT: return "JGT"; 
    case OP_JLE: return "JLE"; 
    case OP_JGE: return "JGE";
    
    case OP_ADD:  return "ADD"; 
    case OP_SUB:  return "SUB"; 
    case OP_AND:  return "AND";
    case OP_OR:   return "OR"; 
    case OP_XOR:  return "XOR"; 
    case OP_MUL:  return "MUL_";
    case OP_DIV:  return "DIV";
    case OP_MOD:  return "MOD";
    case OP_UDIV: return "UDIV"; 
    case OP_UMOD: return "UMOD";
    case OP_SHL:  return "SHL"; 
    case OP_SHR:  return "SHR"; 
    case OP_SAR:  return "SAR";
    case OP_CMP:  return "CMP"; 
    case OP_UCMP: return "UCMP";
    
    case OP_ADDi:  return "ADDi"; 
    case OP_SUBi:  return "SUBi"; 
    case OP_ANDi:  return "ANDi";
    case OP_ORi:   return "ORi"; 
    case OP_XORi:  return "XORi"; 
    case OP_MULi:  return "MULi";
    case OP_DIVi:  return "DIVi"; 
    case OP_MODi:  return "MODi";
    case OP_UDIVi: return "UDIVi"; 
    case OP_UMODi: return "UMODi";
    case OP_SHLi:  return "SHLi"; 
    case OP_SHRi:  return "SHRi"; 
    case OP_SARi:  return "SARi";
    case OP_CMPi:  return "CMPi"; 
    case OP_UCMPi: return "UCMPi";
    
    case OP_ADD2:  return "ADD2";
    case OP_SUB2:  return "SUB2";
    case OP_MUL2:  return "MUL2";
    case OP_AND2:  return "AND2";
    case OP_OR2:   return "OR2";
    case OP_XOR2:  return "XOR2";
    case OP_CMP2:  return "CMP2";
    case OP_UCMP2: return "UCMP2";
    case OP_DIV2:  return "DIV2"; 
    case OP_MOD2:  return "MOD2";
    case OP_UDIV2: return "UDIV2"; 
    case OP_UMOD2: return "UMOD2";

    case OP_EXT1:  return "EXT1"; 
    case OP_EXT2:  return "EXT2";
    case OP_EXTu1: return "EXTu1"; 
    case OP_EXTu2: return "EXTu2";
    case OP_ITOF:  return "ITOF";
    case OP_ITOG:  return "ITOG";
    case OP_FTOI:  return "FTOI";
    
    case OP_LDFi: return "LDFi"; case OP_LDGi: return "LDGi";
    case OP_LDF4: return "LDF4"; case OP_LDG4: return "LDG4";
    case OP_LDF8: return "LDF8"; case OP_LDG8: return "LDG8";
    case OP_LDF4m: return "LDF4m"; case OP_LDG4m: return "LDG4m";
    case OP_LDF8m: return "LDF8m"; case OP_LDG8m: return "LDG8m";
    case OP_LDF4i: return "LDF4i"; case OP_LDG4i: return "LDG4i";
    case OP_LDF8i: return "LDF8i"; case OP_LDG8i: return "LDG8i";
    case OP_STF4: return "STF4"; case OP_STF8: return "STF8";
    case OP_STF4m: return "STF4m"; case OP_STF8m: return "STF8m";
    case OP_STF4i: return "STF4i"; case OP_STF8i: return "STF8i";
    
    case OP_FMOV: return "FMOV";
    case OP_FSCALEi: return "FSCALEi";
    case OP_FADD: return "FADD"; case OP_FSUB: return "FSUB";
    case OP_FMUL: return "FMUL"; case OP_FDIV: return "FDIV";  
    case OP_FCMP: return "FCMP"; case OP_FSGN: return "FSGN";

    case OP_LDi_0:  return "LDi_0";
    case OP_LDi_1:  return "LDi_1";
    case OP_LDi_m1: return "LDi_m1";
    case OP_LDFi_0: return "LDFi_0";
    case OP_LDGi_0: return "LDGi_0";
    }
    return "?";
}

/* ===================================================================
 * Temp-slot management: a strictly-monotonic base allocator (used for
 * genuinely function-lifetime slots plus a size-keyed LIFO free-list
 * pool for ephemeral temps that this backend can PROVE are dead right
 * after their next use.
 * =================================================================== */

static int to8_new_temp(int size, int align)
{
    loc = (loc - size) & -align;
    return loc;
}

static int *free4_stack; static int free4_n, free4_cap;
static int *free8_stack; static int free8_n, free8_cap;

static void to8_temp_pool_reset(void) { free4_n = 0; free8_n = 0; }

static int to8_temp_alloc(int size, int align)
{
    if (size == 4 && align == 4 && free4_n > 0)
        return free4_stack[--free4_n];
    if (size == 8 && align == 4 && free8_n > 0)
        return free8_stack[--free8_n];
    return to8_new_temp(size, align);
}

static void to8_temp_free(int slot, int size, int align)
{
    if (size == 4 && align == 4) {
        if (free4_n >= free4_cap) {
            int nc = free4_cap ? free4_cap * 2 : 32;
            free4_stack = tcc_realloc(free4_stack, nc * sizeof(int));
            free4_cap = nc;
        }
        free4_stack[free4_n++] = slot;
    } else if (size == 8 && align == 4) {
        if (free8_n >= free8_cap) {
            int nc = free8_cap ? free8_cap * 2 : 32;
            free8_stack = tcc_realloc(free8_stack, nc * sizeof(int));
            free8_cap = nc;
        }
        free8_stack[free8_n++] = slot;
    }
}

static int cur_push_depth;

/* ===================================================================
 * Doubly-linked instruction list for the function being generated.
 * =================================================================== */

enum { ARG_NONE = 0, ARG_SLOT, ARG_SLOT2, ARG_IMM, ARG_SYM, ARG_JMP, ARG_FIMM };

typedef struct to8_line {
    to8_opcode op;
    int kind;
    int slot_a, slot_b, push_depth;
    int imm_val;
    double f_val;
    Sym *sym; int sym_addend;
    char sym_name[32]; /* v8.21.1: snapshot of get_tok_str(sym->v,...) taken
                         * IMMEDIATELY at creation (e_op_addr/e_push_addr),
                         * not re-read from `sym` at render time. `sym` can
                         * outlive its usefulness as a name source: nothing
                         * here frees it explicitly, but if the Sym's
                         * backing memory gets reused before render runs,
                         * ln->sym->v is a dangling read. Only pointer
                         * IDENTITY (to8_same_float_load, fmov dedup) still
                         * needs the raw `sym` field - rendering doesn't. */
    struct to8_line *jmp_chain;
    int jmp_target_id;
    const char *jump_prefix;
    char comment[56];
    int has_comment;
    int is_target;
    int id;
    int src_line; 
    struct to8_line *redirect;
    struct to8_line *prev, *next;
    /* --- raw inline-asm passthrough (asm("text");) --- */
    int is_raw_text;
    char rawtext[4096];
} to8_line;

static to8_line *g_head, *g_tail;
static int g_next_id;
static int to8_func_start_ind;

static to8_line **g_by_id;
static int g_by_id_cap;

static int g_pending_target_id;
static int g_frame_size;
static char to8_func_name[256];

static int g_count_before, g_count_after;
static int g_banner_done;
static int g_last_end_ind = -1;

/* Tracks whether we are currently between a gfunc_prolog()/gfunc_epilog()
 * pair. g_head/g_tail/to8_func_start_ind are ONLY valid while this is
 * set - a global/file-scope asm() statement executes OUTSIDE any such
 * pair, so to8_emit_raw_asm_n() must never touch g_head/g_tail when
 * this is 0. */
static int g_in_function = 0;
static int to8_final_slot(int raw_slot, int push_depth);

static void to8_by_id_set(int id, to8_line *ln)
{
    if (id > g_by_id_cap) {
        int nc = g_by_id_cap ? g_by_id_cap * 2 : 256;
        while (nc < id) nc *= 2;
        g_by_id = tcc_realloc(g_by_id, nc * sizeof(*g_by_id));
        g_by_id_cap = nc;
    }
    g_by_id[id - 1] = ln;
}

static to8_line *to8_by_id(int id)
{
    to8_line *ln;
    if (id < 1 || id > g_next_id) {
        tcc_error("TO8: internal error - to8_by_id() called with invalid id %d "
                  "(valid range is 1..%d)", id, g_next_id);
    }
    ln = g_by_id[id - 1];
    if (!ln) {
        tcc_error("TO8: internal error - to8_by_id(%d) resolved to a NULL "
                  "line (never registered or already freed)", id);
    }
    while (ln->redirect) ln = ln->redirect;
    return ln;
}

static void to8_list_reset(void)
{
    g_head = g_tail = NULL;
    g_next_id = 0;
    g_pending_target_id = -1;
}

static to8_line *to8_append(to8_opcode op)
{
    to8_line *ln = tcc_mallocz(sizeof(to8_line));
    ln->op = op;
    ln->id = ++g_next_id;
    to8_by_id_set(ln->id, ln);
    ln->prev = g_tail;
    if (g_tail) g_tail->next = ln; else g_head = ln;
    g_tail = ln;
    if (g_pending_target_id == ln->id) {
        ln->is_target = 1;
        g_pending_target_id = -1;
    }

    /*
     * Store source information on the real instruction itself.
     *
     * file may still point at the ":asm:" pseudo-BufferedFile opened by
     * tcc_assemble_inline() when this line is created from inline asm
     * text (see asm_opcode() in to8-stubs.c) - that buffer's line_num
     * starts fresh at 1 and has nothing to do with the real source line
     * of the asm() call. Walk file->prev past any such pseudo-buffers to
     * reach the real enclosing file before reading line_num, exactly
     * like asm_opcode() already does for the SAME reason (see its
     * v7.20.0 changelog entry).
     */
    if (tcc_state && tcc_state->do_debug && g_in_function && file) {
        BufferedFile *bf = file;
        while (bf && strcmp(bf->filename, ":asm:") == 0)
            bf = bf->prev;
        if (bf)
            ln->src_line = bf->line_num;
    }
    ind = to8_func_start_ind + ln->id + 1;
    return ln;
}

static void to8_unlink(to8_line *ln)
{
    if (ln->prev) ln->prev->next = ln->next; else g_head = ln->next;
    if (ln->next) ln->next->prev = ln->prev; else g_tail = ln->prev;
}

static void to8_insert_after(to8_line *after, to8_line *ln)
{
    ln->prev = after;
    ln->next = after->next;
    if (after->next) after->next->prev = ln; else g_tail = ln;
    after->next = ln;
}

static void to8_mark_target(int target_id)
{
    if (target_id >= 1 && target_id <= g_next_id)
        to8_by_id(target_id)->is_target = 1;
    else
        g_pending_target_id = target_id;
}

static int to8_count_lines(void)
{
    int n = 0;
    to8_line *ln;
    for (ln = g_head; ln; ln = ln->next) n++;
    return n;
}

static int g_col;
static void out_char(int c) { g((unsigned char)c); if (c == '\n') g_col = 0; else g_col++; }
static void out_str(const char *s) { while (*s) out_char((unsigned char)*s++); }
static void out_int(int v) { char buf[16]; snprintf(buf, sizeof buf, "%d", v); out_str(buf); }
/*
 * Render one 16-bit word as decimal or $hex, whichever produces the
 * SHORTER text - not a fixed magnitude threshold. Both candidate
 * strings are actually formatted and their lengths compared, so this
 * stays correct regardless of how many hex digits get printed (no
 * zero-padding assumed) or how the negative/decimal side behaves.
 * Ties go to decimal (equally short, but more readable at a glance).
 */
static void out_int16(int v)
{
    char dec[8], hex[8];
    unsigned short uv = (unsigned short)v;   /* two's complement for hex */
    int dec_len, hex_len;

    snprintf(dec, sizeof dec, "%d", v);
    snprintf(hex, sizeof hex, "$%x", uv);

    dec_len = (int)strlen(dec);
    hex_len = (int)strlen(hex);

    out_str(hex_len < dec_len || hex_len == dec_len && (uv&0x8000) ? hex : dec);
}
/* Render IEEE float as two 16-bit words so that the byte sequence in
   6809 memory is BIG-ENDIAN IEEE - the VM's opLDFb/opLDGb read inline
   operands with LDD ,Y (big-endian), the same layout FDB stores and
   the same layout the symmetric opSTF4/opLDF4 use for slots. 1.6f
   (LE bytes CD,CC,CC,3F) renders as "$3fcc,$cccd". */
static void out_float(float v) {
    unsigned char *t = (unsigned char*)&v;
    out_int16(t[3]*256+t[2]); out_char(',');
    out_int16(t[1]*256+t[0]);
}
/* render IEEE double as four big-endian-ordered 16-bit words (same
   rule as out_float; currently unused - ARG_FIMM only carries 32-bit
   float immediates - kept consistent for the day LDGi needs it) */
static void out_double(double v) {
    unsigned char *t = (unsigned char*)&v;
    out_int16(t[7]*256+t[6]); out_char(',');
    out_int16(t[5]*256+t[4]); out_char(',');
    out_int16(t[3]*256+t[2]); out_char(',');
    out_int16(t[1]*256+t[0]);
}
static void out_tab(void)
{
    int next = ((g_col / 8) + 1) * 8;
    while (g_col < next) out_char(' ');
}

/* Pad with spaces up to a FIXED column, instead of always advancing
 * by one full tab stop the way out_tab() does. Used just before the
 * comment, so every line's comment starts at the same place whether
 * or not it printed an argument. */
static void out_pad_to(int col)
{
    while (g_col < col) out_char(' ');
}

#define TO8_COMMENT_COL 24

static void to8_print_banner(void)
{
    g_col = 0;
    out_str("* TO8 backend "); out_str(TO8_GEN_VERSION); out_char('\n');

    out_str("* out: ");
    out_str((tcc_state && tcc_state->outfile) ? tcc_state->outfile : "(unknown)");
    out_str(" src: ");
    out_str((file && file->filename[0]) ? file->filename : "(unknown)");
    out_char('\n');

    if (tcc_state && tcc_state->argc > 0 && tcc_state->argv) {
        int i;
        out_str("; cmd:");
        for (i = 0; i < tcc_state->argc; i++) {
            if (!tcc_state->argv[i]) continue;
            out_char(' ');
            out_str(tcc_state->argv[i]);
        }
        out_char('\n');
    }
}

/* ===================================================================
 * Raw inline-asm passthrough: emit a NOP-carrier line whose text is
 * dumped verbatim by to8_render_line(), bypassing normal opcode/arg
 * rendering entirely. Called from asm_opcode() (to8-stubs.c) for
 * asm("text"); statements.
 *
 * IMPORTANT: 'text' is NOT a NUL-terminated C string, and must never
 * be scanned for a terminator of any kind - the caller MUST pass the
 * exact length, and this function copies EXACTLY that many bytes,
 * with no scanning whatsoever, into a manually NUL-terminated local
 * buffer.
 *
 * Inside a function, append normally to the function's own line list
 * (rendered later by gfunc_epilog()). At global/file scope, write
 * directly to the output stream instead, bypassing to8_append().
 * =================================================================== */

ST_FUNC void to8_emit_raw_asm_n(const char *text, size_t len)
{
    size_t cap = sizeof(((to8_line *)0)->rawtext) - 1;
    if (len > cap) len = cap;

    if (g_in_function) {
        to8_line *ln = to8_append(OP_NOP);
        ln->kind = ARG_NONE;
        ln->is_raw_text = 1;
        memcpy(ln->rawtext, text, len);
        ln->rawtext[len] = '\0';
        return;
    }

    /* global/file-scope asm(): write directly, no g_head/g_tail,
     * no NUL-scanning - byte-count loop only. */
    if (!g_banner_done) {
        to8_print_banner();
        g_banner_done = 1;
    }
    g_col = 0;
    {
        size_t i;
        for (i = 0; i < len; i++)
            out_char((unsigned char)text[i]);
    }
    out_char('\n');
    g_last_end_ind = ind;
}

/* ===================================================================
 * Source-line comment markers.
 *
 * Prints the current C source line right before the block of asm
 * instructions it produced, e.g.:
 *
 *   ; L6: *d = *s;
 *           MOV     4,16
 *           LDu1    12
 *           ...
 *
 * Design: track the last line number we already marked. At the
 * single choke point to8_append(), before creating any real
 * instruction, check if file->line_num changed. If so, read that
 * line straight from the source file (no caching - this is a debug
 * listing tool, not a hot path) and emit it as a raw-text line,
 * reusing the SAME mechanism already used for asm() passthrough.
 *
 * Limitations (accepted, not bugs):
 *   - one marker per PHYSICAL line, not per C statement (several
 *     asm blocks on the same source line only get the first marker)
 *   - macro-expanded code reports the line of the macro USE
 *   - if the source file can't be reopened (moved/deleted since
 *     compilation started), markers silently show just "; L<n>"
 *     with no text - never a hard error
 * =================================================================== */

static int g_last_printed_line = -1;

/* Reads physical line `line_num` (1-based) from `filename` into
 * `out` (leading whitespace trimmed, trailing newline stripped).
 * Returns 1 on success, 0 if the file could not be opened or the
 * line does not exist (out is left as an empty string in that case -
 * callers must never treat this as a fatal error). */
static int to8_read_source_line(const char *filename, int line_num,
                                 char *out, size_t outsz)
{
    FILE *f;
    char buf[512];
    int n = 0;

    out[0] = 0;
    if (line_num < 1 || !filename)
        return 0;

    f = fopen(filename, "r");
    if (!f)
        return 0;

    while (fgets(buf, sizeof buf, f)) {
        n++;
        if (n == line_num) {
            size_t len = strlen(buf);
            const char *p = buf;

            while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
                buf[--len] = 0;
            while (*p == ' ' || *p == '\t')
                p++;

            /* v8.35.2: control bytes (a stray form feed in a C comment,
               tab runs, ...) must not reach the listing raw - c6809 dies
               on them. Map everything < 0x20 to a space. */
            {
                char *q;
                for (q = out; *p; p++)
                    *q++ = ((unsigned char)*p < 0x20) ? ' ' : *p;
                *q = 0;
            }
            snprintf(out, outsz, "%s", out);
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

/* ===================================================================
 * Code to obtain real param/argument name
 * ===================================================================*/

#define TO8_SLOT_NAME_CACHE_SIZE 32

typedef struct to8_slot_cache_entry {
    struct to8_slot_cache_entry *prev;
    struct to8_slot_cache_entry *next;
    int slot;
    char name[64];
    bool in_use;     /* pool slot currently holds a live entry */
    bool has_name;   /* true = name[] is valid, false = cached "no name found" */
} to8_slot_cache_entry;

typedef struct to8_slot_cache {
    to8_slot_cache_entry pool[TO8_SLOT_NAME_CACHE_SIZE];
    to8_slot_cache_entry *head;   /* most recently used */
    to8_slot_cache_entry *tail;   /* least recently used */
    int count;                    /* number of pool slots currently in use */
} to8_slot_cache;

static to8_slot_cache g_slot_cache;

static void to8_slot_cache_unlink(to8_slot_cache *c, to8_slot_cache_entry *e)
{
    if (e->prev) e->prev->next = e->next; else c->head = e->next;
    if (e->next) e->next->prev = e->prev; else c->tail = e->prev;
}

static void to8_slot_cache_push_front(to8_slot_cache *c, to8_slot_cache_entry *e)
{
    e->prev = NULL;
    e->next = c->head;
    if (c->head)
        c->head->prev = e;
    c->head = e;
    if (!c->tail)
        c->tail = e;
}

static void to8_slot_cache_reset(to8_slot_cache *c)
{
    int i;
    for (i = 0; i < TO8_SLOT_NAME_CACHE_SIZE; i++) {
        c->pool[i].in_use = false;
        c->pool[i].has_name = false;
        c->pool[i].prev = NULL;
        c->pool[i].next = NULL;
    }
    c->head = NULL;
    c->tail = NULL;
    c->count = 0;
}

static to8_slot_cache_entry *to8_slot_cache_find(to8_slot_cache *c, int slot)
{
    to8_slot_cache_entry *e;

    for (e = c->head; e; e = e->next) {
        if (e->slot == slot) {
            if (e != c->head) {
                to8_slot_cache_unlink(c, e);
                to8_slot_cache_push_front(c, e);
            }
            return e;
        }
    }
    return NULL;
}

static to8_slot_cache_entry *to8_slot_cache_acquire(to8_slot_cache *c)
{
    to8_slot_cache_entry *e;

    if (c->count < TO8_SLOT_NAME_CACHE_SIZE) {
        e = &c->pool[c->count++];
    } else {
        e = c->tail;
        to8_slot_cache_unlink(c, e);
    }
    e->in_use = true;
    return e;
}

static void to8_slot_cache_insert(to8_slot_cache *c, int slot, const char *name)
{
    to8_slot_cache_entry *e = to8_slot_cache_acquire(c);

    e->slot = slot;
    if (name && name[0]) {
        snprintf(e->name, sizeof e->name, "%s", name);
        e->has_name = true;
    } else {
        e->name[0] = '\0';
        e->has_name = false;
    }
    to8_slot_cache_push_front(c, e);
}

/*
 * Look up slot -> variable name, through an LRU cache backed by a
 * linear local_stack scan on miss. Debug-listing helper, not a hot
 * path - the fallback scan is O(n) in the number of active locals,
 * but rendering accesses are highly localized, so a modest cache
 * absorbs almost all repeat lookups. No cap on the number of
 * DISTINCT variables a function can have - only cache hit rate
 * varies with locality, never coverage.
 */
static const char *to8_slot_name(int slot)
{
    to8_slot_cache_entry *e;
    Sym *s;
    const char *found_name;

    /*
     * Variable-name recovery is a debug-info feature like the
     * source-line markers - gated behind -g so it costs nothing
     * (no local_stack scan, no cache lookup) unless the user asked
     * for it. Without -g, listings render exactly as before this
     * feature existed: "local[N]" / "param[N]".
     */
    if (!tcc_state || !tcc_state->do_debug)
        return NULL;
        
    e = to8_slot_cache_find(&g_slot_cache, slot);
    if (e)
        return e->has_name ? e->name : NULL;

    found_name = NULL;
    for (s = local_stack; s; s = s->prev) {
        if ((s->r & VT_VALMASK) != VT_LOCAL && (s->r & VT_VALMASK) != VT_LLOCAL)
            continue;
        if (!s->v || s->v >= SYM_FIRST_ANOM)
            continue;
        if (s->c != slot)
            continue;
        found_name = get_tok_str(s->v, NULL);
        break;
    }

    to8_slot_cache_insert(&g_slot_cache, slot, found_name);

    return found_name && found_name[0] ? found_name : NULL;
}

/* ===================================================================
 * Comment templates - switch on the enum, computed eagerly.
 * =================================================================== */

static void slot_desc(char *out, size_t outsz, int slot)
{
    const char *name = to8_slot_name(slot);

    /* TRIPWIRE: raw slot 0 is the return block (the 4-byte save area
     * pushed by the caller's opCALLm). No local (<= -4), no temp (<= -4)
     * and no parameter (>= +4) ever lives there. A slot-0 operand means
     * something was emitted with a non-slot c.i misread as a frame slot
     * - the classic case being a global lvalue's c.i (= symbol addend,
     * 0 for a plain scalar), formerly rendered with the misleading
     * "param[-1]" label (CMP2 24,12 in Dhrystone's "while (Int_1_Loc <
     * Int_2_Loc)"). Abort instead of silently generating wrong code.
     * Note: this is about the RAW slot, not the rendered operand - a
     * rendered "0" is perfectly legal (first word of the locals region,
     * e.g. "ST 0 ; local[5]", raw slot = -frame_size). */
    if (slot == 0)
        tcc_error("TO8 internal error: operand references raw slot 0 "
                  "(return block, previously labeled \"param[-1]\") in %s",
                  to8_func_name);

    if (name) {
        snprintf(out, outsz, "%s", name);
    } else if (slot < 0) {
        snprintf(out, outsz, "local[%d]", (-slot) / TO8_STACK_ALIGN - 1);
    } else {
        snprintf(out, outsz, "param[%d]", slot / TO8_STACK_ALIGN - 1);
    }
}

static const char *to8_size_name(to8_opcode op)
{
    switch (op) {
    case OP_LD1: case OP_ST1: case OP_LD1m: case OP_ST1m: return "signed char";
    case OP_LDu1: case OP_LDu1m: return "unsigned char";
    case OP_LD2: case OP_ST2: case OP_LD2m: case OP_ST2m: return "signed short";
    case OP_LDu2: case OP_LDu2m: return "unsigned short";
    default: return "int";
    }
}

static void slot_comment(char *out, size_t outsz, to8_opcode op, const char *desc)
{
    switch (op) {
    case OP_LD: snprintf(out, outsz, "R0 = %s", desc); return;
    case OP_ST: snprintf(out, outsz, "%s = R0", desc); return;
    case OP_LEA: snprintf(out, outsz, "R0 = &%s", desc); return;
    case OP_ADD: snprintf(out, outsz, "R0 += %s", desc); return;
    case OP_SUB: snprintf(out, outsz, "R0 -= %s", desc); return;
    case OP_AND: snprintf(out, outsz, "R0 &= %s", desc); return;
    case OP_OR: snprintf(out, outsz, "R0 |= %s", desc); return;
    case OP_XOR: snprintf(out, outsz, "R0 ^= %s", desc); return;
    case OP_MUL: snprintf(out, outsz, "R0 *= %s", desc); return;
    case OP_DIV: snprintf(out, outsz, "R0 /= %s", desc); return;
    case OP_MOD: snprintf(out, outsz, "R0 %%= %s", desc); return;
    case OP_SHL: snprintf(out, outsz, "R0 <<= %s", desc); return;
    case OP_SHR: snprintf(out, outsz, "R0 >>= %s", desc); return;
    case OP_SAR: snprintf(out, outsz, "R0 >>= %s (arith)", desc); return;
    case OP_CMP: snprintf(out, outsz, "R0 = sign(R0 - %s)", desc); return;
    case OP_UCMP: snprintf(out, outsz, "R0 = sign(R0 -u %s)", desc); return;
    case OP_LDF4: case OP_LDF8: snprintf(out, outsz, "F = %s", desc); return;
    case OP_LDG4: case OP_LDG8: snprintf(out, outsz, "G = %s", desc); return;
    case OP_LDF4m: case OP_LDF8m:
    case OP_LDF4i: case OP_LDF8i: snprintf(out, outsz, "F = *%s", desc); return;
    case OP_LDG4m: case OP_LDG8m:
    case OP_LDG4i: case OP_LDG8i: snprintf(out, outsz, "G = *%s", desc); return;
    case OP_STF4: case OP_STF8: snprintf(out, outsz, "%s = F", desc); return;
    case OP_STF4m: case OP_STF8m:
    case OP_STF4i: case OP_STF8i: snprintf(out, outsz, "*%s = F", desc); return;
    case OP_PUSH: snprintf(out, outsz, "push %s", desc); return;
    case OP_CALL: snprintf(out, outsz, "call *%s", desc); return;
    case OP_LD1: case OP_LDu1: case OP_LD2: case OP_LDu2: case OP_LD4:
        snprintf(out, outsz, "R0 = *(%s*)%s", to8_size_name(op), desc); return;
    case OP_ST1: case OP_ST2: case OP_ST4:
        snprintf(out, outsz, "*(%s*)%s = R0", to8_size_name(op), desc); return;
    case OP_LDi_0:  return "R0 = 0";
    case OP_LDi_1:  return "R0 = 1";
    case OP_LDi_m1: return "R0 = -1";
    case OP_LDFi_0: return "F = 0.0";
    case OP_LDGi_0: return "G = 0.0";
    default: snprintf(out, outsz, "%s", desc); return;
    }
}

static void imm_comment(char *out, size_t outsz, to8_opcode op, int v)
{
    char num[16];
    snprintf(num, sizeof num, "%d", v);
    switch (op) {
    case OP_LDi: snprintf(out, outsz, "R0 = %s", num); return;
    case OP_ADDi: snprintf(out, outsz, "R0 += %s", num); return;
    case OP_SUBi: snprintf(out, outsz, "R0 -= %s", num); return;
    case OP_ANDi: snprintf(out, outsz, "R0 &= %s", num); return;
    case OP_ORi: snprintf(out, outsz, "R0 |= %s", num); return;
    case OP_XORi: snprintf(out, outsz, "R0 ^= %s", num); return;
    case OP_MULi: snprintf(out, outsz, "R0 *= %s", num); return;
    case OP_DIVi: snprintf(out, outsz, "R0 /= %s", num); return;
    case OP_MODi: snprintf(out, outsz, "R0 %%= %s", num); return;
    case OP_SHLi: snprintf(out, outsz, "R0 <<= %s", num); return;
    case OP_SHRi: snprintf(out, outsz, "R0 >>= %s", num); return;
    case OP_SARi: snprintf(out, outsz, "R0 >>= %s (arith)", num); return;
    case OP_CMPi: snprintf(out, outsz, "R0 = sign(R0 - %s)", num); return;
    case OP_UCMPi: snprintf(out, outsz, "R0 = sign(R0 -u %s)", num); return;
    case OP_ADJ: snprintf(out, outsz, v < 0 ? "sp -= %s" : "sp += %s", v < 0 ? num + 1 : num); return;
    case OP_PUSHi: snprintf(out, outsz, "push %s", num); return;
    case OP_FSCALEi: snprintf(out, outsz, "F *= 2^%s", num); return;
    default: snprintf(out, outsz, "%s", num); return;
    }
}

static void addr_comment(char *out, size_t outsz, to8_opcode op, const char *desc)
{
    switch (op) {
    case OP_LDi: snprintf(out, outsz, "R0 = &%s", desc); return;
    case OP_CALLm: snprintf(out, outsz, "call %s", desc); return;
    case OP_LD1m: case OP_LD2m: case OP_LD4m:
    case OP_LDu1m: case OP_LDu2m:
        snprintf(out, outsz, "R0 = *(%s*)%s", to8_size_name(op), desc); return;
    case OP_ST1m: case OP_ST2m: case OP_ST4m:
        snprintf(out, outsz, "*(%s*)%s = R0", to8_size_name(op), desc); return;
    case OP_LDF4m: case OP_LDF8m: snprintf(out, outsz, "F = %s", desc); return;
    case OP_LDG4m: case OP_LDG8m: snprintf(out, outsz, "G = %s", desc); return;
    case OP_STF4m: case OP_STF8m: snprintf(out, outsz, "%s = F", desc); return;
    default: snprintf(out, outsz, "%s", desc); return;
    }
}

static const char *bare_comment(to8_opcode op)
{
    switch (op) {
    case OP_RET: return "return";
    case OP_PUSHr: return "push R0";
    case OP_CALLr: return "call *R0";
    case OP_LD1r: return "R0 = (int)(signed char)*(char*)R0";
    case OP_LDu1r: return "R0 = (int)(unsigned char)*(char*)R0";
    case OP_LD2r: return "R0 = (int)(signed short)*(short*)R0";
    case OP_LDu2r: return "R0 = (int)(unsigned short)*(short*)R0";
    case OP_LD4r: return "R0 = *(int*)R0";
    case OP_ITOF: return "R0 -> F0 (int to float)";
    case OP_ITOG: return "R0 -> G0 (int to float)";
    case OP_FTOI: return "F0 -> R0 (float to int)";
    case OP_SEQ: return "R0 = (== ? 1 : 0)";
    case OP_SNE: return "R0 = (!= ? 1 : 0)";
    case OP_SLT: return "R0 = (< ? 1 : 0)";
    case OP_SGT: return "R0 = (> ? 1 : 0)";
    case OP_SLE: return "R0 = (<= ? 1 : 0)";
    case OP_SGE: return "R0 = (>= ? 1 : 0)";
    case OP_EXT1: return "R0 = (int)(char)R0";
    case OP_EXT2: return "R0 = (int)(short)R0";
    case OP_EXTu1: return "R0 = (int)(unsigned char)R0";
    case OP_EXTu2: return "R0 = (int)(unsigned short)R0";
    case OP_NOP: return "no-op";
    case OP_FMOV: return "G = F";
    case OP_FADD: return "F = G + F";
    case OP_FSUB: return "F = G - F";
    case OP_FMUL: return "F = G * F";
    case OP_FDIV: return "F = G / F";
    case OP_FCMP: return "R0 = sign(G - F)";
    case OP_FSGN: return "R0 = sign(F)";
    default: return NULL;
    }
}

static const char *to8_jump_prefix(to8_opcode op)
{
    switch (op) {
    case OP_JRA: return "goto";
    case OP_JEQ: return "if (==) goto";
    case OP_JNE: return "if (!=) goto";
    case OP_JLT: return "if (<) goto";
    case OP_JGT: return "if (>) goto";
    case OP_JLE: return "if (<=) goto";
    case OP_JGE: return "if (>=) goto";
    default: return "goto";
    }
}

static void op2_comment(char *out, size_t outsz, to8_opcode op2,
                         const char *desc_a, const char *desc_b)
{
    switch (op2) {
    case OP_ADD2:  snprintf(out, outsz, "R0 = %s + %s", desc_a, desc_b); return;
    case OP_SUB2:  snprintf(out, outsz, "R0 = %s - %s", desc_a, desc_b); return;
    case OP_MUL2:  snprintf(out, outsz, "R0 = %s * %s", desc_a, desc_b); return;
    case OP_DIV2:  snprintf(out, outsz, "R0 = %s / %s", desc_a, desc_b); return;
    case OP_MOD2:  snprintf(out, outsz, "R0 = %s %% %s", desc_a, desc_b); return;
    case OP_UDIV2: snprintf(out, outsz, "R0 = %s / %s (unsigned)", desc_a, desc_b); break;
    case OP_UMOD2: snprintf(out, outsz, "R0 = %s %% %s (unsigned)", desc_a, desc_b); break;
    case OP_AND2:  snprintf(out, outsz, "R0 = %s & %s", desc_a, desc_b); return;
    case OP_OR2:   snprintf(out, outsz, "R0 = %s | %s", desc_a, desc_b); return;
    case OP_XOR2:  snprintf(out, outsz, "R0 = %s ^ %s", desc_a, desc_b); return;
    case OP_CMP2:  snprintf(out, outsz, "R0 = sign(%s - %s)", desc_a, desc_b); return;
    case OP_UCMP2: snprintf(out, outsz, "R0 = sign(%s -u %s)", desc_a, desc_b); return;
    default:       snprintf(out, outsz, "%s , %s", desc_a, desc_b); return;
    }
}

/* ===================================================================
 * Append helpers - plain, no fusion bookkeeping.
 * =================================================================== */

static void e_op(to8_opcode op)
{
    to8_line *ln = to8_append(op);
    const char *c = bare_comment(op);
    ln->kind = ARG_NONE;
    if (c) { snprintf(ln->comment, sizeof ln->comment, "%s", c); ln->has_comment = 1; }
}

static to8_line *e_op_imm(to8_opcode op, int v)
{
    to8_line *ln = to8_append(op);
    ln->kind = ARG_IMM;
    ln->imm_val = v;
    imm_comment(ln->comment, sizeof ln->comment, op, v);
    ln->has_comment = 1;
    return ln;
}

static to8_line *e_op_fimm(to8_opcode op, double v)
{
    to8_line *ln = to8_append(op);
    ln->kind = ARG_FIMM;
    ln->f_val = v;
    snprintf(ln->comment, sizeof ln->comment, "%s = %g",
             (op == OP_LDGi) ? "G" : "F", v);
    ln->has_comment = 1;
    return ln;
}

static void e_op_slot(to8_opcode op, int slot)
{
    to8_line *ln = to8_append(op);
    char desc[24];
    if (slot & (TO8_STACK_ALIGN-1)) {
        tcc_error("TO8 internal error: %s on non-4-aligned slot %d",
                  to8_opcode_name(op), slot);
    }
    ln->kind = ARG_SLOT;
    ln->slot_a = slot;
    ln->push_depth = cur_push_depth;
    slot_desc(desc, sizeof desc, slot);
    slot_comment(ln->comment, sizeof ln->comment, op, desc);
    ln->has_comment = 1;
}

static void e_op_addr(to8_opcode op, Sym *sym, int c)
{
    to8_line *ln = to8_append(op);
    char desc[32];
    ln->kind = ARG_SYM;
    ln->sym = sym;
    ln->sym_addend = c;
    if (sym) {
        const char *name = get_tok_str(sym->v, NULL);
        snprintf(desc, sizeof desc, "%s", name ? name : "?");
	snprintf(ln->sym_name, sizeof ln->sym_name, "%s", name ? name : "?");								
    } else {
        snprintf(desc, sizeof desc, "%d", c);
	ln->sym_name[0] = 0;	
    }
    addr_comment(ln->comment, sizeof ln->comment, op, desc);
    ln->has_comment = 1;
}

static void to8_track_push(void) { cur_push_depth += PTR_SIZE; }

/* single point of truth for "don't emit a no-op stack adjustment".
 * Used by gfunc_call() (always n>0 there in practice, guarded by
 * "if (nb_args > 0)" at the call site already) AND by gfunc_epilog()'s
 * frame-release, so a function with no locals never prints a useless
 * "ADJ 0". */
static void to8_adjust(int n)
{
    if (n == 0)
        return;
    e_op_imm(OP_ADJ, n);
    cur_push_depth -= n;
}

static void e_push_imm(int v)
{
    to8_line *ln = to8_append(OP_PUSHi);
    ln->kind = ARG_IMM;
    ln->imm_val = v;
    imm_comment(ln->comment, sizeof ln->comment, OP_PUSHi, v);
    ln->has_comment = 1;
    to8_track_push();
}

static void e_push_slot(int slot)
{
    to8_line *ln = to8_append(OP_PUSH);
    char desc[24];
    ln->kind = ARG_SLOT;
    ln->slot_a = slot;
    ln->push_depth = cur_push_depth;
    slot_desc(desc, sizeof desc, slot);
    slot_comment(ln->comment, sizeof ln->comment, OP_PUSH, desc);
    ln->has_comment = 1;
    to8_track_push();
}

static void e_push_addr(Sym *sym, int c)
{
    to8_line *ln = to8_append(OP_PUSHi);
    char desc[32];
    ln->kind = ARG_SYM;
    ln->sym = sym;
    ln->sym_addend = c;
    if (sym) {
        const char *name = get_tok_str(sym->v, NULL);
        snprintf(desc, sizeof desc, "%s", name ? name : "?");
	snprintf(ln->sym_name, sizeof ln->sym_name, "%s", name ? name : "?");
    } else {
        snprintf(desc, sizeof desc, "%d", c);
	ln->sym_name[0] = 0;
    }
    snprintf(ln->comment, sizeof ln->comment, "push %s", desc);
    ln->has_comment = 1;
    to8_track_push();
}

static void e_push_r0(void) { e_op(OP_PUSHr); to8_track_push(); }

/* ===================================================================
 * Jump backpatching.
 * =================================================================== */

ST_FUNC void gsym_addr(int t, int a)
{
    int abs_target = (a < 0) ? -a : a;
    int target = abs_target - to8_func_start_ind;
    while (t) {
        to8_line *ln = to8_by_id(t);
        to8_line *next = ln->jmp_chain;
        ln->jmp_target_id = target;
        ln->jmp_chain = NULL;
        t = next ? next->id : 0;
    }
    to8_mark_target(target);
}

/* ===================================================================
 * Helpers for operations
 * =================================================================== */

static int to8_is_commutative(int op)
{
    return op == '+' || op == '*' || op == '&' || op == '|' || op == '^';
}

static int to8_get_arith_ops(int op, to8_opcode *slot_op, to8_opcode *imm_op)
{
    switch (op) {
    case '+': *slot_op = OP_ADD; *imm_op = OP_ADDi; return 0;
    case '-': *slot_op = OP_SUB; *imm_op = OP_SUBi; return 0;
    case '&': *slot_op = OP_AND; *imm_op = OP_ANDi; return 0;
    case '|': *slot_op = OP_OR; *imm_op = OP_ORi; return 0;
    case '^': *slot_op = OP_XOR; *imm_op = OP_XORi; return 0;
    case '*': *slot_op = OP_MUL; *imm_op = OP_MULi; return 0;
    case '/': *slot_op = OP_DIV; *imm_op = OP_DIVi; return 0;
    case '%': *slot_op = OP_MOD; *imm_op = OP_MODi; return 0;
    case TOK_SHL: *slot_op = OP_SHL; *imm_op = OP_SHLi; return 0;
    case TOK_SHR: *slot_op = OP_SHR; *imm_op = OP_SHRi; return 0;
    case TOK_SAR: *slot_op = OP_SAR; *imm_op = OP_SARi; return 0;
    case TOK_UDIV: *slot_op = OP_UDIV; *imm_op = OP_UDIVi; return 0;
    case TOK_UMOD: *slot_op = OP_UMOD; *imm_op = OP_UMODi; return 0;
    default: return -1;
    }
}

static to8_opcode to8_op2_variant(to8_opcode op1)
{
    switch (op1) {
    case OP_ADD:  return OP_ADD2;
    case OP_SUB:  return OP_SUB2;
    case OP_MUL:  return OP_MUL2;
    case OP_DIV:  return OP_DIV2;
    case OP_MOD:  return OP_MOD2;
    case OP_UDIV: return OP_UDIV2;
    case OP_UMOD: return OP_UMOD2;
    case OP_AND:  return OP_AND2;
    case OP_OR:   return OP_OR2;
    case OP_XOR:  return OP_XOR2;
    case OP_CMP:  return OP_CMP2;
    case OP_UCMP: return OP_UCMP2;
    /* OP_DIV / OP_MOD deliberement exclus : la division a une
     * semantique plus lourde (piege sur division par zero, quotient
     * ET reste couples sur la future implementation 6809 reelle) -
     * pas de gain net a fusionner ce cas, contrairement a une simple
     * elimination de "LD mort". */
    default: return OP_NOP;
    }
}

static to8_opcode to8_get_set_cond(int op)
{
    switch (op) {
    case TOK_EQ: return OP_SEQ;
    case TOK_NE: return OP_SNE;
    case TOK_LT: case TOK_ULT: return OP_SLT;
    case TOK_GT: case TOK_UGT: return OP_SGT;
    case TOK_LE: case TOK_ULE: return OP_SLE;
    case TOK_GE: case TOK_UGE: return OP_SGE;
    default: 
    tcc_error("Internal  error  %s:%d,  invalid op=%d",  __FUNCTION__, __LINE__, op);
    return OP_NOP;    
    }
}

static to8_opcode to8_get_jcond(int op)
{
    switch (op) {
    case TOK_EQ: return OP_JEQ;
    case TOK_NE: return OP_JNE;
    case TOK_LT: case TOK_ULT: return OP_JLT;
    case TOK_GT: case TOK_UGT: return OP_JGT;
    case TOK_LE: case TOK_ULE: return OP_JLE;
    case TOK_GE: case TOK_UGE: return OP_JGE;
    default: 
    tcc_error("Internal  error  %s:%d,  invalid op=%d",  __FUNCTION__, __LINE__, op);
    return OP_NOP;    
    }
}

static int to8_swap_cmp_op(int op)
{
    switch (op) {
    case TOK_LT: return TOK_GT;
    case TOK_GT: return TOK_LT;
    case TOK_LE: return TOK_GE;
    case TOK_GE: return TOK_LE;
    case TOK_ULT: return TOK_UGT;
    case TOK_UGT: return TOK_ULT;
    case TOK_ULE: return TOK_UGE;
    case TOK_UGE: return TOK_ULE;
    default: return op;
    }
}

/* takes the operand's signedness explicitly instead of only its base
 * type. VT_BOOL is special-cased: a _Bool has no signed variant in C,
 * so it always routes to the unsigned (zero-extending) form
 * regardless of what VT_UNSIGNED happens to say. */
static to8_opcode to8_byte_suffix_ld(int bt, int is_unsigned)
{
    if (bt == VT_BOOL) return OP_LDu1;
    if (bt == VT_BYTE) return is_unsigned ? OP_LDu1 : OP_LD1;
    if (bt == VT_SHORT) return is_unsigned ? OP_LDu2 : OP_LD2;
    return OP_LD4;
}

static to8_opcode to8_byte_suffix_ld_r(int bt, int is_unsigned)
{
    if (bt == VT_BOOL) return OP_LDu1r;
    if (bt == VT_BYTE) return is_unsigned ? OP_LDu1r : OP_LD1r;
    if (bt == VT_SHORT) return is_unsigned ? OP_LDu2r : OP_LD2r;
    return OP_LD4r;
}

static to8_opcode to8_byte_suffix_ld_global(int bt, int is_unsigned) {
    if (bt == VT_BOOL) return OP_LDu1m;
    if (bt == VT_BYTE) return is_unsigned ? OP_LDu1m : OP_LD1m;
    if (bt == VT_SHORT) return is_unsigned ? OP_LDu2m : OP_LD2m;
    return OP_LD4m;
}

static to8_opcode to8_byte_suffix_st_global(int bt) {
    if (bt == VT_BYTE || bt == VT_BOOL) return OP_ST1m;
    if (bt == VT_SHORT) return OP_ST2m;
    return OP_ST4m;
}

/* Stores never need a signedness argument: truncation on write does
 * not care about sign, so this one is unchanged. */
static to8_opcode to8_byte_suffix_st(int bt)
{
    if (bt == VT_BYTE || bt == VT_BOOL) return OP_ST1;
    if (bt == VT_SHORT) return OP_ST2;
    return OP_ST4;
}

/* ===================================================================
 * Float literal inlining: if `sym` is a compiler-generated anonymous
 * constant (never a real, possibly-mutable named global), read its
 * already-written bytes straight out of its section and hand back
 * the real value - so the caller can emit a true LDFi/LDGi immediate
 * instead of a symbol reference. Any doubt at all (wrong symbol
 * range, missing section, out-of-bounds offset) returns 0 and the
 * caller falls back to the existing symbol-based path.
 * =================================================================== */

static int to8_try_read_float_const(Sym *sym, int bt, double *out_val)
{
    ElfSym *esym;
    Section *sec;
    int size = (bt == VT_FLOAT) ? 4 : 8;
    unsigned long offset;

    if (!sym || sym->v < SYM_FIRST_ANOM)
        return 0;
    esym = elfsym(sym);
    if (!esym || esym->st_shndx == 0)
        return 0;
    if (!tcc_state || esym->st_shndx >= tcc_state->nb_sections)
        return 0;

    sec = tcc_state->sections[esym->st_shndx];
    if (!sec || !sec->data)
        return 0;

    offset = (unsigned long)esym->st_value;
    if (offset + size > sec->data_offset)
        return 0;

    if (bt == VT_FLOAT) {
        float f;
        memcpy(&f, sec->data + offset, sizeof f);
        *out_val = (double)f;
    } else {
        double d;
        memcpy(&d, sec->data + offset, sizeof d);
        *out_val = d;
    }
    return 1;
}

/* ===================================================================
 * Load / Store
 * =================================================================== */
/* Loads a float/double SValue's addressing mode (VT_LOCAL / VT_LLOCAL /
 * VT_CONST) into either F (want_g=0) or G (want_g=1). Shared by
 * load()'s TREG_F0 branch and gen_opf()'s operand loads. The
 * "not VT_LVAL" fallback (symbol/local address-of quirk, and the
 * lazy int->float conversion - gen_cvt_itof() emits nothing, a
 * promoted int stays in R0 typed float) converts from R0: OP_ITOF
 * to F, OP_ITOG to G (v8.35.7). */
static void to8_load_fg(SValue *sv, int bt, int want_g)
{
    int v = sv->r & VT_VALMASK;
    int fc = sv->c.i;
    to8_opcode own   = want_g ? (bt == VT_FLOAT ? OP_LDG4  : OP_LDG8)
                               : (bt == VT_FLOAT ? OP_LDF4  : OP_LDF8);
    to8_opcode deref = want_g ? (bt == VT_FLOAT ? OP_LDG4m : OP_LDG8m)
                               : (bt == VT_FLOAT ? OP_LDF4m : OP_LDF8m);
    to8_opcode derefi = want_g ? (bt == VT_FLOAT ? OP_LDG4i : OP_LDG8i)
                               : (bt == VT_FLOAT ? OP_LDF4i : OP_LDF8i);
    to8_opcode imm   = want_g ? OP_LDGi : OP_LDFi;

    if (sv->r & VT_LVAL) {
        if (v == VT_LOCAL) {
            e_op_slot(own, fc);
        } else if (v == VT_LLOCAL) {
            e_op_slot(derefi, fc);
        } else if (v == VT_CONST) {
            if (bt == VT_FLOAT) {
                double fval;
                if (to8_try_read_float_const(sv->sym, bt, &fval))
                    e_op_fimm(imm, fval);
                else
                    e_op_addr(deref, sv->sym, fc);
            } else {
                e_op_addr(deref, sv->sym, fc);
            }
        } else if (v < VT_CONST) {
            int temp = to8_temp_alloc(4, 4);
            e_op_slot(OP_ST, temp);
            e_op_slot(derefi, temp);
            to8_temp_free(temp, 4, 4);
        } else {
            tcc_error("TO8: unsupported float load addressing mode (v=%#x)", v);
        }
    } else if (v == VT_CONST) {
        /* Bare compile-time constant, NO VT_LVAL: TCC carries the
         * literal directly in sv->c, no data-section symbol involved
         * at all - a different case from VT_LVAL+VT_CONST above.
         * Narrowed to float precision either way - this backend's
         * F/G registers are 32-bit only, same end result a memory-
         * backed double constant would get on load. */
        double fval = (bt == VT_FLOAT) ? (double)sv->c.f : sv->c.d;
        e_op_fimm(imm, fval);
    } else if (!want_g) {
        if (v == VT_LOCAL)
            e_op_slot(own, fc);
        else
            e_op(OP_ITOF);
    } else if (v == TREG_R0) {
        e_op(OP_ITOG); /* lazy int->float: R0 (raw int) -> G */
    } else {
        tcc_error("TO8: internal error - to8_load_fg(want_g=1) called "
                  "on an unsupported non-lvalue operand (v=%#x)", v);
    }
}

void load(int r, SValue *sv)
{
    int v, ft, fc, bt;
    int is_unsigned;
    to8_opcode ldop;

    ft = sv->type.t & ~VT_DEFSIGN;
    fc = sv->c.i;
    v = sv->r & VT_VALMASK;
    ft &= ~(VT_VOLATILE | VT_CONSTANT);
    bt = ft & VT_BTYPE;
    is_unsigned = (sv->type.t & VT_UNSIGNED) != 0;
    ldop = to8_byte_suffix_ld(bt, is_unsigned);

    if (r == TREG_F0) {
        if (bt == VT_FLOAT || bt == VT_DOUBLE) {
            to8_load_fg(sv, bt, 0);
        } else {
            tcc_error("TO8: internal error - load(TREG_F0, ...) called with "
                      "non-float/double type (bt=%#x)", bt);
        }
        return;
    }

    if (!(sv->r & VT_LVAL) && v < TREG_MEM && v != VT_CONST && v != VT_LOCAL &&
        v != VT_LLOCAL && v != VT_CMP && v != VT_JMP && v != VT_JMPI) {
        if (v == r) return;
    }

    if (sv->r & VT_LVAL) {
        if (v == VT_LOCAL) {
            e_op_slot(OP_LD, fc);
        } else if (v == VT_LLOCAL) {
            e_op_slot(ldop, fc);
        } else if (v == VT_CONST) {
            e_op_addr(to8_byte_suffix_ld_global(bt, is_unsigned), sv->sym, fc);
        } else if (v == TREG_R0) {
            e_op(to8_byte_suffix_ld_r(bt, is_unsigned));
        } else if (v < VT_CONST) {
            int temp = to8_temp_alloc(4, 4);
            e_op_slot(OP_ST, temp);
            e_op_slot(ldop, temp);
            to8_temp_free(temp, 4, 4);
        } else {
            tcc_error("TO8: unsupported load addressing mode (v=%#x)", v);
        }
    } else {
        switch (v) {
        case VT_CONST:
            if (sv->r & VT_SYM)
                e_op_addr(OP_LDi, sv->sym, fc);
            else
                e_op_imm(OP_LDi, fc);
            break;
        case VT_LOCAL:
            e_op_slot(OP_LEA, fc);
            break;
        case VT_LLOCAL:
            e_op_slot(OP_LD, fc);
            break;
        case VT_CMP:
            e_op(to8_get_set_cond(sv->c.i));
            break;
        case VT_JMP:
            e_op_imm(OP_LDi, 0);
            gsym(fc);
            e_op_imm(OP_LDi, 1);
            break;
        case VT_JMPI:
            e_op_imm(OP_LDi, 1);
            gsym(fc);
            e_op_imm(OP_LDi, 0);
            break;
        default:
            if (v == r) return;
            if (v >= TREG_MEM) {
                e_op_slot(ldop, fc);
            }
            break;
        }
    }
}

void store(int r, SValue *v)
{
    int fr, bt, fc;
    to8_opcode stop;

    if (r >= NB_REGS) {
        int vbt = vtop->type.t & VT_BTYPE;
        r = (vbt == VT_FLOAT || vbt == VT_DOUBLE) ? TREG_F0 : TREG_R0;
        load(r, vtop);
    }

    fr = v->r & VT_VALMASK;
    bt = v->type.t & VT_BTYPE;
    fc = v->c.i;
    bt &= ~(VT_VOLATILE | VT_CONSTANT);
    stop = to8_byte_suffix_st(bt);

    /* v8.35.7 lazy conversion: a float-typed value still in R0 is a
     * parked raw int (floats live in F0). Convert before storing so
     * a spill (save_reg_upstack -> store(TREG_R0, ...)) saves the
     * float, not the raw int bits. */
    if (r == TREG_R0 && (bt == VT_FLOAT || bt == VT_DOUBLE)) {
        e_op(OP_ITOF);
        r = TREG_F0;
    }

    if (r == TREG_F0) {
        to8_opcode st = (bt == VT_FLOAT) ? OP_STF4 : OP_STF8;
        to8_opcode stm = (bt == VT_FLOAT) ? OP_STF4m : OP_STF8m;
        to8_opcode stmi = (bt == VT_FLOAT) ? OP_STF4i : OP_STF8i;
        if (fr == VT_LOCAL) {
            e_op_slot(st, fc);
        } else if (fr == VT_LLOCAL) {
            e_op_slot(stmi, fc);
        } else if (fr == VT_CONST) {
            e_op_addr(stm, v->sym, fc);
        } else if (fr < VT_CONST) {
            int temp = to8_temp_alloc(4, 4);
            e_op_slot(OP_ST, temp);
            e_op_slot(stmi, temp);
            to8_temp_free(temp, 4, 4);
        } else {
            tcc_error("TO8: unsupported float store addressing mode (fr=%#x)", fr);
        }
        return;
    }

    if (fr == VT_LOCAL) {
        e_op_slot(OP_ST, fc);
    } else if (fr == VT_LLOCAL) {
        e_op_slot(stop, fc);
    } else if (fr == VT_CONST && (v->r & VT_SYM)) {
        e_op_addr(to8_byte_suffix_st_global(bt), v->sym, fc);
    } else if (v->r & VT_LVAL) {
        /*
         * The destination address is described by `fr`.
         *
         * Single-register critical case:
         * if fr == TREG_R0, R0 held the address on entry,
         * but now holds the value to write after load(r, vtop).
         * fc is the slot where TCC spilled that address.
         */
        if (fr == TREG_R0) {
            /*
             * R0 already holds the VALUE to write (load(r, vtop) put it
             * there just above). fc already holds the destination ADDRESS
             * (a reliable backup made by save_reg_upstack before R0 gets
             * reused). ST1/ST2/ST4 semantics: *(type*)slot_arg = R0.
             * R0 and fc are therefore ALREADY in the correct position -
             * no temp needed, unlike the previous version which swapped
             * value and address.
             */
            e_op_slot(stop, fc);
        } else {
            int addr_slot = to8_temp_alloc(4, 4);
            e_op_slot(OP_ST, addr_slot);
        
            e_op_slot(stop, addr_slot);
        
            to8_temp_free(addr_slot, 4, 4);
        }
    }
}

/* ===================================================================
 * Binary integer operations
 * =================================================================== */

/* ===================================================================
 * to8_spill_and_reload - spill R0, then reload the LEFT operand.
 *
 * FIXED (v7.27.1): the old version reloaded from 'c1' even when c1
 * was not the left operand's slot, causing wrong code like:
 *   ST 8       ; save a*b
 *   ST 4       ; save d
 *   LD 8       ; BUG: should reload d (slot 4), not a*b (slot 8)
 *   MUL 32     ; R0 *= c
 *
 * The fix: callers must pass the EXACT slot of the left operand.
 * This function now asserts that 'left_slot' is 4-aligned and uses it
 * directly, instead of reusing a potentially wrong 'c1' temp.
 * =================================================================== */
static int to8_spill_and_reload(int left_slot)
{
    int temp = to8_temp_alloc(4, 4);

    /* Spill current R0 (the right operand) into a fresh temp. */
    e_op_slot(OP_ST, temp);

    /* Reload the LEFT operand from its known slot. */
    e_op_slot(OP_LD, left_slot);

    return temp;
}

/* ===================================================================
 * to8_left_const_global - materialize a LEFT operand still in its
 * address-encoded SValue (VT_CONST [+VT_LVAL] && VT_SYM: c.i holds the
 * symbol ADDEND, 0 for a plain scalar - v8.18.0 documented the family,
 * "never its runtime value"). Adding such a value to any expression
 * would read raw slot 0 - the return block (ex-"param[-1]"), now
 * caught by slot_desc's tripwire.
 *
 * Precondition: the caller has loaded the RIGHT operand into R0
 * (its gv(RC_*) call just happened) and the LEFT boolean test
 * ("v1 == VT_CONST && (vtop[-1].r & VT_SYM)") just selected this path.
 * This helper spills the right operand into a fresh temp slot, then
 * lets load() fetch the LEFT operand's real value into R0 (LD4m _sym
 * for a global lvalue, LDi _sym for a bare symbol address - load()
 * dispatches both correctly). Returns the temp slot now holding the
 * right operand, ready for the caller's slot-form OP; the caller
 * frees it right after emitting the op.
 * Used by: gen_opi (commutative/non-commutative slots), the CMP branch,
 * and gen_opi_shift - the remedy pattern is written exactly once here.
 * =================================================================== */
static int to8_left_const_global(void)
{
    int temp = to8_temp_alloc(4, 4);

    /* Spill the right operand currently in R0 into a fresh temp. */
    e_op_slot(OP_ST, temp);

    /* Fetch the LEFT operand's real value (its address, resolved by
     * load()'s VT_SYM dispatch) into R0. */
    load(TREG_R0, vtop - 1);

    return temp;
}

static void gen_opi_shift(int op)
{
    to8_opcode slot_op, imm_op;
    int amount_is_const = (vtop->r & VT_VALMASK) == VT_CONST && !(vtop->r & VT_SYM);
    int amount_val = amount_is_const ? vtop->c.i : 0;

    to8_get_arith_ops(op, &slot_op, &imm_op);

    if (amount_is_const) {
        vpop();
        gv(RC_INT);
        e_op_imm(imm_op, amount_val);
        vtop->r = TREG_R0;
        vtop->r2 = VT_CONST;
    } else {
        int v1, c1, temp;
        v1 = vtop[-1].r & VT_VALMASK;
        c1 = vtop[-1].c.i;


        if (v1 == TREG_R0) {
            int pre_spill = to8_temp_alloc(4, 4);
            e_op_slot(OP_ST, pre_spill);
            c1 = pre_spill;
        }
        gv(RC_INT);
        if (v1 != TREG_R0) {
            v1 = vtop[-1].r & VT_VALMASK;
            c1 = vtop[-1].c.i;
        }
        /* v7.28.1 fix: pass the EXACT left operand slot, handling TREG_R1 too */
        if (v1 == VT_CONST && (vtop[-1].r & VT_SYM)) {
            /* v-remake: identical blind spot to the CMP branch - a GLOBAL
             * left operand (e.g. "glob << x") carries c.i = addend, not a
             * slot; the raw spill_and_reload(c1) read the return block.
             * Same v8.18.0 remedy: spill the right operand already in R0
             * (gv(RC_INT) above), load the real left value, then shift
             * against the spilled right slot. */
            int temp = to8_left_const_global();
            e_op_slot(slot_op, temp);
            to8_temp_free(temp, 4, 4);
            vtop--;
            vtop->r = TREG_R0;
            vtop->r2 = VT_CONST;
            return;
        }
        int left_slot = c1;
        temp = to8_spill_and_reload(left_slot);
        e_op_slot(slot_op, temp);
        to8_temp_free(temp, 4, 4);
        vtop--;
        vtop->r = TREG_R0;
        vtop->r2 = VT_CONST;
    }
}

void gen_opi(int op)
{
    int v1, c1;

    /* v8.26.2: LEFT operand is an LVALUE whose ADDRESS is in R0
     * (r == TREG_R0|VT_LVAL) -- e.g. the working copy of a duplicated
     * lvalue ("col[iter] += one") or "*p + x". R0 holds the ADDRESS,
     * but the v1 == TREG_R0 pre-spill below treats the R0 content as
     * the operand VALUE: it stored the address into a slot that was
     * then added to `one` (ADD2 24,16 = address+one). Route through
     * the standard save_reg_upstack so ALL R0 claimants (including the
     * store copy of the duplicated lvalue) get spilled and VT_LLOCAL-
     * marked; the existing VT_LLOCAL materialization block below then
     * loads the pointed-to VALUE into a fresh slot. The RIGHT operand
     * needs no equivalent: gv()->load() already dereferences an
     * R0|VT_LVAL right operand via LDxr. */
    if ((vtop[-1].r & (VT_VALMASK | VT_LVAL)) == (TREG_R0 | VT_LVAL)) {
        save_reg_upstack(TREG_R0, 0);
        /* vtop[-1] is now VT_LLOCAL|VT_LVAL @ its spill slot:
         * falls through into the existing left-LLOCAL block below */
    }

    /* v8.26.1: materialize VT_LLOCAL operands BEFORE anything below
     * reads vtop[-1].c.i / vtop->c.i as a VALUE slot. VT_LLOCAL means
     * the slot holds a POINTER (save_reg_upstack spill of an lvalue
     * address, e.g. "col[iter] += one"): LD/LD4 the pointed-to value
     * into a fresh temp slot, rewrite the SValue as plain VT_LOCAL.
     * RIGHT first (it owns R0), then LEFT (save_reg(TREG_R0) guards
     * the case where the right operand is a raw value still in R0).
     * Left-in-R0 and VT_LLOCAL are mutually exclusive (distinct
     * VT_VALMASK values), so no other interaction is possible. */
    if ((vtop->r & VT_VALMASK) == VT_LLOCAL && !(vtop->r & VT_SYM)) {
        int vs = to8_temp_alloc(4, 4);
        e_op_slot(to8_byte_suffix_ld(vtop->type.t & VT_BTYPE,
                                     (vtop->type.t & VT_UNSIGNED) != 0),
                  vtop->c.i);
        e_op_slot(OP_ST, vs);
        vtop->r = VT_LOCAL | VT_LVAL;
        vtop->c.i = vs;
    }
    if ((vtop[-1].r & VT_VALMASK) == VT_LLOCAL && !(vtop[-1].r & VT_SYM)) {
        int vs = to8_temp_alloc(4, 4);
        if ((vtop->r & VT_VALMASK) == TREG_R0)
            save_reg(TREG_R0);
        e_op_slot(to8_byte_suffix_ld(vtop[-1].type.t & VT_BTYPE,
                                     (vtop[-1].type.t & VT_UNSIGNED) != 0),
                  vtop[-1].c.i);
        e_op_slot(OP_ST, vs);
        vtop[-1].r = VT_LOCAL | VT_LVAL;
        vtop[-1].c.i = vs;
    }

    if (op == TOK_SHL || op == TOK_SAR || op == TOK_SHR) {
        gen_opi_shift(op);
        return;
    }

    if (op == TOK_LT || op == TOK_GT || op == TOK_LE || op == TOK_GE ||
        op == TOK_EQ || op == TOK_NE || op == TOK_ULT || op == TOK_UGT ||
        op == TOK_ULE || op == TOK_UGE) {

        int is_unsigned_cmp = (op == TOK_ULT || op == TOK_UGT ||
                                op == TOK_ULE || op == TOK_UGE);
        int tst_ok = (op == TOK_EQ || op == TOK_NE ||
                      op == TOK_LT || op == TOK_GT || op == TOK_LE || op == TOK_GE);

        if ((vtop->r & VT_VALMASK) == VT_CONST && !(vtop->r & VT_SYM)) {
            int c0 = vtop->c.i;
            vpop();
            gv(RC_R0);
            if (!(c0 == 0 && tst_ok)) {
                e_op_imm(is_unsigned_cmp ? OP_UCMPi : OP_CMPi, c0);
            }
            vset_VT_CMP(op);
            return;
        }

        if ((vtop[-1].r & VT_VALMASK) == VT_CONST && !(vtop[-1].r & VT_SYM)) {
            vswap();
            gen_opi(to8_swap_cmp_op(op));
            return;
        }

        gv(RC_R0);
        v1 = vtop[-1].r & VT_VALMASK;
        c1 = vtop[-1].c.i;

        if (v1 == VT_CONST && (vtop[-1].r & VT_SYM)) {
            /* v-remake: the comparison branch never had the v8.18.0
             * dispatch - a GLOBAL left operand (VT_CONST|VT_LVAL|VT_SYM,
             * c.i = addend = 0 for a plain scalar) was taken raw as
             * left_slot, reading raw slot 0 = the return block (ex-
             * "param[-1]"): CMP2 24,12/CMP2 32,12 in Dhrystone's
             * "while (Int_1_Loc < Int_2_Loc)" and "Enum_Loc == Func_1
             * (...)", comparing against garbage every iteration. Reaching
             * here with v1 == VT_CONST implies VT_SYM (a true literal
             * left was vswapped above; literal right was folded above),
             * so the test selects exactly the global class. Remedy:
             * spill the right operand already in R0, load() the real
             * left value, then compare against the spilled right slot. */
            int temp = to8_left_const_global();
            e_op_slot(is_unsigned_cmp ? OP_UCMP : OP_CMP, temp);
            to8_temp_free(temp, 4, 4);
            vtop--;
            vset_VT_CMP(op);
            return;
        }

        {
            int left_slot = c1;
            int temp = to8_spill_and_reload(left_slot);
            e_op_slot(is_unsigned_cmp ? OP_UCMP : OP_CMP, temp);
            to8_temp_free(temp, 4, 4);
        }

        vtop--;
        vset_VT_CMP(op);
        return;
    }

    v1 = vtop[-1].r & VT_VALMASK;
    c1 = vtop[-1].c.i;
    
    /*
     * v8.10.0: fast path when BOTH operands are already plain, unmodified
     * local slots (VT_LOCAL/VT_LLOCAL, no symbol) - the extremely common
     * case of e.g. "a / b", "a % b", "a - b" where a and b are simple
     * variables. Checked HERE, before any gv() call, because gv() would
     * force the right operand into R0 and destroy the information that
     * it already lives in a stable slot we can reference directly.
     *
     * Applies uniformly to commutative AND non-commutative ops: neither
     * operand is ever routed through R0 in a way that would need a
     * later role swap, so there is nothing non-commutativity-specific
     * to worry about here. Skips the whole gv(RC_INT)+spill-to-temp
     * dance entirely: LD left ; <op> right, which the existing OP2
     * peephole still fuses into a single ADD2/SUB2/MUL2/DIV2/MOD2.
     *
     * Before this fix, div_simple(a,b){return a/b;} compiled to 5
     * instructions (ADJ -4; MOV temp,b; DIV2 a,temp; ADJ 4; RET) because
     * the right operand (b) was unconditionally forced into R0 first,
     * then had to be spilled out of the way so the left operand (a)
     * could be reloaded into R0 for the non-commutative DIV. Now it
     * compiles to 2 (DIV2 a,b; RET), matching mul_simple.
     */
    {
        int rv = vtop->r & VT_VALMASK;
        if ((rv == VT_LOCAL || rv == VT_LLOCAL) && !(vtop->r & VT_SYM)
            && (v1 == VT_LOCAL || v1 == VT_LLOCAL) && !(vtop[-1].r & VT_SYM)) {
            to8_opcode slot_op, imm_op;
            if (to8_get_arith_ops(op, &slot_op, &imm_op) < 0) { vtop--; return; }
            int rslot = vtop->c.i;
	    
            int lslot = c1;
	    
	    save_reg(TREG_R0);
            e_op_slot(OP_LD, lslot);
            e_op_slot(slot_op, rslot);
            vtop--;
            vtop->r = TREG_R0;
            vtop->r2 = VT_CONST;
            return;
        }
    }
    
    /*
     * v7.39.0: capture whether the RIGHT operand (top of stack) is a
     * plain constant BEFORE gv(RC_INT) materializes it into R0 and
     * destroys that information. Needed for the fast path below, which
     * handles the extremely common "variable - constant" shape (SUB/
     * DIV/MOD with a constant right-hand side, e.g. "d - 1", "p - 1",
     * "i % 10") without spilling the constant to a temp slot first.
     *
     * The existing code only special-cased a constant LEFT operand
     * (e.g. "1 - d"); a constant RIGHT operand with SUB/DIV/MOD fell
     * through to the generic to8_spill_and_reload() dance instead,
     * wasting one instruction: LDi <const> ; ST <temp> ; LD <left> ;
     * <op> <temp> (the last two fused into <op>2 by the peephole),
     * instead of the two-instruction LD <left> ; <op>i <const>.
     */
    int v0_is_const = (vtop->r & VT_VALMASK) == VT_CONST && !(vtop->r & VT_SYM);
    int c0 = v0_is_const ? vtop->c.i : 0;
    
    if (!to8_is_commutative(op) && v0_is_const && v1 != VT_CONST) {
        to8_opcode slot_op, imm_op;
        if (to8_get_arith_ops(op, &slot_op, &imm_op) < 0) { vpop(); return; }
        vpop();                 /* drop the constant right operand */
        gv(RC_INT);             /* materialize the LEFT operand into R0 */
        e_op_imm(imm_op, c0);   /* R0 = R0 op constant, one instruction, no spill */
        vtop->r = TREG_R0;
        vtop->r2 = VT_CONST;
        return;
    }
    
    /* v8.31.0: commutative op, LEFT already in R0, RIGHT constant.
     * R0 holds the left operand and +,*,&,|^ ignore operand order:
     * "R0 = R0 + c0" is a single ADDi. Kills the whole
     * pre-spill + const-load + spill-and-reload dance:
     *   ST pre ; LDi c0 ; ST tmp ; LD pre ; ADD tmp  (5 emitted, 1 dead)
     * becomes:
     *   ADDi c0
     * Mirror of the v7.39.0 fast path above, which only covers the
     * NON-commutative ops (where R0=left is an obligation, not a luxury).
     */
     if (v0_is_const && v1 == TREG_R0 && to8_is_commutative(op)) {
         to8_opcode slot_op, imm_op;
         if (to8_get_arith_ops(op, &slot_op, &imm_op) < 0) { vpop(); vpop(); return; }
         vpop();                 /* drop the constant right operand */
         e_op_imm(imm_op, c0);   /* R0 += c0 - no pre-spill, no spill-and-reload */
         vtop->r = TREG_R0;
         vtop->r2 = VT_CONST;
         return;
     }

#if 1
    if (v1 == TREG_R0) {
        int pre_spill = to8_temp_alloc(4, 4);
        e_op_slot(OP_ST, pre_spill);
        c1 = pre_spill;
    }

    gv(RC_INT);

    if (v1 != TREG_R0) {
        v1 = vtop[-1].r & VT_VALMASK;
        c1 = vtop[-1].c.i;
    }
#else
    if (v1 == TREG_R0) {
        int pre_spill = to8_temp_alloc(4, 4);
        
        /* R0 holds the left operand: save it before gv(RC_INT),
        which will load and thus overwrite R0 with the right operand. */
        e_op_slot(OP_ST, pre_spill);
        
        /*
        * Important: the left SValue must now describe its real
        * location. Otherwise the branches below still believe
        * the left operand is in R0.
        */
        vtop[-1].r = VT_LOCAL;
        vtop[-1].r2 = VT_CONST;
        vtop[-1].c.i = pre_spill;
        
        v1 = VT_LOCAL;
        c1 = pre_spill;
    }
    
    gv(RC_INT);
    
    /* gv() may have modified/spilled vstack entries: re-read the real state. */
    v1 = vtop[-1].r & VT_VALMASK;
    c1 = vtop[-1].c.i;
#endif 

    {
        to8_opcode slot_op, imm_op;
        if (to8_get_arith_ops(op, &slot_op, &imm_op) < 0) {
            vtop--; return;
        }

        if (to8_is_commutative(op)) {
            if (v1 == VT_CONST && !(vtop[-1].r & VT_SYM)) {
                /* Left operand is a true literal (5, 1, ...): c1 IS
                 * its value. Unchanged from the original code. */
                e_op_imm(imm_op, c1);
            } else if (v1 == VT_CONST && (vtop[-1].r & VT_SYM)) {
                /* Left operand is a GLOBAL SYMBOL (e.g. Int_1_Loc):
                 * c1 is its addend (0 for a plain scalar), NOT its
                 * value (v8.18.0 remedy). Factored into the shared
                 * to8_left_const_global() helper (also used by the
                 * CMP and SHL branches) - emitted sequence identical,
                 * the raw e_op_slot(OP_ST/OP_LD) copy lived here. */
                int right_tmp = to8_left_const_global();
                e_op_slot(slot_op, right_tmp);
                to8_temp_free(right_tmp, 4, 4);
            } else if (v1 == TREG_R0) {
                /* v1 is in R0: spill R0, reload left operand from its slot. */
                int temp = to8_spill_and_reload(c1);
                e_op_slot(slot_op, temp);
                to8_temp_free(temp, 4, 4);
            } else {
                e_op_slot(slot_op, c1);
            }
        } else {
            /* Non-commutative: SUB, DIV, MOD */
            if (v1 == VT_CONST) {
                /* Left operand is a constant OR a global symbol -
                 * load() handles BOTH correctly (v8.18.0 remedy,
                 * factored into the shared to8_left_const_global()
                 * helper: identical emitted sequence). */
                int temp = to8_left_const_global();
                e_op_slot(slot_op, temp);    /* R0 = left OP spilled_right */
                to8_temp_free(temp, 4, 4);
            } else {
               int temp = to8_spill_and_reload(c1);
                e_op_slot(slot_op, temp);
                to8_temp_free(temp, 4, 4);
            }
        }
    }

    vtop--;
    vtop->r = TREG_R0;
    vtop->r2 = VT_CONST;
}

/* ===================================================================
 * Binary float operations
 * =================================================================== */

/* If sv is a compile-time float/double constant - either a bare
 * literal carried directly in sv->c, or a reference to an anonymous
 * data-section symbol - returns its value in *out and 1. Returns 0
 * otherwise, examining sv for nothing beyond its addressing mode. */
static int to8_float_const_value(SValue *sv, int bt, double *out)
{
    int v = sv->r & VT_VALMASK;
    if (v != VT_CONST)
        return 0;
    if (sv->r & VT_LVAL)
        return to8_try_read_float_const(sv->sym, bt, out);
    *out = (bt == VT_FLOAT) ? (double)sv->c.f : sv->c.d;
    return 1;
}

/* v == 2^n for some integer n? Exact test via frexp(): v = m * 2^e
 * with 0.5 <= m < 1 for any normal positive v; v is an exact power
 * of two iff m == 0.5 exactly, in which case v == 2^(e-1). Negative
 * v is rejected here - a negated power of two (e.g. "-2.0 * x") is a
 * known, deliberately unhandled case for now. */
static int to8_pow2_exponent(double v, int *out_n)
{
    int e;
    double m;
    if (v <= 0.0)
        return 0;
    m = frexp(v, &e);
    if (m != 0.5)
        return 0;
    *out_n = e - 1;
    return 1;
}


void gen_opf(int op)
{
    int bt;
    int left_was_f0 = (vtop[-1].r & VT_VALMASK) == TREG_F0;
    int is_commutative = (op == '+' || op == '*');
    int is_cmp = (op == TOK_LT || op == TOK_GT || op == TOK_LE ||
                  op == TOK_GE || op == TOK_EQ || op == TOK_NE);

    /* try to use FSCALE */
    if (op == '*') {
        int n;
        double cval;

        /* Right operand is a power-of-two constant - drop it, scale
         * the left operand directly. Covers "x * 2.0". */
        bt = vtop->type.t & VT_BTYPE;
        if (to8_float_const_value(vtop, bt, &cval) 
                && to8_pow2_exponent(cval, &n) 
                && -128<=n && n<=127) {
            vpop();
            gv(RC_FLOAT);
            if (n != 0) /* n==0 means "* 1" - nothing to emit at all */
                e_op_imm(OP_FSCALEi, n);
            vtop->r = TREG_F0;
            vtop->r2 = VT_CONST;
            return;
        }

        /* Left operand is a power-of-two constant - the mandel()
         * shape, "2 * x". Swap first so the SAME logic above applies
         * uniformly, then fall through the swapped positions. */
        bt = vtop[-1].type.t & VT_BTYPE;
        if (to8_float_const_value(&vtop[-1], bt, &cval) 
                && to8_pow2_exponent(cval, &n)
                && -128<=n && n<=127) {
            vswap();
            vpop();
            gv(RC_FLOAT);
            if (n != 0)
                e_op_imm(OP_FSCALEi, n);
            vtop->r = TREG_F0;
            vtop->r2 = VT_CONST;
            return;
        }
    }
    
    /*
     * Fast path: left operand already in F, and we can avoid ever
     * materializing the right operand into F at all - thanks to
     * commutativity for +/*, or a free operator inversion for
     * comparisons. This bypasses gv(RC_FLOAT) entirely for the right
     * operand, which also bypasses TCC's own save_reg()-driven spill
     * of the left operand that gv() would otherwise trigger (see
     * v8.0.1 changelog: confirmed empirically on mandel() - a
     * redundant STF4 appeared right after FMOV precisely because
     * gv() has no way to know the left operand was already safely
     * copied to G).
     */
    if (left_was_f0 && (is_commutative || is_cmp)) {
        bt = vtop->type.t & VT_BTYPE;
        to8_load_fg(vtop, bt, 1); /* G = right operand; F untouched (= left) */

        if (is_cmp) {
            e_op(OP_FCMP); /* R0 = sign(G - F) = sign(right - left) */
            vtop--;
            vset_VT_CMP(to8_swap_cmp_op(op)); /* corrects the flipped sign */
            return;
        }

        e_op(op == '+' ? OP_FADD : OP_FMUL); /* F = G op F = right op left */
        vtop--;
        vtop->r = TREG_F0;
        vtop->r2 = VT_CONST;
        return;
    }

    /* FSUB/FDIV (or a comparison whose left wasn't in F to begin with)
     * cannot use the trick above - preserve the left operand via
     * FMOV before it gets clobbered by gv() below. */
    if (left_was_f0)
        e_op(OP_FMOV);

    gv(RC_FLOAT); /* forces the RIGHT operand (vtop) into F */
    bt = vtop->type.t & VT_BTYPE;
    if (is_cmp) {
        if (!left_was_f0)
            to8_load_fg(&vtop[-1], bt, 1);
        e_op(OP_FCMP);
        vtop--;
        vset_VT_CMP(op);
        return;
    }

    {
        to8_opcode fop;
        switch (op) {
        case '+': fop = OP_FADD; break;
        case '-': fop = OP_FSUB; break;
        case '*': fop = OP_FMUL; break;
        case '/': fop = OP_FDIV; break;
        default: fop = OP_NOP; break;
        }
        if (fop != OP_NOP) {
            if (!left_was_f0)
                to8_load_fg(&vtop[-1], bt, 1);
            e_op(fop);
        }
        vtop--;
        vtop->r = TREG_F0;
        vtop->r2 = VT_CONST;
    }
}

/* ===================================================================
 * Type conversions
 * =================================================================== */

void gen_cvt_itof(int t)
{
    /* lazy (v8.35.7): conversion deferred to load - OP_ITOF to F,
     * OP_ITOG to G. Exception: an int lvalue (local/global/struct)
     * has not been evaluated into R0 yet - gen_cast() in tccgen.c
     * only retags its type, so materialize the raw int into R0 first.
     * Otherwise the load paths would read int storage as float. */
    if (vtop->r & VT_LVAL)
        gv(RC_INT);
}
void gen_cvt_ftoi(int t)
{
    /* Materialize the source into F0 first: a float LVALUE (param,
     * local, global) is still unevaluated here, and a lazily-promoted
     * int (r=TREG_R0 typed float) needs OP_ITOF - FTOI must not read
     * a stale F0. Then FTOI moves the value F0 -> R0, so retag the
     * register: the old TREG_F0 tag left the SValue claiming "in F0,
     * typed int" and a spill (save_reg_upstack -> store(TREG_F0,
     * int-typed temp)) took the float store path, emitting an
     * OP_STF8 with a slot operand the STF8i macro does not take. */
    gv(RC_FLOAT);
    e_op(OP_FTOI);
    vtop->r = TREG_R0;
    vtop->r2 = VT_CONST;
}
void gen_cvt_ftof(int t) { /* precision change placeholder */ }

/* ===================================================================
 * Function call ABI
 * =================================================================== */

ST_FUNC int gfunc_sret(CType *vt, int variadic, CType *ret,
                        int *ret_align, int *regsize)
{
    int size, align;
    *ret_align = TO8_STACK_ALIGN;
    *regsize = 4;
    size = type_size(vt, &align);
    if (size > 4) return 0;
    if (size == 4) ret->t = VT_INT;
    else if (size == 2) ret->t = VT_SHORT;
    else ret->t = VT_BYTE;
    ret->ref = NULL;
    return 1;
}

void gfunc_call(int nb_args)
{
    int i, size;
    SValue *func = &vtop[-nb_args];
    int arg_size = 0;

    /* spill register-backed arguments BEFORE the push loop so a value
       sitting in R0 (e.g. (conf.max_iter*81920)>>16) cannot be clobbered
       by the LD4m/LDI of subsequent arguments.
       vtop points at the last argument (the function is a Sym*, not on
       the value stack), so save_regs(0) covers all arguments. */
    save_regs(0);

    for (i = 0; i < nb_args; i++) {
        SValue *sv = &vtop[-i];
        int v = sv->r & VT_VALMASK;
        int is64 = ((sv->type.t & VT_BTYPE) == VT_LLONG);
        if (is64 && v == VT_CONST && !(sv->r & VT_SYM) && !(sv->r & VT_LVAL)) {
            /* QLONG immediate: 8 bytes, high word then low word
             * (pushes grow down; callee sees [lo][hi] contiguous) */
            e_push_imm((int)(sv->c.i >> 32));
            e_push_imm((int)sv->c.i);
            arg_size += 8;
        } else if (is64 && v == VT_LOCAL) {
            /* QLONG local: 8-byte value at [c.i] (lo) and [c.i+4] (hi);
             * push hi first so it lands at the higher address, matching
             * gfunc_prolog's 8-byte param slots */
            e_push_slot(sv->c.i + 4);
            e_push_slot(sv->c.i);
            arg_size += 8;
        } else if (v == VT_CONST && !(sv->r & VT_SYM) && !(sv->r & VT_LVAL)) {
            e_push_imm(sv->c.i);                /* immediate rvalue */
            arg_size += 4;
        } else if ((sv->r & VT_SYM) && !(sv->r & VT_LVAL)) {
            e_push_addr(sv->sym, sv->c.i);      /* TRUE address arg: &x, array
                                                   decay, function name */
            arg_size += 4;
        } else if (v == VT_LOCAL && (sv->r & VT_LVAL)) {
            e_push_slot(sv->c.i);               /* local: slot holds the value */
            arg_size += 4;
        } else if (v == VT_LOCAL) {
            /* local without VT_LVAL: the VALUE is the address itself
             * (array decay, &x) - push S+c.i, not the slot content */
            e_op_slot(OP_LEA, sv->c.i);
            e_push_r0();
            arg_size += 4;
        } else {
            load(TREG_R0, sv);                  /* everything else: global lvalue
                                                   (-> LD4m), *pp (-> LDxr),
                                                   spilled VT_LLOCAL (-> LD4) */
            e_push_r0();
            arg_size += 4;
        }
    }

    save_regs(0);

    if ((func->r & VT_VALMASK) == VT_CONST && (func->r & VT_SYM)) {
        e_op_addr(OP_CALLm, func->sym, func->c.i);
    } else if ((func->r & VT_LVAL) &&
               ((func->r & VT_VALMASK) == VT_LOCAL || (func->r & VT_VALMASK) == VT_LLOCAL)) {
        e_op_slot(OP_CALL, func->c.i);
    } else {
        load(TREG_R0, func);
        e_op(OP_CALLr);
    }

    if (nb_args > 0) {
        size = arg_size;
        to8_adjust(size);
    }

    vtop -= nb_args + 1;
}

/* ===================================================================
 * Peephole passes - run to a FIXED POINT, in gfunc_epilog, over the
 * finished list, and ONLY when the user opted in via -O1 or higher.
 * Each pass returns 1 if it changed the list, 0 otherwise; the driver
 * loop re-runs all three until a full round changes nothing.
 * =================================================================== */

static int to8_peephole_ext(void)
{
    int changed = 0;
    to8_line *cur = g_head;
    while (cur) {
        to8_line *nxt = cur->next;
        if (cur->op == OP_SHLi &&
            (cur->imm_val == 24 || cur->imm_val == 16) &&
            nxt && !nxt->is_target &&
            (nxt->op == OP_SARi || nxt->op == OP_SHRi) &&
            nxt->imm_val == cur->imm_val) {
            to8_opcode rep = (nxt->op == OP_SARi)
                ? (cur->imm_val == 24 ? OP_EXT1 : OP_EXT2)
                : (cur->imm_val == 24 ? OP_EXTu1 : OP_EXTu2);
            /* Mutate cur in place: same id/position/istarget survive,
             * so any label attached to cur stays correctly attached
             * to the fused EXT instruction. No new to8line, no malloc,
             * no to8insertafter needed anymore. */
            cur->op = rep;
            cur->kind = ARG_NONE;
            {
                const char *c = bare_comment(rep);
                if (c) { snprintf(cur->comment, sizeof cur->comment, "%s", c); cur->has_comment = 1; } else { cur->has_comment = 0;}
            }
            to8_unlink(nxt);
            nxt = cur->next;
            changed = 1;
        }
        cur = nxt;
    }
    return changed;
}

static int to8_peephole_mov(void)
{
    int changed = 0;
    to8_line *cur = g_head;
    while (cur) {
        to8_line *nxt = cur->next;
        if (cur->op == OP_LD &&
            nxt && !nxt->is_target && nxt->op == OP_ST) {
            if (cur->slot_a == nxt->slot_a &&
                cur->push_depth == nxt->push_depth) {
                /*
                 * LD X; ST X is a redundant self-store.
                 * Keep a target line alive when necessary.
                 */
                if (cur->is_target) {
                    cur->op = OP_NOP;
                    cur->kind = ARG_NONE;
                    cur->has_comment = 0;
                    to8_unlink(nxt);
                } else {
                    to8_line *scan_from = nxt->next;
                    to8_unlink(cur);
                    to8_unlink(nxt);
                    cur = scan_from;
                    changed = 1;
                    continue;
                }
            } else {
                int src_slot = cur->slot_a;
                int dst_slot = nxt->slot_a;
                char dst_desc[24];
                char src_desc[24];
            
                /*
                 * LD A; ST B becomes MOV B,A.
                 * Mutate cur in place so its id, label, and list position survive.
                 */
                cur->op = OP_MOV;
                cur->kind = ARG_SLOT2;
                cur->slot_a = dst_slot;
                cur->slot_b = src_slot;
            
                slot_desc(dst_desc, sizeof dst_desc, dst_slot);
                slot_desc(src_desc, sizeof src_desc, src_slot);
                snprintf(cur->comment, sizeof cur->comment,
                         "%s = %s", dst_desc, src_desc);
                cur->has_comment = 1;
            
                to8_unlink(nxt);
            }
            
            changed = 1;
            nxt = cur->next;
        }
        cur = nxt;
    }
    return changed;
}

/* ---- Single source of truth: what each opcode does to R0. ----
 * writes_r0: puts a NEW value into R0 (any R0 tracker must die).
 *   Defaults to TRUE: an opcode forgotten here only loses an
 *   optimization, never miscompiles.
 * reads_r0: observes R0 without changing it (trackers survive;
 *   the dead_r0_load scan must STOP - the pending load is consumed).
 *   Defaults to FALSE.
 * Raw inline asm (is_raw_text) is arbitrarily dangerous: forced to
 * write R0 so every consumer treats it as a full barrier.
 */
static int to8_writes_r0(const to8_line *ln)
{
    if (ln->is_raw_text)
        return 1;

    switch (ln->op) {
    /* untouched for R0: never WRITES R0 - includes the pure readers
     * (ST/PUSHr/JCC read it, ITOF consumes it into F) plus the F/G
     * family and slot-only transfers. Trackers may survive all of
     * these. Pure readers also appear in to8_reads_r0(), which is
     * what dead_r0_load-style consumers must check. */
    case OP_NOP: case OP_MOV: case OP_ADJ:
    case OP_PUSH: case OP_PUSHi:
    case OP_JRA:
    case OP_ST: case OP_ST1: case OP_ST2: case OP_ST4:      /* NEW */
    case OP_ST1m: case OP_ST2m: case OP_ST4m:               /* NEW */
    case OP_PUSHr:                                          /* NEW */
    case OP_JEQ: case OP_JNE: case OP_JLT:                  /* NEW */
    case OP_JGT: case OP_JLE: case OP_JGE:                  /* NEW */
    case OP_FMOV: case OP_ITOF: case OP_ITOG:
    case OP_LDFi: case OP_LDGi:
    case OP_LDF4: case OP_LDG4: case OP_LDF8: case OP_LDG8:
    case OP_LDF4m: case OP_LDG4m: case OP_LDF8m: case OP_LDG8m:
    case OP_LDF4i: case OP_LDG4i: case OP_LDF8i: case OP_LDG8i:
    case OP_STF4: case OP_STF8: case OP_STF4m: case OP_STF8m:
    case OP_STF4i: case OP_STF8i:
    case OP_FADD: case OP_FSUB: case OP_FMUL: case OP_FDIV:
    case OP_FSCALEi:
        return 0;
    default:
        return 1;
    }
}

static int to8_reads_r0(const to8_line *ln)
{
    if (ln->is_raw_text)
        return 1;
    switch (ln->op) {
    case OP_ST: case OP_ST1: case OP_ST2: case OP_ST4:
    case OP_ST1m: case OP_ST2m: case OP_ST4m:
    case OP_PUSHr:
    case OP_JEQ: case OP_JNE: case OP_JLT:
    case OP_JGT: case OP_JLE: case OP_JGE:
    case OP_ITOF: case OP_ITOG:
        return 1;
    default:
        return 0;
    }
}

/* If `ln` loads a compile-time constant into R0, set *val to it and
 * return 1; return 0 otherwise. Single definition of "const load".
 * Return flag, never a sentinel value in *val: -1 is a legal
 * constant. ARG_SYM is NOT a const load: it carries an ADDRESS. */
static int to8_line_const_load(const to8_line *ln, int *val)
{
    switch (ln->op) {
    case OP_LDi:
        if (ln->kind == ARG_IMM) { *val = ln->imm_val; return 1; }
        return 0;
    case OP_LDi_0:  *val = 0;  return 1;
    case OP_LDi_1:  *val = 1;  return 1;
    case OP_LDi_m1: *val = -1; return 1;
    default:
        return 0;
    }
}

/* v8.25.0: remove redundant constant re-loads. One invariant: R0
 * provably holds compile-time constant k (LDi ARG_IMM / LDi_0/1/m1
 * forms, per to8_line_const_load). Tracker dies ONLY on: a jump
 * target (alternate entry path may carry a different R0) or any
 * R0-writing line (to8_writes_r0). It survives everything else -
 * ST/PUSHr/JCC read R0, ADJ/PUSH/MOV/F-family never touch it.
 * Same one-invariant-per-pass structure as useless_ldf(); unlink
 * never changes R0, so the tracker is left untouched after it. */
static int to8_peephole_useless_const(void)
{
    int changed = 0;
    to8_line *cur = g_head;
    int active = 0, val = 0;

    while (cur) {
        to8_line *nxt = cur->next;
        int cval;

        if (cur->is_target)
            active = 0;

        if (active && to8_line_const_load(cur, &cval) && cval == val) {
            to8_unlink(cur);
            changed = 1;
            cur = nxt;
            continue;               /* tracker unchanged: R0 still holds k */
        }

        if (to8_line_const_load(cur, &cval)) {
            active = 1;
            val = cval;
        } else if (to8_writes_r0(cur)) {
            active = 0;
        }

        cur = nxt;
    }
    return changed;
}

static int to8_peephole_useless_ld(void)
{
    int changed = 0;
    to8_line *cur = g_head;
    int r0_holds_slot = -1;   /* -1 = unknown, else R0 == slot N's content */

    while (cur) {
        to8_line *nxt = cur->next;

        if (cur->is_target)
            r0_holds_slot = -1;

        if (cur->op == OP_LD && cur->kind == ARG_SLOT &&
            r0_holds_slot != -1 && cur->slot_a == r0_holds_slot) {
            to8_unlink(cur);
            changed = 1;
            cur = nxt;
            continue;
        }

        /* Tracker update by effect: LD/ST characterize (R0 == that
         * slot now), MOV may clobber the tracked SLOT (never R0),
         * generic R0 writers kill, everything else preserves. */
        if (cur->op == OP_LD && cur->kind == ARG_SLOT) {
            r0_holds_slot = cur->slot_a;
        } else if (cur->op == OP_ST && cur->kind == ARG_SLOT) {
            r0_holds_slot = cur->slot_a;
        } else if (cur->op == OP_MOV && cur->kind == ARG_SLOT2 &&
                   cur->slot_a == r0_holds_slot) {
            r0_holds_slot = -1;
        } else if (to8_writes_r0(cur)) {
            r0_holds_slot = -1;
        }

        cur = nxt;
    }
    return changed;
}

/*
 * Remove a dead integer load whose R0 value is overwritten later
 * without being read in between.
 *
 * The scan deliberately uses a whitelist of operations transparent to
 * R0. Any opcode not listed here stops the scan. This is conservative:
 * omitting a transparent opcode loses an optimization, but cannot change
 * program semantics.
 *
 * A load is removable only when:
 *   - it is a slot load that writes R0 (LD/LD1/LDu1/LD2/LDu2/LD4);
 *   - no instruction in between reads R0;
 *   - a later R0-writing load of the same family is encountered;
 *   - no jump target is crossed.
 *
 * ST/ST1/ST2/ST4, PUSHr, all calls and jumps, RET, arithmetic,
 * comparisons, conversions, and all register-deref loads are
 * intentionally NOT in the whitelist because they read R0 or may
 * observe/control-flow through it.
 */
static int to8_peephole_dead_r0_load(void)
{
    int changed = 0;
    to8_line *first;

    for (first = g_head; first; first = first->next) {
        to8_line *scan;

        if (first->is_target || first->kind != ARG_SLOT)
            continue;
        if (first->op != OP_LD && first->op != OP_LD1 &&
            first->op != OP_LDu1 && first->op != OP_LD2 &&
            first->op != OP_LDu2 && first->op != OP_LD4)
            continue;

        for (scan = first->next; scan; scan = scan->next) {
            if (scan->is_target)
                break;

            if (scan->op == OP_MOV || scan->op == OP_NOP ||
                scan->op == OP_ADJ || scan->op == OP_PUSH ||
                scan->op == OP_PUSHi ||
		scan->op == OP_LDFi_0 || scan->op == OP_LDGi_0 ||
                scan->op == OP_LDFi || scan->op == OP_LDGi ||
                scan->op == OP_LDF4 || scan->op == OP_LDG4 ||
                scan->op == OP_LDF8 || scan->op == OP_LDG8 ||
                scan->op == OP_LDF4m || scan->op == OP_LDG4m ||
                scan->op == OP_LDF8m || scan->op == OP_LDG8m ||
                scan->op == OP_LDF4i || scan->op == OP_LDG4i ||
                scan->op == OP_LDF8i || scan->op == OP_LDG8i ||
                scan->op == OP_STF4 || scan->op == OP_STF8 ||
                scan->op == OP_STF4m || scan->op == OP_STF8m ||
                scan->op == OP_STF4i || scan->op == OP_STF8i ||
                scan->op == OP_FMOV || scan->op == OP_FSCALEi ||
                scan->op == OP_FADD || scan->op == OP_FSUB ||
                scan->op == OP_FMUL || scan->op == OP_FDIV)
                continue;
            /* OP_FCMP and OP_FSGN are deliberately EXCLUDED - both write a
             * signed result into R0, exactly like the old OP_FCMP/OP_CMPG they
             * replace, so they must stop the scan like any other R0-writing
             * instruction. */

            if (scan->kind == ARG_SLOT &&
                (scan->op == OP_LD || scan->op == OP_LD1 ||
                 scan->op == OP_LDu1 || scan->op == OP_LD2 ||
                 scan->op == OP_LDu2 || scan->op == OP_LD4)) {
                to8_unlink(first);
                changed = 1;
                break;
            }

            break;
        }
    }
    return changed;
}

static int to8_peephole_ld_deref(void)
{
    int changed = 0;
    to8_line *cur = g_head;
    while (cur) {
        to8_line *nxt = cur->next;
        if (cur->op == OP_LD &&
            nxt && !nxt->is_target &&
            (nxt->op == OP_LD1r || nxt->op == OP_LDu1r ||
             nxt->op == OP_LD2r || nxt->op == OP_LDu2r ||
             nxt->op == OP_LD4r) &&
            cur->push_depth == nxt->push_depth) {
            to8_opcode rep = (nxt->op == OP_LD1r) ? OP_LD1
                            : (nxt->op == OP_LDu1r) ? OP_LDu1
                            : (nxt->op == OP_LD2r) ? OP_LD2
                            : (nxt->op == OP_LDu2r) ? OP_LDu2
                            : OP_LD4;
            char desc[24];

            cur->op = rep;
            slot_desc(desc, sizeof desc, cur->slot_a);
            slot_comment(cur->comment, sizeof cur->comment, rep, desc);
            cur->has_comment = 1;

            to8_unlink(nxt);
            changed = 1;
            cur = cur->next;
            continue;
        }
        cur = nxt;
    }
    return changed;
}

static int to8_is_commutative_op(to8_opcode op)
{
    return op == OP_ADD || op == OP_MUL || op == OP_AND ||
           op == OP_OR || op == OP_XOR;
}

/* ===================================================================
 * v7.25.1: fuse the "ST T ; LD S ; <op> T" spill-reload dance
 * (emitted by to8_spill_and_reload(), from gen_opi()'s commutative
 * branch) into "ST T ; <op> S" - the ST is ALWAYS kept, only the LD
 * is dropped. R0 already holds the correct value right before "ST T"
 * (that's the whole reason the ST exists), so once T = R0 = X, the
 * "LD S" that follows is redundant for the sole purpose of computing
 * "<op> T": R0 can go straight from X to "X <op> S" via a single
 * "<op> S" (valid because <op> is commutative: X <op> S == S <op> X
 * == S <op> T's just-stored value). The ST is kept UNCONDITIONALLY,
 * because this backend cannot tell, from the 3-line shape alone,
 * whether T is:
 *   (a) a genuine to8_temp_alloc()'d scratch slot, dead right after
 *       (in which case the kept ST is a harmless, never-read extra
 *       instruction - one wasted store, no correctness impact), or
 *   (b) a REAL, live local/param slot that a later, unrelated C
 *       statement happens to also reference by the same slot number
 *       (e.g. "i = i + 1;" immediately followed by "... = a[i] * x;"
 *       compiled into consecutive lines by coincidence) - in which
 *       case DROPPING the ST (as the original v7.25.0 pass did)
 *       silently discards the write to that variable. This exact
 *       case broke a __qsort() partition loop in testing (2026-08-16):
 *       "i" stopped advancing because its increment's ST got deleted.
 * Keeping the ST is unconditionally correct in BOTH cases, so no
 * origin-tracking/tagging of "is this really a temp" is needed -
 * simpler AND safer than the alternative (an is_temp_spill flag)
 * considered and discarded in the same session.
 * =================================================================== */
static int to8_peephole_commute(void)
{
    int changed = 0;
    to8_line *cur = g_head;
    while (cur) {
        to8_line *nxt = cur->next;
        to8_line *third = nxt ? nxt->next : NULL;

        if (cur->op == OP_ST &&
            nxt && !nxt->is_target && nxt->op == OP_LD &&
            third && !third->is_target &&
            to8_is_commutative_op(third->op) &&
            third->kind == ARG_SLOT &&
            third->slot_a == cur->slot_a &&
            cur->push_depth == nxt->push_depth &&
            nxt->push_depth == third->push_depth) {
            char desc[24];

            /* only "LD S" (nxt) is redundant - "ST T" (cur) must
             * stay: it may be a real store to a live variable, not
             * just a dead spill temp. See comment block above. */
            third->slot_a = nxt->slot_a;
            slot_desc(desc, sizeof desc, third->slot_a);
            slot_comment(third->comment, sizeof third->comment, third->op, desc);
            third->has_comment = 1;

            to8_unlink(nxt);
            changed = 1;
            cur = third;
            continue;
        }
        cur = nxt;
    }
    return changed;
}

/* ===================================================================
 * v7.26.0: to8_peephole_op2() - fuses "LD slotA ; OP slotB" into a
 * single "OP2 slotA,slotB" (R0 = slotA op slotB), dropping the LD.
 *
 * Rationale: R0 is a single accumulator with no other reader between
 * two consecutive instructions. When a plain "LD slotA" is immediately
 * followed by a single-slot "OP slotB", the value the LD just wrote
 * into R0 serves ONE PURPOSE ONLY - being the left operand of that
 * OP - then is immediately overwritten by the result. That LD is pure
 * waste: a value is copied from memory to R0 only to be read back one
 * instruction later and promptly destroyed. OP2 lets the future real
 * 6809 generator read slotA straight into the register it needs,
 * without this useless detour through "R0 holds a copy of slotA".
 *
 * Safety: only `nxt` (the OP) must be `!is_target`, NOT `cur` (the
 * LD) - if execution jumps straight onto `cur`, the LD runs then
 * falls through to the OP normally, as before the fusion. But if a
 * jump could land on `nxt` (skipping the LD), R0 would hold something
 * else at that point, and fusing would silently substitute "slotA"
 * as if it had been loaded - so `nxt` must NEVER be a jump target.
 * This is exactly the same reasoning as to8_peephole_ld_deref()
 * (v7.24.0) above.
 *
 * DIV/MOD are excluded via to8_op2_variant() - see its comment.
 * =================================================================== */
static int to8_peephole_op2(void)
{
    int changed = 0;
    to8_line *cur = g_head;

    while (cur) {
        to8_line *nxt = cur->next;

        if (cur->op == OP_LD && cur->kind == ARG_SLOT &&
            nxt && !nxt->is_target && nxt->kind == ARG_SLOT &&
            cur->push_depth == nxt->push_depth) {
            to8_opcode op2 = to8_op2_variant(nxt->op);

            if (op2 != OP_NOP) {
                char desc_a[24], desc_b[24];
                int slot_a = cur->slot_a;
                int slot_b = nxt->slot_a;

                /* on modifie `cur` en place (garde son id/position,
                 * donc toute cible de saut existante reste valide) */
                cur->op = op2;
                cur->kind = ARG_SLOT2;
                cur->slot_a = slot_a;
                cur->slot_b = slot_b;

                slot_desc(desc_a, sizeof desc_a, slot_a);
                slot_desc(desc_b, sizeof desc_b, slot_b);
                op2_comment(cur->comment, sizeof cur->comment, op2, desc_a, desc_b);
                cur->has_comment = 1;

                to8_unlink(nxt);
                changed = 1;
                cur = cur->next;
                continue;
            }
        }
        cur = nxt;
    }
    return changed;
}

static to8_opcode to8_invert_jcc(to8_opcode op)
{
    switch (op) {
    case OP_JEQ: return OP_JNE;
    case OP_JNE: return OP_JEQ;
    case OP_JLT: return OP_JGE;
    case OP_JGT: return OP_JLE;
    case OP_JLE: return OP_JGT;
    case OP_JGE: return OP_JLT;
    default: 
        tcc_error("internal error in to8_invert_jcc(%d)", op);
        return op;  /* should not happen */
    }
}

static int to8_peephole_jump_inversion(void)
{
    int changed = 0;
    to8_line *cur = g_head;
    
    while (cur) {
        to8_line *nxt = cur->next;
        
        /* Look for JCC followed by JMP */
        if (cur->op >= OP_JEQ && cur->op <= OP_JGE &&  /* JCC family */
            nxt && nxt->op == OP_JRA) {
            
            to8_line *target = to8_by_id(cur->jmp_target_id);
            to8_line *jmp_target = to8_by_id(nxt->jmp_target_id);
            
            /* Only if the JCC jumps to the instruction right after the JMP */
            if (target == nxt->next) {
                /* Complement the condition */
                to8_opcode inv = to8_invert_jcc(cur->op);
                cur->op = inv;
                cur->jmp_target_id = nxt->jmp_target_id;
                
                /* Remove the JMP */
                to8_unlink(nxt);
                changed = 1;
                
                /* If the original label is now unused, it will be cleaned
                 * up by a later pass (or left as dead code - harmless) */
            }
        }
        
        cur = cur->next;
    }
    
    return changed;
}

/* v8.24.0: jump threading, one step per fixed-point round. A jump whose
 * target is an unconditional JRA is retargeted to the JRA's own target;
 * chains (JCC->JRA->JRA->...) collapse over successive driver rounds.
 * Only JRA is traversable: a JCC's branch depends on R0 at ITS execution
 * point. The no-op guard (new target == current target) is REQUIRED for
 * convergence: on a goto cycle "A: goto B; B: goto A;", one step turns A
 * into a self-loop, after which B->A (A self-looping) would otherwise
 * rewrite B->A every round and spin to the driver's 256-guard on EVERY
 * compile. With the guard, cycles converge in <=2 rounds as harmless
 * self-loops (JRA is side-effect-free, so A->B->A vs A->A is
 * observationally identical). jmp_target_id >= 1 guards: 0 = never
 * backpatched chain, to8_by_id(0) would tcc_error. The threaded-over JRA
 * keeps is_target (may still receive other edges/fall-through) - dead
 * labels possible, harmless per the v7.30.0 precedent. */
static int to8_peephole_thread_jumps(void)
{
    int changed = 0;
    to8_line *cur;

    for (cur = g_head; cur; cur = cur->next) {
        to8_line *t;

        if (cur->kind != ARG_JMP || cur->jmp_target_id < 1)
            continue;
        t = to8_by_id(cur->jmp_target_id);
        if (t == cur)                       /* self-loop: nothing to thread */
            continue;
        if (t->op != OP_JRA || t->kind != ARG_JMP || t->jmp_target_id < 1)
            continue;                       /* target is not a JRA */
        if (t->jmp_target_id == cur->jmp_target_id)
            continue;                       /* no-op rewrite - MANDATORY,
                                               see comment above */

        cur->jmp_target_id = t->jmp_target_id;
        to8_mark_target(t->jmp_target_id);
        changed = 1;
    }
    return changed;
}

/* v8.30.0: to8_peephole_useless_jra() -- a JRA whose target is the
 * IMMEDIATELY NEXT line is a no-op transfer: unlink it. The target line
 * keeps its is_target (other edges + the fall-through now reach it
 * directly). Fires on every compiled ternary tail ("JRA next" after the
 * taken branch). Runs inside the fixed-point loop; idempotent. */
static int to8_peephole_useless_jra(void)
{
    int changed = 0;
    to8_line *cur = g_head;

    while (cur) {
        to8_line *nxt = cur->next;

        if (cur->op == OP_JRA && cur->kind == ARG_JMP &&
            cur->jmp_target_id >= 1 && nxt &&
            cur->jmp_target_id == nxt->id) {
            /* target keeps is_target: fall-through now reaches it,
             * other branches may too -- never remove the mark */
            to8_unlink(cur);
            changed = 1;
        }
        cur = nxt;
    }
    return changed;
}

/* Materialize the pending ADJ-chain candidate: bake the deferred sum
 * into its immediate, and MOVE the line right before `before`
 * (before==NULL: no move, see below).
 *
 * The move is the correctness fix, not decoration: the "+= defer"
 * applied to crossed ARG_SLOT/ARG_SLOT2 lines while the chain is
 * pending assumes the ADJ EXECUTES at the materialization point.
 * Left at its emission position (right after the last CALL of the
 * chain), a materialized ADJ would release the stack too early and
 * double-count `defer` for every slot access in between.
 *
 * Safe by construction: the scan loop breaks on the first
 * is_target/ARG_JMP, so no label or jump exists between candidate
 * and `before` - the move crosses no join point, and since candidate
 * strictly precedes `before`, before->prev != NULL. Fall-through sees
 * the ADJ right before `before`; taken branches never execute it, and
 * every ARG_JMP is itself a break point, so the argument stack is
 * still empty at every label/branch, exactly as in unmerged code.
 *
 * before==NULL (end of list): no move. The candidate is then the last
 * positive ADJ; no slot access follows it in the list, so the "+= defer"
 * already applied to earlier lines stays valid with the ADJ left where
 * it is (it still executes after them).
 */
static void to8_materialize_adj(to8_line *candidate, to8_line *before, int defer)
{
    if (!candidate)
        return;
    if (before) {
        to8_unlink(candidate);
        to8_insert_after(before->prev, candidate);
        /* v8.33.1 re-stamp: src_line is only stamped at emission and is
         * never renewed on line moves, so the relocated ADJ rendered the
         * marker of the call it releases at its NEW position - e.g.
         * "* 237: Proc_8..." printed a second time right before Proc_1's
         * first push. A debug marker must reflect where the instruction
         * EXECUTES, so adopt the flush line's stamp (monotonic markers,
         * no oscillation). Cosmetic only: no instruction text changes.
         * Other peepholes only unlink (delete) lines, never relocate
         * surviving ones, so this is the sole re-stamp site. */
        if (before->src_line)
            candidate->src_line = before->src_line;
    }
    candidate->imm_val = defer;
    imm_comment(candidate->comment, sizeof candidate->comment, OP_ADJ, defer);
}

/* v8.34.0: undo the optimistic "+= defer" that the scan applied to the
 * slot lines crossed INSIDE the push window, now that the relocated ADJ
 * executes BEFORE the window's first push: those lines run with the SP the
 * unmerged code would have (release already done), so they must render
 * with their own push_depth only. The compensated range is
 * [window_start->next, end) - end (the flush line) was never compensated:
 * its own "+= defer" runs after the flush decision, with defer already
 * reset to 0. window_start == end (overflow on the window's first push
 * itself) is an empty range. */
static void to8_uncompensate_window(to8_line *window_start, to8_line *end, int defer)
{
    to8_line *u;

    if (defer == 0 || window_start == end)
        return;
    for (u = window_start->next; u && u != end; u = u->next)
        if (u->kind == ARG_SLOT || u->kind == ARG_SLOT2)
            u->push_depth -= defer;
}

static int to8_peephole_merge_adj(void) {
    int changed = 0, defer = 0;
    to8_line *candidate = NULL;
    to8_line *cur;
    /* v8.34.0: the arg window a pending chain is currently RIDING through
     * (window_start = its first PUSH line), or NULL when none is open. A
     * chain rides through push windows - that is the whole point of
     * merging - but no flush may ever MATERIALIZE it between the window's
     * first push and its CALL: the callee reads its args at fixed offsets
     * from its entry SP (gfunc_prolog), so an ADJ executing there would
     * sweep the freshly pushed args under it. Any forced mid-window flush
     * is redirected right BEFORE the first push (see Guard #1 below). */
    to8_line *window_start = NULL;
    int in_window = 0;

    for (cur = g_head; cur; cur = cur->next) {
        if (cur->is_target || cur->kind == ARG_JMP) {
            if (in_window) {
                /* v8.34.0: label/branch inside a push window (structurally
                 * absent from gfunc_call's straight-line arg build, kept
                 * sound): redirect, same as the Guard #1 case below. */
                to8_materialize_adj(candidate, window_start, defer);
                to8_uncompensate_window(window_start, cur, defer);
            } else {
                to8_materialize_adj(candidate, cur, defer);
            }
            candidate = NULL;
            defer = 0;
            in_window = 0;
            window_start = NULL;
            continue;
        }

        /* v8.34.0 (supersedes the v8.33.0 flush-on-push): a pending chain
         * RIDES through the next call's push window - merging spans call
         * sequences again (v8.8.0/v8.22.0 semantics and perf). The
         * invariant replacing v8.33.0's flush-on-push is stronger AND
         * cheaper: no flush may MATERIALIZE between the window's first
         * push and its CALL. The only flush points that can fire there
         * are Guard #1 on an in-window ARG_SLOT line (ST/LD spills, PUSH
         * of a local arg, LEA - none of which has to be a LEA) and a
         * label/branch; both redirect to the window start. */
        if (candidate && defer != 0 && !in_window &&
            (cur->op == OP_PUSH || cur->op == OP_PUSHi || cur->op == OP_PUSHr)) {
            in_window = 1;
            window_start = cur;
        }

        if (cur->kind == ARG_SLOT || cur->kind == ARG_SLOT2) {
            /* The bound that actually matters isn't on `defer` in isolation -
               it's on the FINAL slot value that out_slot will later reject:
               to8_final_slot(raw_slot, push_depth) = g_frame_size + raw_slot
               + push_depth. main() in dhry_1.c has a large g_frame_size on
               its own (many locals), so a slot whose base offset is already
               close to the +-128 boundary can overflow from adding even a
               small deferred amount - bounding defer alone (e.g. to +-127)
               doesn't catch this, since g_frame_size + raw_slot can already
               eat most of that range before defer is even added.

               In the ORIGINAL, unmerged code this never happened: each ADJ
               fired immediately after its call, so push_depth returned to 0
               before the next slot access. Merging ADJs (v8.8.0) is what
               artificially extends the window during which push_depth stays
               elevated - so if applying `defer` here would push the final
               slot for THIS instruction out of range, the right fix is to
               flush the pending release right now (materialize the ADJ with
               what has safely accumulated so far), so this instruction - and
               everything after it, until the next call - sees push_depth
               reset, exactly as it would have in the unmerged original. */
            int over = 0;
            if (to8_final_slot(cur->slot_a, cur->push_depth + defer) < -128 ||
                to8_final_slot(cur->slot_a, cur->push_depth + defer) > 127)
                over = 1;
            if (cur->kind == ARG_SLOT2 &&
                (to8_final_slot(cur->slot_b, cur->push_depth + defer) < -128 ||
                 to8_final_slot(cur->slot_b, cur->push_depth + defer) > 127))
                over = 1;

            if (over) {
                if (in_window) {
                    /* v8.34.0: never materialize mid-window. The ADJ moves
                     * right before the window's first push - the last
                     * point where releasing the accumulated windows is
                     * still valid (every window it releases belongs to a
                     * call that has fully returned) - and the slot lines
                     * crossed inside the window lose the "+= defer" they
                     * got on the ride, since the release now executes
                     * before them. window_start == cur (overflow on the
                     * first push itself) degenerates to v8.33.0's
                     * placement with an empty undo range. */
                    to8_materialize_adj(candidate, window_start, defer);
                    to8_uncompensate_window(window_start, cur, defer);
                } else {
                    to8_materialize_adj(candidate, cur, defer);
                }
                candidate = NULL;
                defer = 0;
                in_window = 0;
                window_start = NULL;
            }

            cur->push_depth += defer;
        }

        if (cur->op == OP_CALLm || cur->op == OP_CALL || cur->op == OP_CALLr) {
            /* v8.34.0: window over. Placed AFTER the Guard #1 block on
             * purpose: an indirect call through a local funcptr is itself
             * an ARG_SLOT line (e_op_slot(OP_CALL, ...)), and its own
             * overflow must still redirect to the window start - the ADJ
             * must not land between the pushes and HERE either. From the
             * next line on, a flush materializes after the call (args
             * dead) exactly like in unmerged code. */
            in_window = 0;
            window_start = NULL;
        }

        if (cur->op == OP_ADJ && cur->imm_val > 0) {
            /* Guard #2: the ADJ's own encoded immediate ALSO goes through
               out_slot (see ARG_IMM rendering: OP_ADJ uses out_slot, not
               out_int - the 6809's "leas n,s" shares the same signed-byte
               postbyte as ordinary ",s" slot addressing). A long chain of
               merged call-argument releases can overflow this value on
               its own, with NO slot access ever crossed to trigger Guard
               #1 above - exactly the remaining gap that let main() in
               dhry_1.c still fail at offset=172 after Guard #1 alone. */
            if (defer + cur->imm_val > 127 || defer + cur->imm_val < -128) {
                to8_materialize_adj(candidate, cur, defer);
                defer = 0;
                candidate = NULL;
            }
            if (candidate) {
                to8_unlink(candidate);
                changed = 1;
            }
            defer += cur->imm_val;
            candidate = cur;
        }
    }
    
    /* End of list: no move needed (see to8_materialize_adj). */
    to8_materialize_adj(candidate, NULL, defer);
	
    return changed;
}

static int to8_same_float_load(const to8_line *a, const to8_line *b)
{
    if (!a || !b || a->op != b->op || a->kind != b->kind)
        return 0;

    switch (a->kind) {
    case ARG_FIMM:
        return a->f_val == b->f_val;

    case ARG_SLOT:
        return a->slot_a == b->slot_a &&
               a->push_depth == b->push_depth;

    case ARG_SYM:
        return a->sym == b->sym &&
               a->sym_addend == b->sym_addend;

    default:
        return 0;
    }
}

static to8_opcode to8_g_counterpart(to8_opcode f_op)
{
    switch (f_op) {
    case OP_LDFi:  return OP_LDGi;
    case OP_LDF4:  return OP_LDG4;
    case OP_LDF8:  return OP_LDG8;
    case OP_LDF4m: return OP_LDG4m;
    case OP_LDF8m: return OP_LDG8m;
    case OP_LDF4i: return OP_LDG4i;
    case OP_LDF8i: return OP_LDG8i;
    default:       return OP_NOP; /* not an F-load opcode */
    }
}

static int to8_stops_fmov_scan(to8_opcode op)
{
    switch (op) {
    case OP_LDFi_0: case OP_LDGi_0:
    case OP_LDFi: case OP_LDF4: case OP_LDF8: case OP_LDF4m: case OP_LDF8m:
    case OP_LDF4i: case OP_LDF8i:
    case OP_FADD: case OP_FSUB: case OP_FMUL: case OP_FDIV:
    case OP_FSCALEi: case OP_ITOF:
    case OP_CALL: case OP_CALLm: case OP_CALLr:
        return 1;
    default:
        return 0;
    }
}

/*
 * Remove a redundant repeated load into F or G when the same register
 * still contains the identical value and no intervening instruction
 * can alter that register or make the previous value unreachable.
 *
 * This pass deliberately tracks only exact repeated loads. It does not
 * perform general floating-point liveness analysis.
 */
static int to8_peephole_useless_ldf(void)
{
    int changed = 0;
    to8_line *cur;
    to8_line *last_f_load = NULL;
    to8_line *last_g_load = NULL;

    for (cur = g_head; cur; ) {
        to8_line *next = cur->next;

        if (cur->is_target) {
            last_f_load = NULL;
            last_g_load = NULL;
        }

        if (cur->op == OP_LDFi || cur->op == OP_LDF4 ||
            cur->op == OP_LDF8 || cur->op == OP_LDF4m ||
            cur->op == OP_LDF8m || cur->op == OP_LDF4i ||
            cur->op == OP_LDF8i) {
            if (last_f_load && to8_same_float_load(cur, last_f_load)) {
                to8_unlink(cur);
                changed = 1;
                cur = next;
                continue;
            }
            last_f_load = cur;
            cur = next;
            continue;
        }

        if (cur->op == OP_LDGi || cur->op == OP_LDG4 ||
            cur->op == OP_LDG8 || cur->op == OP_LDG4m ||
            cur->op == OP_LDG8m || cur->op == OP_LDG4i ||
            cur->op == OP_LDG8i) {
            if (last_g_load && to8_same_float_load(cur, last_g_load)) {
                to8_unlink(cur);
                changed = 1;
                cur = next;
                continue;
            }
            last_g_load = cur;
            cur = next;
            continue;
        }

        switch (cur->op) {
	case OP_LDFi_0:
        case OP_FADD: case OP_FSUB: case OP_FMUL: case OP_FDIV:
        case OP_ITOF: case OP_FSCALEi:
            last_f_load = NULL;
            break;
        case OP_LDGi_0:
        case OP_FMOV: case OP_ITOG:
            last_g_load = NULL;
            break;
        case OP_CALL: case OP_CALLm: case OP_CALLr:
            last_f_load = NULL;
            last_g_load = NULL;
            break;
        default:
            break;
        }

        cur = next;
    }

    return changed;
}

/*
 * Two consecutive own-slot float stores (STF4 A ; STF4 B) write the
 * SAME F value to two different slots with no instruction in between
 * that could change F. The second store is replaced by a plain word
 * copy (MOV B,A) instead of re-running the float store - on the real
 * 6809 target, STF4 performs a register-to-IEEE conversion (see the
 * ARCHITECTURE NOTE above OP_LDF4/OP_STF4); paying that conversion
 * cost twice for an identical value is wasteful. A raw 4-byte copy of
 * already-converted bytes is unconditionally cheaper and correct.
 *
 * !nxt->is_target is required: if something jumps directly to the
 * second store, F may hold an unrelated value at that entry point,
 * and mutating it into "copy from slot A" would silently substitute
 * the wrong value - same precedent as to8_peephole_mov()/
 * to8_peephole_ld_deref().
 */
static int to8_peephole_float_store_dup(void)
{
    int changed = 0;
    to8_line *cur = g_head;

    while (cur) {
        to8_line *cur_next = cur->next;

        if (cur->op == OP_STF4 && cur->kind == ARG_SLOT) {
            to8_line *scan;

            for (scan = cur->next; scan; scan = scan->next) {
                if (scan->is_target)
                    break;

                if (scan->op == OP_STF4 && scan->kind == ARG_SLOT &&
                    scan->push_depth == cur->push_depth) {
                    if (scan->slot_a != cur->slot_a) {
                        char dst_desc[24], src_desc[24];
                        scan->op = OP_MOV;
                        scan->kind = ARG_SLOT2;
                        scan->slot_b = cur->slot_a;
                        slot_desc(dst_desc, sizeof dst_desc, scan->slot_a);
                        slot_desc(src_desc, sizeof src_desc, scan->slot_b);
                        snprintf(scan->comment, sizeof scan->comment, "%s = %s", dst_desc, src_desc);
                        scan->has_comment = 1;
                        changed = 1;
                    }
                    break;
                }

                if (to8_stops_fmov_scan(scan->op))
                    break;
            }
        }

        if (cur->op == OP_STF8 && cur->kind == ARG_SLOT) {
            to8_line *scan;

            for (scan = cur->next; scan; scan = scan->next) {
                if (scan->is_target)
                    break;

                if (scan->op == OP_STF8 && scan->kind == ARG_SLOT &&
                    scan->push_depth == cur->push_depth) {
                    if (scan->slot_a != cur->slot_a) {
                        to8_line *second = tcc_mallocz(sizeof(to8_line));
                        char dst_desc[24], src_desc[24];
                        int dst = scan->slot_a, src = cur->slot_a;

                        scan->op = OP_MOV;
                        scan->kind = ARG_SLOT2;
                        scan->slot_b = src;
                        slot_desc(dst_desc, sizeof dst_desc, dst);
                        slot_desc(src_desc, sizeof src_desc, src);
                        snprintf(scan->comment, sizeof scan->comment, "%s = %s", dst_desc, src_desc);
                        scan->has_comment = 1;

                        second->op = OP_MOV;
                        second->kind = ARG_SLOT2;
                        second->slot_a = dst + 4;
                        second->slot_b = src + 4;
                        second->push_depth = scan->push_depth;
                        slot_desc(dst_desc, sizeof dst_desc, second->slot_a);
                        slot_desc(src_desc, sizeof src_desc, second->slot_b);
                        snprintf(second->comment, sizeof second->comment, "%s = %s", dst_desc, src_desc);
                        second->has_comment = 1;
                        to8_insert_after(scan, second);

                        changed = 1;
                    }
                    break;
                }

                if (to8_stops_fmov_scan(scan->op))
                    break;
            }
        }

        cur = cur_next;
    }
    return changed;
}

/*
 * "LDF* X ; LDG* X" (identical address/value, F loaded first) becomes
 * "LDF* X ; FMOV" - the second memory load is replaced by a register-
 * to-register copy. Adjacency (nxt == cur->next) means there is
 * nothing "in between" to invalidate F by construction - the only
 * remaining hazard is a jump landing directly on the second load,
 * hence !nxt->is_target.
 */
static int to8_peephole_fmov(void)
{
    int changed = 0;
    to8_line *cur = g_head;

    while (cur) {
        to8_line *cur_next = cur->next;
        to8_opcode g_equiv = to8_g_counterpart(cur->op);

        if (g_equiv != OP_NOP) {
            to8_line *scan;

            for (scan = cur->next; scan; scan = scan->next) {
                if (scan->is_target)
                    break;

                if (scan->op == g_equiv && scan->kind == cur->kind) {
                    int same_operand = 0;

                    switch (cur->kind) {
                    case ARG_SLOT:
                        same_operand = (cur->slot_a == scan->slot_a &&
                                         cur->push_depth == scan->push_depth);
                        break;
                    case ARG_SYM:
                        same_operand = (cur->sym == scan->sym &&
                                         cur->sym_addend == scan->sym_addend);
                        break;
                    case ARG_FIMM:
                        same_operand = (cur->f_val == scan->f_val);
                        break;
                    default:
                        break;
                    }

                    if (same_operand) {
                        scan->op = OP_FMOV;
                        scan->kind = ARG_NONE;
                        snprintf(scan->comment, sizeof scan->comment, "G = F");
                        scan->has_comment = 1;
                        changed = 1;
                    }
                    break;
                }

                if (to8_stops_fmov_scan(scan->op))
                    break;
            }
        }

        cur = cur_next;
    }
    return changed;
}

/* v8.23.0: rewrite 2-word-immediate constant loads into the dedicated
 * operand-less opcodes LDi_0/LDi_1/LDi_m1 (int) and LDFi_0/LDFi_1/
 * LDGi_0/LDGi_1 (float). Pure encoding-size optimization - identical
 * semantics, so in-place mutation keeps id/is_target valid for any
 * label or jump landing on the line.
 *
 * Float match rules (IEEE-exact):
 *  - match on the NARROWED value (float)f_val, because out_float()
 *    renders exactly that - the instruction's semantics ARE the
 *    narrowed value, so rewriting from it is conservative by
 *    construction;
 *  - 0.0 requires !signbit: -0.0 == 0.0 is true in IEEE but the bit
 *    patterns differ (1/x distinguishes them) and LDFi_0 encodes +0.0.
 *
 * ARG_SYM LDi never matches (it carries an ADDRESS, not a value).
 * Writes R0/F/G respectively - see the whitelist audit in the
 * changelog for the three existing passes that needed updating. */
static int to8_peephole_cst(void)
{
    int changed = 0;
    to8_line *cur;

    for (cur = g_head; cur; cur = cur->next) {
        to8_opcode rep;
        const char *c;

        if (cur->op == OP_LDi && cur->kind == ARG_IMM) {
            switch (cur->imm_val) {
            case 0:  rep = OP_LDi_0;  break;
            case 1:  rep = OP_LDi_1;  break;
            case -1: rep = OP_LDi_m1; break;
            default: continue;
            }
        } else if ((cur->op == OP_LDFi || cur->op == OP_LDGi) &&
                   cur->kind == ARG_FIMM) {
            float fv = (float)cur->f_val;  /* the value the instruction renders */
            if (fv == 0.0f)
                rep = (cur->op == OP_LDGi) ? OP_LDGi_0 : OP_LDFi_0;
            else
                continue;
        } else {
            continue;
        }

        cur->op = rep;
        cur->kind = ARG_NONE;
        c = bare_comment(rep);
        if (c) { snprintf(cur->comment, sizeof cur->comment, "%s", c); cur->has_comment = 1; }
        changed = 1;
    }
    return changed;
}

static void to8_debug_dump_list(const char *tag)
{
    to8_line *ln;
    fprintf(stderr, "--- %s ---\n", tag);
    for (ln = g_head; ln; ln = ln->next)
        fprintf(stderr, "  id=%d op=%s slot_a=%d kind=%d target=%d\n",
                ln->id, to8_opcode_name(ln->op), ln->slot_a, ln->kind, ln->is_target);
}

static void to8_peephole_run(void)
{
    int changed;
    int guard = 0;

    if (tcc_state->optimize == 0)
        return;

    do {
        changed = 0;
        changed |= to8_peephole_ext();
        changed |= to8_peephole_mov();
        changed |= to8_peephole_useless_ld();
	changed |= to8_peephole_useless_const();   /* NEW v8.26.0 */
        changed |= to8_peephole_useless_ldf(); /* NEW v8.0.1 */
	changed |= to8_peephole_cst(); /* V8.24.0 */
        changed |= to8_peephole_fmov(); /* v8.4.0 */
        changed |= to8_peephole_float_store_dup(); /* NEW v8.0.2 */
        changed |= to8_peephole_dead_r0_load();   /* NEW v7.29.0 */
        changed |= to8_peephole_ld_deref();
        changed |= to8_peephole_commute();
        changed |= to8_peephole_op2();      /* NEW v7.26.0 */
        changed |= to8_peephole_jump_inversion();
	changed |= to8_peephole_thread_jumps();
	changed |= to8_peephole_useless_jra();   /* NEW v8.30.0 */
    } while (changed && ++guard < 256);
    // only once
    changed |= to8_peephole_merge_adj();
}

/* ===================================================================
 * Function prolog / epilog
 * =================================================================== */

static to8_line *to8_func_adj_line;
static int to8_func_no;

static int to8_final_slot(int raw_slot, int push_depth)
{
    return g_frame_size + raw_slot + push_depth;
}

static void to8_print_local_label(int id) {
    char text[256];
    snprintf(text, sizeof text, "_%d_%x", to8_func_no, id);
    out_str(text);
}

static void out_slot(int slot) {
        
    if(slot<-128 || slot>127)  {
        tcc_error("Function %s has too many slots (ofset=%d)", to8_func_name, slot);
    }
        
    out_int(slot);
}    

static void out_eol_comment() {
    if (g_col < TO8_COMMENT_COL) out_pad_to(TO8_COMMENT_COL);
    else out_char(' ');
    out_char(';');
    out_char(' ');
}

static void to8_render_line(to8_line *ln)
{
    if (tcc_state && tcc_state->do_debug && ln->src_line
        && ln->src_line != g_last_printed_line) {
        char text[512], marker[600];
        g_last_printed_line = ln->src_line;
        if (to8_read_source_line(file->filename, ln->src_line, text, sizeof text) && text[0])
            snprintf(marker, sizeof marker, "* %d: %s", ln->src_line, text);
        else
            snprintf(marker, sizeof marker, "* %d", ln->src_line);
        g_col = 0;
        out_str(marker);
        out_char('\n');
    }
    
    if (ln->is_target) {
        g_col = 0;
        to8_print_local_label(ln->id);
        out_tab(); out_str("set"); out_tab(); out_char('*');
        out_char('\n');
    }

    /* --- raw inline-asm passthrough: bypass ALL normal rendering --- */
    if (ln->is_raw_text) {
        g_col = 0;
        out_str(ln->rawtext);
        out_char('\n');
        return;
    }

    g_col = 0;
    out_tab();
    out_str(to8_opcode_name(ln->op));
    switch (ln->kind) {
    case ARG_NONE:
        break;
    case ARG_SLOT:
        out_tab();
        out_slot(to8_final_slot(ln->slot_a, ln->push_depth));
        break;
    case ARG_SLOT2:
        out_tab();
        out_slot(to8_final_slot(ln->slot_a, ln->push_depth));
        out_char(',');
        out_slot(to8_final_slot(ln->slot_b, ln->push_depth));
        break;
    case ARG_IMM:
        out_tab();
        if(ln->op==OP_ADJ) {
           out_slot(ln->imm_val);
        } else if(ln->op==OP_FSCALEi) {
            out_int(ln->imm_val);
        } else {
            out_int16(ln->imm_val>>16);
            out_char(',');
            out_int16((short)ln->imm_val);
        }
        break;
    case ARG_FIMM:
        out_tab();
        /* v8.0.0: ARG_FIMM is exclusively a 32-bit float immediate now -
         * OP_LDFi and OP_LDGi both target it (F or G). out_double() is
         * no longer reachable from here. */
        out_float(ln->f_val);
        break;
    case ARG_SYM:
        out_tab();
        if (ln->sym) {
            /* v8.21.1: was get_tok_str(ln->sym->v, NULL) here, re-reading
             * through the raw `sym` pointer at render time - long after
             * creation, and possibly after the Sym's memory was freed and
             * reused by a later symbol (see sym_name's comment on the
             * struct). Use the name snapshotted at creation time instead,
             * exactly like the comment already (correctly) does. */
            const char *name = ln->sym_name;		
            out_str("0,_");
            {char  *s=name; while(*s) {out_char(*s=='.' ? '_' : *s);++s;}}
	    if (ln->sym_addend) {        /* l'offset fait partie de l'adresse:
                                            sans lui, global[const] accede a la base */
                out_char('+');
                out_int(ln->sym_addend);
            }
        } else {
            /* v8.35.1 CORRECTNESS FIX: a pure-constant address (VT_CONST|
             * VT_LVAL with no Sym - direct deref of a literal pointer,
             * e.g. *(unsigned char*)0x606C) rendered as a SINGLE word.
             * c6809 macro parameters are 0-based (\0 = first argument)
             * and every address-carrying macro body reads its operand
             * from \1, so the "0," prefix doubles as the dummy first
             * argument shifting the address into slot 1 - v8.16.0's
             * "ALWAYS 0,_name for ARG_SYM" invariant only ever covered
             * the Sym branch, and this one fell through to a bare
             * out_int. One argument = \1 expands empty: "LDu1m 24684"
             * became "fdb opLDu1m," and c6809 died with "(1701) Missing
             * Operand". Render "0,<value>" exactly like the symbol
             * branch, the value formatted as a 16-bit word (out_int16)
             * like ARG_IMM's low word. */
            out_str("0,");
            out_int16(ln->sym_addend);
        }
        break;
    case ARG_JMP:
        out_tab();
        to8_print_local_label(to8_by_id(ln->jmp_target_id)->id);
        break;
    }

    out_eol_comment();
    if (ln->kind == ARG_JMP) {
        out_str(ln->jump_prefix);
        out_char(' ');
        to8_print_local_label(to8_by_id(ln->jmp_target_id)->id);
    } else if (ln->has_comment) {
        out_str(ln->comment);
    }
    out_char('\n');
}

static void to8_render_function(void)
{
    to8_line *ln;
    ind = to8_func_start_ind;
    g_col = 0;

    out_char('_'); out_str(to8_func_name);
    out_tab();
    out_str("set");
    out_tab();
    out_char('*');
    out_eol_comment();
    out_int(g_count_after);
    out_str(" instr");
    if (g_count_after != g_count_before) {
        out_str(" (");
        out_int(g_count_before);
        out_str(" before -O)");
    }
    out_char('\n');

    for (ln = g_head; ln; ln = ln->next)
        to8_render_line(ln);
}

static void to8_free_list(void)
{
    int i;
    for (i = 0; i < g_next_id; i++)
        tcc_free(g_by_id[i]);
    tcc_free(g_by_id);
    g_by_id = NULL;
    g_by_id_cap = 0;
}

void gfunc_prolog(Sym *func_sym)
{
    CType *func_type = &func_sym->type;
    Sym *sym;
    int addr, size, align;

    loc = 0;
    to8_list_reset();
    to8_temp_pool_reset();
    to8_slot_cache_reset(&g_slot_cache);
    cur_push_depth = 0;
    g_in_function = 1;

    if (!g_banner_done) {
        to8_print_banner();
        g_banner_done = 1;
    }

    if (g_last_end_ind >= 0 && ind > g_last_end_ind) {
        int save = ind;
        ind = g_last_end_ind;
        g_col = 0;
        while (ind < save)
            out_char('.');
        ind = save;
    }

    to8_func_start_ind = ind;

    snprintf(to8_func_name, sizeof to8_func_name, "%s", funcname ? funcname : "?");
    ++to8_func_no;

    to8_func_adj_line = to8_append(OP_ADJ);
    to8_func_adj_line->kind = ARG_IMM;

    addr = PTR_SIZE;

    if ((func_vt.t & VT_BTYPE) == VT_STRUCT) {
        func_vc = addr;
        addr += PTR_SIZE;
    }

    sym = func_type->ref;
    while ((sym = sym->next) != NULL) {
        size = type_size(&sym->type, &align);
        size = (size + TO8_STACK_ALIGN - 1) & ~(TO8_STACK_ALIGN - 1);
        sym_push(sym->v & ~SYM_FIELD, &sym->type, VT_LOCAL | VT_LVAL, addr);  /* use FIRST */
        addr += size;                                                        /* THEN increment */
    }

#ifdef CONFIG_TCC_BCHECK
    if (tcc_state->do_bounds_check)
        gen_bounds_prolog();
#endif
}

void gfunc_epilog(void)
{
    int frame_size;

#ifdef CONFIG_TCC_BCHECK
    if (tcc_state->do_bounds_check)
        gen_bounds_epilog();
#endif

    frame_size = -loc;
    g_frame_size = frame_size;

    if (frame_size == 0) {
        to8_unlink(to8_func_adj_line);
        if (g_head)
            to8_func_adj_line->redirect = g_head;
    } else {
        to8_func_adj_line->imm_val = -frame_size;
        imm_comment(to8_func_adj_line->comment, sizeof to8_func_adj_line->comment, OP_ADJ, -frame_size);
        to8_func_adj_line->has_comment = 1;
    }

    to8_adjust(frame_size);

    e_op(OP_RET);

    g_count_before = to8_count_lines();
    to8_peephole_run();
    g_count_after = to8_count_lines();

    g_last_printed_line = -1;
    to8_render_function();
    g_last_end_ind = ind;
    to8_free_list();
    g_in_function = 0;
}

/* ===================================================================
 * Jump generation
 * =================================================================== */

static int to8_emit_jmp(to8_opcode op)
{
    to8_line *ln = to8_append(op);
    ln->kind = ARG_JMP;
    ln->jump_prefix = to8_jump_prefix(op);
    ln->jmp_chain = NULL;
    ln->jmp_target_id = 0;
    return ln->id;
}

ST_FUNC int gjmp(int t)
{
    int off = to8_emit_jmp(OP_JRA);
    return gjmp_append(off, t);
}

ST_FUNC void gjmp_addr(int a)
{
    to8_line *ln;
    int target = a - to8_func_start_ind;
    ln = to8_append(OP_JRA);
    ln->kind = ARG_JMP;
    ln->jump_prefix = "goto";
    ln->jmp_target_id = target;
    to8_mark_target(target);
}

ST_FUNC int gjmp_cond(int op, int t)
{
    to8_opcode jcond = to8_get_jcond(op);
    int off = to8_emit_jmp(jcond);
    return gjmp_append(off, t);
}

/* ===================================================================
 * VLA support - REMOVED (C11 optional feature, v7.17.0)
 * =================================================================== */

ST_FUNC void gen_vla_alloc(CType *type, int align)
{
    (void)type;
    (void)align;
    tcc_error("TO8: variable-length arrays (VLA) are not supported by this backend "
              "(C11 optional feature; define __STDC_NO_VLA__ to indicate this).");
}

ST_FUNC void gen_vla_sp_save(int addr) { e_op_slot(OP_ST, addr); }
ST_FUNC void gen_vla_sp_restore(int addr) { e_op_slot(OP_LD, addr); }

/*
 * v8.20.0 (proposed) - upgrade from "detect and warn" to "detect and
 * correct when safe, warn only when not". Builds directly on the
 * v8.19.x type-lookup fixes verified working this session (name-based
 * global_stack lookup, VT_ARRAY-aware pointer/array disambiguation).
 *
 * Decision table:
 *   - byte-only type (VT_BYTE/VT_BOOL, scalar or array) -> untouched,
 *     no warning (already correct - bytes have no order to fix).
 *   - real pointer (VT_PTR, not VT_ARRAY) -> untouched, WARN (blocking
 *     concern: reversing placeholder/zero bytes does not fix the
 *     underlying missing-relocation problem - the value itself is
 *     absent, not merely misordered).
 *   - any other recognized scalar/array element (VT_SHORT/VT_INT/
 *     VT_FLOAT/VT_LLONG/VT_DOUBLE) -> byte order WITHIN each element
 *     is reversed at print time (sec->data itself is never mutated -
 *     only the FCB print order changes), element ORDER is preserved.
 *     Informational (non-blocking) warning: this fixes byte ORDER
 *     only, NOT the separate documented EXTRAMON float-format
 *     conversion, which remains a distinct future task.
 *   - unrecognized type, or size not a clean multiple of the element
 *     width (e.g. an unexpected struct slipping through) -> untouched,
 *     WARN (defensive fallback - never guess).
 */

static int to8_elem_byte_size(CType *elem)
{
    int bt = elem->t & VT_BTYPE;
    switch (bt) {
    case VT_BYTE: case VT_BOOL:    return 1;
    case VT_SHORT:                 return 2;
    case VT_INT:  case VT_FLOAT:   return 4;
    case VT_LLONG: case VT_DOUBLE: return 8;
    case VT_PTR:                   return PTR_SIZE;
    default:                       return 0; /* unrecognized - caller must not swap */
    }
}

static CType *to8_innermost_elem_type(CType *t)
{
    for (;;) {
        int bt = t->t & VT_BTYPE;
        if (bt != VT_PTR || !(t->t & VT_ARRAY))
            return t;
        t = &t->ref->type;
    }
}

static int to8_type_is_real_pointer(CType *t)
{
    return (t->t & VT_BTYPE) == VT_PTR && !(t->t & VT_ARRAY);
}

static Sym *to8_find_global_sym_by_name(const char *elf_name)
{
    Sym *s;
    const char *bare = elf_name;
    if (*bare == '_')
        bare++;
    for (s = global_stack; s; s = s->prev) {
        if ((s->type.t & VT_BTYPE) == VT_FUNC)
            continue;
        if (!s->v || s->v >= SYM_FIRST_ANOM)
            continue;
        if (!strcmp(get_tok_str(s->v, NULL), bare))
            return s;
    }
    return NULL;
}

/* Returns 1 if reversing every esz-byte group in [off, off+n) would
 * change at least one byte compared to the original section data,
 * 0 if the correction is a complete no-op for this symbol (every
 * group already reads the same forwards and backwards). */
static int to8_byte_swap_changes_anything(Section *sec, unsigned long off,
                                           unsigned long n, int esz)
{
    unsigned long g, i;
    if (esz <= 1)
        return 0; /* nothing to swap in the first place */
    for (g = 0; g < n; g += esz) {
        for (i = 0; i < esz / 2; i++) {
            unsigned char lo = sec->data[off + g + i];
            unsigned char hi = sec->data[off + g + (esz - 1 - i)];
            if (lo != hi)
                return 1;
        }
    }
    return 0;
}

/*
 * Emits n bytes as FCB directives, 8 per line, matching the existing
 * wrapping convention exactly. elem_size == 0 or 1 means "plain,
 * natural order" (bytes, unknown type, or bss zero-fill); elem_size
 * > 1 means "reverse the byte order within each elem_size-byte group,
 * but keep group (element) order unchanged" - the actual correction.
 *
 * v8.35.0: pointer initializers carry a R_DATA_PTR relocation (greloc
 * from tccgen's init_putv, PTR_SIZE==4 path: 4 raw addend bytes in the
 * section + an Elf32_Rel entry in sec->reloc). The old dump wrote those
 * raw addend bytes - all zeros - so EVERY pointer initializer landed in
 * the listing as "FCB 0,0,0,0" (ELIZA's responses/keywords/SWAPS tables:
 * printf then dereferenced address 0 and printed the BASIC ROM banner
 * "BASIC 512 MICROSOFT 1.0" straight from $0000). A numeric patch is
 * impossible here - final addresses belong to c6809's layout, not this
 * byte stream - so each relocated 32-bit word is emitted SYMBOLICALLY:
 * "FCB 0,0" (the high half; 16-bit VM address space) followed by
 * "FDB _sym[+addend]", resolved at assembly time exactly like every
 * code label. FDB is big-endian, matching the VM's 32-bit big-endian
 * words; the elem_size byte-order correction must not touch this group.
 */
static void to8_emit_fcb_bytes(Section *sec, unsigned long off,
                                unsigned long n, int elem_size, int is_bss,
                                Section *sr, unsigned long nreloc,
                                Section *symtab)
{
    unsigned long k;
    unsigned long r = 0; /* reloc cursor; entries are offset-sorted */

    for (k = 0; k < n; ) {
        if (sr != NULL && (k % 4) == 0) {
            ElfW_Rel *rel = NULL;
            while (r < nreloc
                   && ((ElfW_Rel *)sr->data + r)->r_offset < off + k)
                r++;
            if (r < nreloc) {
                rel = (ElfW_Rel *)sr->data + r;
                if (rel->r_offset != off + k)
                    rel = NULL;
            }
            if (rel != NULL) {
                int symi = ELF32_R_SYM(rel->r_info);
                ElfSym *esym = (ElfSym *)symtab->data + symi;
                const char *rname =
                    (const char *)symtab->link->data + esym->st_name;
                int addend = (int)((unsigned)sec->data[off + k]
                                 | ((unsigned)sec->data[off + k + 1] << 8)
                                 | ((unsigned)sec->data[off + k + 2] << 16)
                                 | ((unsigned)sec->data[off + k + 3] << 24));
                if (k) out_char('\n');
                out_tab(); out_str("FCB"); out_tab(); out_str("0,0");
                out_char('\n');
                out_tab(); out_str("FDB"); out_tab();
                out_char('_');
                { const char *s = rname;
                  while (*s) { out_char(*s == '.' ? '_' : *s); ++s; } }
                if (addend != 0) {
                    if (addend < 0) { out_char('-'); out_int(-addend); }
                    else { out_char('+'); out_int(addend); }
                }
                out_char('\n');
                k += 4;
                r++;
                continue;
            }
        }
        {
            unsigned long idx;
            if (elem_size > 1) {
                unsigned long group = k / elem_size;
                unsigned long pos_in_group = k % elem_size;
                idx = group * elem_size + (elem_size - 1 - pos_in_group);
            } else {
                idx = k;
            }
            if ((k % 4) == 0) {
                if (k) out_char('\n');
                out_tab(); out_str("FCB"); out_tab();
            } else {
                out_char(',');
            }
            out_int(is_bss ? 0 : sec->data[off + idx]);
            k++;
        }
    }
    out_char('\n');
}

/* ===================================================================
 * v7.18.0/7.20.0: dump rodata/data section contents as readable FCB
 * byte directives into the SAME pseudo-asm text stream that already
 * carries the code.
 * =================================================================== */

ST_FUNC void to8_flush_pending_data(TCCState *s1)
{
    int save_nocode_wanted = nocode_wanted;
    Section *symtab = symtab_section; /* bare - macro already resolves to tcc_state->symtab_section */
    int nb_syms, i;

    nocode_wanted = 0;
    cur_text_section = text_section; /* bare, same reasoning */
    ind = cur_text_section->data_offset;

    if (!symtab || !symtab->data) {
        nocode_wanted = save_nocode_wanted;
        return;
    }

    nb_syms = symtab->data_offset / sizeof(ElfSym);

    for (i = 1; i < s1->nb_sections; i++) {
        Section *sec = s1->sections[i];
        int j;
        int is_bss;
        Section *sr;          /* v8.35.0: the section's reloc entries */
        unsigned long nreloc;

        if (!sec)
            continue;
        if (!(sec->sh_flags & SHF_ALLOC)) /* debug/symtab/etc: not runtime data */
            continue;
        if (sec == cur_text_section) /* code: already rendered as pseudo-asm */
            continue;
        if (sec->data_offset == 0)
            continue;

        /* v8.14.0: .bss (SHT_NOBITS) carries no backing bytes in the
           object file by construction - sec->data can legitimately be
           NULL here even though data_offset is > 0 (the section's
           logical size). The OLD code required sec->data to be non-NULL
           unconditionally, which silently skipped every symbol living in
           .bss - uninitialized globals like Int1Loc in dhry2.c never
           appeared anywhere in the generated asm: no label, no reserved
           space, nothing. Fixed by walking bss symbols too (below) and
           emitting explicit zero bytes for them instead of reading
           sec->data, which we now correctly avoid dereferencing for bss. */
        is_bss = (sec->sh_type == SHT_NOBITS);
        if (!is_bss && !sec->data)
            continue;

        /* v8.35.0: the section's queued data relocations (pointer
           initializers, R_DATA_PTR) - applied symbolically by
           to8_emit_fcb_bytes below. bss carries no initializers. */
        nreloc = 0;
        sr = NULL;
        if (!is_bss && sec->reloc && sec->reloc->data)
            nreloc = sec->reloc->data_offset / sizeof(ElfW_Rel);
        sr = sec->reloc;

        for (j = 1; j < nb_syms; j++) {
            ElfSym *sym = (ElfSym *)symtab->data + j;
            const char *name;
            unsigned long off, n, k;
                    int elem_size = 0; /* 0 = no correction applied, natural order */

            if (sym->st_shndx != sec->sh_num)
                continue;
            if (!sym->st_name)
                continue;

            name = (const char *)symtab->link->data + sym->st_name;
            off = sym->st_value;
            n = sym->st_size ? sym->st_size : 1;
               
            if (!is_bss) {
                Sym *gsym = to8_find_global_sym_by_name(name);

                if (!gsym) {
                    if(name[0]!='L' || name[1]!='.') {
                        tcc_warning("TO8: '%s': unknown type, byte order not checked", name);
                    }
                } else {
                    CType *elem = to8_innermost_elem_type(&gsym->type);
                    int bt = elem->t & VT_BTYPE;
                    int all_bytes = (bt == VT_BYTE || bt == VT_BOOL);
                    
                    if (!all_bytes) {
                        int esz = to8_elem_byte_size(elem);
                        if (esz > 1 && (n % esz) == 0) {
                            elem_size = esz;
			    if (to8_byte_swap_changes_anything(sec, off, n, esz)) {
                                tcc_warning("TO8: '%s': byte order auto-corrected", name);
			    }
                        } else {
                            tcc_warning("TO8: '%s': unknown size, byte order not checked", name);
                        }
                    }
                }
            }
                   
            if (!g_banner_done) { to8_print_banner(); g_banner_done = 1; }

            g_col = 0;
            out_char('_'); //out_str(name);
            {char  *s=name;while(*s) {out_char(*s=='.' ? '_' : *s);++s;}}
            out_tab();
            out_str("set"); out_tab(); out_str("*"); out_eol_comment();
            out_int((int)n);
            /* v8.14.0: distinguish bss in the comment - same FCB rendering
               below either way, but the source is explicit zeros, not
               real initialized bytes. */
            out_str(is_bss ? " bytes (bss, zero-filled)" : " bytes (data)");
                        out_char('\n');

            to8_emit_fcb_bytes(sec, off, n, elem_size, is_bss,
                               sr, nreloc, symtab);
        }
    }

    if (!g_banner_done) { to8_print_banner(); g_banner_done = 1; }
    g_col = 0;
    out_str("* --- end of asm ---\n");

    cur_text_section->data_offset = ind;
    nocode_wanted = save_nocode_wanted;
}

/* ===================================================================
 * Misc backend helpers required by tccgen/tccelf
 * =================================================================== */

ST_FUNC int gjmp_append(int n, int t)
{
    if (n) {
        to8_line *ln = to8_by_id(n);
        while (ln->jmp_chain) ln = ln->jmp_chain;
        ln->jmp_chain = t ? to8_by_id(t) : NULL;
        return n;
    }
    return t;
}

ST_FUNC void gen_fill_nops(int bytes)
{
    while (bytes-- > 0)
        e_op(OP_NOP);
}

ST_FUNC void ggoto(void)
{
    gfunc_call(1);
}

#endif /* TARGET_DEFS_ONLY */
