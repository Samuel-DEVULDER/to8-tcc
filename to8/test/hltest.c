/* hltest.c - unit test battery for the BM16 hline() rewrite
 *
 * Validates hline()-family primitives on the toje emulator, byte-exact
 * through VRAM read-back, using the exact $4000 window / $E7C3 bank-bit
 * conventions of to8/test/to8-mstripe.c's xplot()/vline():
 *
 *   addr(x,y) = $4000 + 40*y + (x>>2)   (window $4000-$5FFF)
 *   a byte-PAIR at offset o covers pixels 4*o .. 4*o+3 - one byte per
 *   RAM bank, selected by PRC $E7C3 bit0 = ((px>>1)&1) ^ 1, and each
 *   byte holds 2 pixels as nibbles: even px = HIGH nibble, odd = LOW.
 *   hline XORs color 15 = complement of the nibble(s) it covers.
 *
 * Two implementations are tested:
 *   hC - the pure-C hline() (the code that goes into to8-mstripe.c)
 *   hA - the native-asm translation of the same algorithm (the corrected
 *        version of the old broken hline, before being parked in
 *        to8-mstripe.c's #if 0 block)
 *
 * Program protocol (clock-driven, no text after esc(BM16); the Code
 * Mode host polls VRAM over both PRC-bit0 views and diffs byte-exact
 * against the phase models; each window is ~4 s of emulated time):
 *
 *   S1 fill+batC -> model C     S2 batC -> pristine (XOR^2)
 *   S3 batC -> model C          S4 fill+batA -> model A
 *   S5 batA -> pristine         S6 batA -> model A
 *   S7 fill+batC -> model C     S8 batC -> pristine
 *   S9 batC -> model C  (final state: program idles here)
 */

#ifndef __TO8__
#include <unistd.h>
#include <time.h>
#endif

#ifndef NULL
#define NULL ((void*)0)
#endif

extern void exit(int);

#define native(asm6809) asm("\tVM_OFF\n\t" asm6809 "\n\tVM_ON")

void PUTC(int c) {
#ifdef __TO8__
        native("ldb     7,s\n\t"
               "jsr     $E803");
#else
        char b = c;
        write(1,&b,1);
#endif
}

int GETC(void) {
#ifdef __TO8__
        int r=0;
        native("jsr     $E806\n\t"
               "clra\n\t"
               "std     2,s\n\t"
               "clrb\n\t"
               "std     ,s");
        return r;
#else
        char b = 0;
        read(0,&b,1);
        return b;
#endif
}

void esc(int code) {
        PUTC(0x1b);
        PUTC(code);
}

#ifdef __TO8__
extern unsigned readMillis(void);
asm("_readMillis set * ; \n"
    "   LDCLK           ; \n"
    "   MULi    0,100   ; \n"
    "   RET                     ; ");

/* waitms: busy-wait on the 6809 clock */
unsigned waitms(unsigned d) {
        unsigned t0 = readMillis();
        while ((unsigned)(readMillis() - t0) < d);
        return d;
}

/* -- BM16 primitives under test ------------------------------------------
 * XOR-15 run, clipped to x in [0,160) (both ends, incl. negative x) and
 * y in [0,200). Per 4-px group: byte pair (bank 1 covers px+0/+1, bank
 * 0 px+2/+3), nibbles F0/0F. */
unsigned char *
        vram = (unsigned char*)0x4000;
volatile unsigned char *
        prc  = (volatile unsigned char*)0xE7C3;
unsigned char *
        scr  = (unsigned char*)0x7800;   /* free RAM, above C stack */
int     trace;                              /* battery trace index */

/* Minimal-form: masking + LUTs, virtually no shifts. Per group of 4
 * pixels: p = x&3 (a mask), n = covered pixels (min(end-x, 4-p)), and
 * i = 5*p+n (a MULi, not a shift) indexes two 20-byte LUTs giving the
 * XOR mask of each bank's byte directly (0 = bank untouched). lutA
 * covers the PRC-bit0=1 bank (pixels p0+0/+1, nibbles F0/0F), lutB the
 * bit0=0 bank (pixels p0+2/+3). The ONLY shift is the hoisted x>>2
 * for the VRAM group index, incremented once per group afterwards. */
static const unsigned char
        lutA[20] = { 0,0xF0,0xFF,0xFF,0xFF,  0,0x0F,0x0F,0x0F,0,
                     0,0,0,0,0,  0,0,0,0,0 },
        lutB[20] = { 0,0,0,0xF0,0xFF,  0,0,0xF0,0xFF,0,
                     0,0xF0,0xFF,0,0,  0,0x0F,0,0,0 };

void hC(int x, int y, int len) {
        int end, o, g, p, n, i, m1, m2;
        if (len <= 0 || y < 0 || y >= 200) return;
        end = x + len;
        if (x < 0) x = 0;
        if (end > 160) end = 160;
        if (x >= end) return;
        o = 40*y;
        g = x >> 2;                     /* single shift, hoisted */
        for (;;) {
                p = x & 3;              /* mask, not a shift */
                n = end - x; if (n > 4 - p) n = 4 - p;
                i = 5*p + n;            /* MULi, not a shift */
                m1 = lutA[i]; m2 = lutB[i];
                {       /* self-diagnosis: store {i, m1, m2} at scr[0x40..] */
                        int t = 0x40 + 3*trace++;
                        scr[t]   = (unsigned char)(i & 0xFF);
                        scr[t+1] = (unsigned char)m1;
                        scr[t+2] = (unsigned char)m2;
                }
                if (m1) { *prc = (*prc & 0xFE) | 1; vram[o+g] ^= m1; }
                if (m2) { *prc = (*prc & 0xFE);     vram[o+g] ^= m2; }
                x += n;
                g++;
                if (x >= end) break;
        }
}


/* hA: native-asm translation of the same algorithm. Flag discipline
 * (asm6809 skill): LDD sets N/Z (V=0), ADDD/CMPD set N-Z-C-V, so NO
 * tst is needed right after a load or add; LEAX/LEAY set Z only (no
 * N) and are never branch-tested; TFR sets nothing at all. Fork
 * rules honored: far bails to _ha_done use short INVERTED branches
 * over absolute JMPs (8-bit branches only; forward lb<cc>
 * mis-optimizes); labels at column 0, every "set *" chunk ends in \n;
 * each cmpd #0 gets its OWN patch target (page-2 coding puts the
 * imm16 word at label+2/+3):
 *   _hx0.._hx3  the four pixel-vs-x comparisons
 *   _he1.._he4  the end comparisons (r1/r2/r3 + the loop tail)
 * p0 = x & ~3 is a MASK (andb #$fc), no shifts: Y carries p0 (the
 * exact pixel index the four tests compare); the single >>2 (2x lsrb)
 * feeds abx once per group. The r0 test only needs p0 >= x: p0 < end
 * holds by invariant at every group entry (start: p0 = x&~3 <= clamped
 * x < end; tail: loop taken only when p0+4 < end). Bank 1's mask
 * (pixels p0/p0+1) accumulates in B and is stored after the PRC dance
 * (which clobbers only A); bank 0's mask is rebuilt in B afterwards -
 * its dance uses only A too. The two tstb guards ARE needed: between
 * clrb and them the flags belong to the last cmpd (clrb/orb Z only
 * covers the no-cmpd-in-between cases). Entry guard after abx:
 * patch cmpd p0-vs-end then bcs into the body. */
void hA(int x, int y, int len) {
        native(
	"inc\t$7B00\n\t"
	"ldd\t12+2,s\n\t"
	"bpl\t_ha_s1\n\t"
	"jmp\t_ha_done\n"               /* len < 0 */
"_ha_s1 set *\n\t"
	"bne\t_ha_s2\n\t"
	"jmp\t_ha_done\n"               /* len == 0 */
"_ha_s2 set *\n\t"
	"ldd\t8+2,s\n\t"
	"cmpd\t#200\n\t"
	"blo\t_ha_s3\n\t"
	"jmp\t_ha_done\n"              /* y >= 200 unsigned (covers y < 0) */
"_ha_s3 set *\n\t"
	"ldd\t12+2,s\n\t"
	"addd\t4+2,s\n\t"
	"bpl\t_ha_s4\n\t"
	"jmp\t_ha_done\n"               /* end < 0 (ADDD set N) */
"_ha_s4 set *\n\t"
	"cmpd\t#160\n\t"
	"bls\t_ha_2\n\t"
	"ldd\t#160\n"
"_ha_2 set *\n\t"
	"std\t_he1+2\n\t"
	"std\t_he2+2\n\t"
	"std\t_he3+2\n\t"
	"std\t_he4+2\n\t"
	"ldb\t8+3,s\n\t"
	"lda\t#40\n\t"
	"mul\n\t"
	"adda\t#$40\n\t"
	"tfr\td,x\n\t"
	"ldd\t4+2,s\n\t"
	"bpl\t_ha_3\n\t"
	"ldd\t#0\n"
"_ha_3 set *\n\t"
	"std\t_hx0+2\n\t"
	"std\t_hx1+2\n\t"
	"std\t_hx2+2\n\t"
	"std\t_hx3+2\n\t"
	"andb\t#$fc\n\t"
	"tfr\td,y\n\t"
	"lsrb\n\t"
	"lsrb\n\t"
	"abx\n\t"
	"tfr\ty,d\n\t"
	"cmpd\t#0\n\t"               /* entry guard: p0 < end ? */
	"bcs\t_ha_loop\n"
"_ha_loop set *\n\t"
	"clrb\n"
"_ha_r0 set *\n\t"
	"tfr\ty,d\n"
"_hx0 set *\n\t"
	"cmpd\t#0\n\t"
	"bcs\t_ha_r1\n\t"
	"orb\t#$f0\n"
"_ha_r1 set *\n\t"
	"tfr\ty,d\n\t"
	"addd\t#1\n"
"_hx1 set *\n\t"
	"cmpd\t#0\n\t"
	"bcs\t_ha_w1\n"
"_he1 set *\n\t"
	"cmpd\t#0\n\t"
	"bhs\t_ha_w1\n\t"
	"orb\t#$0f\n"
"_ha_w1 set *\n\t"
	"tstb\n\t"
	"beq\t_ha_z1\n\t"
	"lda\t$e7c3\n\t"
	"anda\t#$fe\n\t"
	"ora\t#$01\n\t"
	"sta\t$e7c3\n\t"
	"inc\t$7B02\n\t"
	"eorb\t,x\n\t"
	"stb\t,x\n"
"_ha_z1 set *\n\t"
	"clrb\n"
"_ha_r2 set *\n\t"
	"tfr\ty,d\n\t"
	"addd\t#2\n"
"_hx2 set *\n\t"
	"cmpd\t#0\n\t"
	"bcs\t_ha_r3\n"
"_he2 set *\n\t"
	"cmpd\t#0\n\t"
	"bhs\t_ha_r3\n\t"
	"orb\t#$f0\n"
"_ha_r3 set *\n\t"
	"tfr\ty,d\n\t"
	"addd\t#3\n"
"_hx3 set *\n\t"
	"cmpd\t#0\n\t"
	"bcs\t_ha_w2\n"
"_he3 set *\n\t"
	"cmpd\t#0\n\t"
	"bhs\t_ha_w2\n\t"
	"orb\t#$0f\n"
"_ha_w2 set *\n\t"
	"tstb\n\t"
	"beq\t_ha_z2\n\t"
	"lda\t$e7c3\n\t"
	"anda\t#$fe\n\t"
	"sta\t$e7c3\n\t"
	"inc\t$7B03\n\t"
	"eorb\t,x\n\t"
	"stb\t,x\n"
"_ha_z2 set *\n\t"
	"leax\t1,x\n\t"
	"leay\t4,y\n\t"
	"tfr\ty,d\n"
"_he4 set *\n\t"
	"cmpd\t#0\n\t"
	"bhs\t_ha_h4\n"
"_ha_h4 set *\n\t"
	"jmp\t_ha_loop\n"
"_ha_done set *\n\t"
	"inc\t$7B01\n"
	);
}
#endif

/* Battery call lists - same shapes for both implementations, but on
 * DISJOINT rows (C: 0-7/150-151/197-199, A: 40-47/170-171/190-192) so
 * the models never alias each other in the final VRAM. */
void batteryC(void) {
	hC(0,0,1); hC(1,0,1); hC(2,0,1); hC(3,0,1);
	hC(4,1,4); hC(0,1,4); hC(0,2,64); hC(1,3,159);
	hC(158,4,4); hC(159,4,1); hC(157,4,10); hC(156,5,2);
	hC(160,5,3); hC(161,5,5); hC(-1,5,4); hC(-5,5,20);
	hC(-2,6,40); hC(0,7,3); hC(1,7,3);
	hC(40,150,7); hC(77,150,3);
	hC(0,197,157); hC(0,198,160); hC(0,199,1); hC(4,199,4);
	hC(1,199,158); hC(3,199,157);
	hC(0,200,5); hC(0,-1,5); hC(-1,200,5);        /* guard-only cases */
}
void batteryA(void) {
	hA(0,40,1); hA(1,40,1); hA(2,40,1); hA(3,40,1);
	hA(4,41,4); hA(0,41,4); hA(0,42,64); hA(1,43,159);
	hA(158,44,4); hA(159,44,1); hA(157,44,10); hA(156,45,2);
	hA(160,45,3); hA(161,45,5); hA(-1,45,4); hA(-5,45,20);
	hA(-2,46,40); hA(0,47,3); hA(1,47,3);
	hA(40,170,7); hA(77,170,3);
	hA(0,190,157); hA(0,191,160); hA(0,192,1); hA(4,192,4);
	hA(1,192,158); hA(3,192,157);
	hA(0,200,5); hA(0,-1,5);                      /* guard-only cases */
}

/* fill: zero the 40*200 line bytes of BOTH banks */
#ifdef __TO8__
void fill(void) {
	int i, b;
	for (b = 0; b < 2; b++) {
		*prc = (*prc & 0xFE) | b;
		for (i = 0; i < 8000; i++) vram[i] = 0;
	}
}

/* main v0.3: deterministic single final state - fill once, apply each
 * battery exactly once, park until end of emulated time. The host
 * reads VRAM AFTER the program is parked (its PRC/VRAM accesses are
 * done), so the probe's $E7C3 bank toggles can never interleave with
 * the program's own RMW accesses. Final state must equal MC (+) MA. */
static int j;
void main(void) {
	esc(0x5E);                      /* BM16 */
	fill();
	for (j = 0; j < 20; j++) {
		scr[0x10+j] = lutA[j];   /* dump BEFORE batteryC */
		scr[0x30+j] = lutB[j];
	}
	{ /* zero the 4 asm counters at $7B00.. (above VM U-stack, safe) */
	volatile unsigned char* p79 = (volatile unsigned char*)0x7B00;
	p79[0] = 0; p79[1] = 0; p79[2] = 0; p79[3] = 0;
	}
	scr[0] = 0x55;
	batteryC();
	scr[1] = 0xC1;
	batteryA();
	scr[2] = 0xA2;
	for (j = 0; j < 20; j++) {
		scr[0x60+j] = lutA[j];   /* dump AFTER batteryA */
		scr[0x70+j] = lutB[j];
	}
	scr[3] = 0x99;
	for(;;);
}
#endif
