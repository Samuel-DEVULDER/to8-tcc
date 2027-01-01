/* to8-mand.c - Mandelbrot by vertical stripes with uniform rectangles
 *
 * Unified build of to8-mflt.c (float) and to8-mstripe.c (fixed point).
 *   without -D : num = float, BASIC 512 ROM FP routines (EXTRA $EC0C)
 *   -DF8P24    : num = int (f8.24), hand-written 6809 fmul/fsqr asm
 * Same window, same stripe algorithm, same primitives, same INIT. The screen is cut
 * into vertical stripes of BLK_W pixels, scanned right to left, each stripe
 * drawn bottom-up (y = HEIGHT-1 down to 0).
 *
 * right[y] always holds the iteration of the pixel (bx+bw, y): the column
 * JUST RIGHT of the stripe being processed. Before the first stripe it is
 * initialized with the off-screen column x = WIDTH (computed, not plotted).
 * When a stripe ends, every right[y] has been rewritten with its left
 * column (x = bx), which is exactly the right neighbour of the next
 * stripe - no pixel is ever computed twice between stripes.
 *
 * Per stripe, 4 phases:
 *
 *   1. Line scan (bottom-up): compute + plot ALL bw pixels of the line,
 *      test uniformity, store the left pixel into right[y]. First uniform
 *      line found = yu (the rectangle's base). If none until y < 0: the
 *      stripe is done.
 *   2. Sides only, walking up: one iterate() per line - the left pixel
 *      (x = bx, plotted) compared BOTH to right[y] (horizontal continuity
 *      with the column just right of the stripe) and to the rectangle
 *      value col (vertical continuity). right[y] is then updated with the
 *      new value. First mismatch at yf (the rectangle stops above yf); if
 *      the sides hold up to y < 0, yf = -1.
 *   3. Interior, checked from its BOTTOM line (y = yf+1) upward: each
 *      line's interior + right edge (x = bx+1..bx+bw-1) is computed,
 *      plotted and tested against col. First uniform line yc: the
 *      rectangle [yc..yu] is confirmed - the lines yc+1..yu-1 above it are
 *      FILLED (plot only, zero iterate()). Failed lines were already fully
 *      computed and plotted while being tested. A constant line exists for
 *      sure at yu (phase 1), so the rectangle is never empty.
 *   4. Resume the plain line scan at yf (its left pixel is known already;
 *      the scan recomputes it - one iterate() spent per rectangle).
 *
 * Costs (bw = stripe width):
 *   scanned line  : bw iterate()
 *   failed side   : 1 + (bw-1) iterate() (the line is fully computed)
 *   checked line  : same (interior computed during the check)
 *   filled line   : 0 iterate(), bw-1 plots
 * The fill trusts the sides + one full line: an interior blob that touches
 * neither the sides nor line yc would be painted wrong - the same bet as
 * the perimeter test of the 4x8 block variant.
 */

#ifndef __TO8__
#include <unistd.h>
#include <time.h>
#else
#include "to8-mon.h"	
#endif

#ifndef NULL
#define NULL ((void*)0)
#endif

extern void exit(int);

#ifdef  __TO8__
extern unsigned readMillis(void);
asm("_readMillis set  * ; \n"
    "   LDCLK           ; read clock (1/10ms)\n"
    "   MULi    0,100   ; mul by 100 --> ms\n"
    "   RET                     ;");
#else
unsigned readMillis(void) {
        clock_t t =  clock();
        return (t*1000)/CLOCKS_PER_SEC;
}
#endif

void puts(unsigned char *s) {
	int c, one = 1;
        while(c = *s) {PUTC(c); s+=one;}
}

void putu(unsigned t)  {
        unsigned  r = t/10u;
        if(r) putu(r);
        r *= 10u;
        t += '0';
        PUTC(t - r);
}

void puti(int t) {
        if(t<0) {PUTC('-');t=-t;}
        putu(t);
}

void put_time(unsigned t) {
        char *sep="", *bl=" ";
        if(t>3600000) {
                puts(sep); sep=bl;
                putu(t/3600000);
                t %= 3600000;
                puts("h");
        }
        if(t>60000) {
                puts(sep); sep=bl;
                putu(t/60000);
                t %= 60000;
                puts("m");
        }
        if(t>1000) {
                puts(sep); sep=bl;
                putu(t/1000);
                t %= 1000;
                puts("s");
        }
        if(t>0 || !*sep) {
                puts(sep);
                putu(t);
                puts("ms");
        }
}

void putu32(unsigned long t) {
        unsigned long r = t/10;
        if(r) putu32(r);
        r *= 10;
        PUTC(t - r + '0');
}
void put_time32(unsigned long t) {
        char *sep="", *bl=" ";
        if(t>3600000UL) { puts(sep); sep=bl; putu32(t/3600000UL); t%=3600000UL; puts("h"); }
        if(t>60000UL)   { puts(sep); sep=bl; putu32(t/60000UL);   t%=60000UL;   puts("m"); }
        if(t>1000UL)    { puts(sep); sep=bl; putu32(t/1000UL);    t%=1000UL;    puts("s"); }
        if(t>0 || !*sep) { puts(sep); putu32(t); puts("ms"); }
}

// ==================== CONFIG ====================
#ifdef F8P24
/* point fixe f8.24 */
#define FIX_FRAC 24
#define FIX_ONE (1 << FIX_FRAC)
#define F2NUM(f) ((num)((f) * FIX_ONE + 0.5))
#else
/* float: num IS a float, F2NUM is the identity */
#define F2NUM(f) ((num)(f))
#endif

// Mandelbrot constants
#define NUM_FOUR F2NUM(4.0f)
#ifdef F8P24
/* +1 = one num LSB: escape at m >= 4.0000001 */
#define NUM_ESC (NUM_FOUR+1)
#else
/* in float NUM_FOUR+1 would be 5.0f: exact 4.0 escape radius */
#define NUM_ESC NUM_FOUR
#endif

// --- Screen dimensions ---
#define WIDTH  160
#define HEIGHT 200

// --- Stripe width (the left-most stripe is narrower if BLK_W does not
//     divide WIDTH) ---
#define BLK_W 5

// bump iterations threshold
#define BUMP_ITER_THR 20

// p/P palette rotation state: P_flag in {-1,0,+1}; p (key 112) -> tmp=-1,
// P (key 80) -> tmp=+1; P_flag = (P_flag==tmp) ? 0 : tmp.
static int P_flag;
static unsigned short rlap[16];   /* working copy of pal, rotated by rot_palette */

#ifdef F8P24
typedef int num;

#ifdef __TO8__
extern num fmul(num a, num b);
asm(
   "_fmul set *\n"
   "    VM_OFF\n"
   "    ldx     #0\n"
   "    lda     4,s\n"
   "    ldb     8+3,s\n"
   "    mul\n"
   "    std     <R0lo\n"
   
   "    lda     4+1,s\n"
   "    ldb     8+2,s\n"
   "    mul\n"
   "    addd    <R0lo\n"
   "    std     <R0lo\n"
   "    bcc     *+4\n"
   "    leax    1,x\n"
   "    lda     4+2,s\n"
   "    ldb     8+1,s\n"
   "    mul\n"
   "    addd    <R0lo\n"
   "    std     <R0lo\n"
   "    bcc     *+4\n"
   "    leax    1,x\n"
   "    lda     4+3,s\n"
   "    ldb     8+0,s\n"
   "    mul\n"
   "    addd    <R0lo\n"
   "    std     <R0lo\n"
   "    bcc     *+4\n"
   "    leax    1,x\n"
   "    stx     <R0hi\n"

   "    lda     4,s\n"
   "    ldb     8+2,s\n"
   "    mul\n"
   "    addb    <R0lo\n"
   "    stb     <R0lo\n"
   "    adca    <R0hi+1\n"
   "    sta     <R0hi+1\n"
   "    bcc     *+4\n"
   "    inc     <R0hi\n"
   "    lda     4+1,s\n"
   "    ldb     8+1,s\n"
   "    mul\n"
   "    addb    <R0lo\n"
   "    stb     <R0lo\n"
   "    adca    <R0hi+1\n"
   "    sta     <R0hi+1\n"
   "    bcc     *+4\n"
   "    inc     <R0hi\n"
   "    lda     4+2,s\n"
   "    ldb     8+0,s\n"
   "    mul\n"
   "    addb    <R0lo\n"
   "    stb     <R0lo\n"
   "    adca    <R0hi+1\n"
   "    sta     <R0hi+1\n"
   "    bcc     *+4\n"
   "    inc     <R0hi\n"

   "    lda     4,s\n"
   "    ldb     8+1,s\n"
   "    mul\n"
   "    addd    <R0hi\n"
   "    std     <R0hi\n"
   "    lda     4+1,s\n"
   "    ldb     8,s\n"
   "    mul\n"
   "    addd    <R0hi\n"
   "    std     <R0hi\n"

   "    lda     4,s\n"
   "    ldb     8,s\n"
   "    mul\n"
   "    addb    <R0hi\n"
   "    stb     <R0hi\n"

   "    ldb     4,s\n"
   "    bpl     _fmul_a\n"
   "    ldb     <R0lo\n"
   "    subb    8+3,s\n"
   "    stb     <R0lo\n"
   "    ldd     <R0hi\n"
   "    sbcb    8+2,s\n"
   "    sbca    8+1,s\n"
   "    std     <R0hi\n"
   "_fmul_a set *\n"
   "    ldb     8,s\n"
   "    bpl     _fmul_b\n"
   "    ldb     <R0lo\n"
   "    subb    4+3,s\n"
   "    stb     <R0lo\n"
   "    ldd     <R0hi\n"
   "    sbcb    4+2,s\n"
   "    sbca    4+1,s\n"
   "    std     <R0hi\n"
   "_fmul_b set *\n"

   "    jmp     <opRET  ;");

extern num fsqr(num x);
asm(
   "_fsqr set *\n"
   "    VM_OFF\n"
   "    leay    4,s\n"
   "    lda     ,y\n"
   "    bpl     *+4\n"
   "    jsr     <NEG_Y\n"
   "    ldx     #0\n"
   "    lda     ,y\n"
   "    ldb     3,y\n"
   "    mul\n"
   "    lslb\n"
   "    rola\n"
   "    bcc     *+4\n"
   "    leax    1,x\n"
   "    std     <R0lo\n"
   "    ldd     1,y\n"
   "    mul\n"
   "    lslb\n"
   "    rola\n"
   "    bcc     *+4\n"
   "    leax    1,x\n"
   "    addd    <R0lo\n"
   "    bcc     *+4\n"
   "    leax    1,x\n"
   "    std     <R0lo\n"
   "    stx     <R0hi\n"

   "    lda     ,y\n"
   "    ldb     2,y\n"
   "    mul\n"
   "    lslb\n"
   "    rola\n"
   "    bcc     *+4\n"
   "    inc     <R0hi\n"
   "    addb    <R0lo\n"
   "    stb     <R0lo\n"
   "    adca    <R0hi+1\n"
   "    sta     <R0hi+1\n"
   "    bcc     *+4\n"
   "    inc     <R0hi\n"
   "    lda     1,y\n"
   "    ldb     1,y\n"
   "    mul\n"
   "    addb    <R0lo\n"
   "    stb     <R0lo\n"
   "    adca    <R0hi+1\n"
   "    sta     <R0hi+1\n"
   "    bcc     *+4\n"
   "    inc     <R0hi\n"

   "    ldd     ,y\n"
   "    mul\n"
   "    lslb\n"
   "    rola\n"
   "    addd    <R0hi\n"
   "    std     <R0hi\n"

   "    lda     ,y\n"
   "    ldb     ,y\n"
   "    mul\n"
   "    addb    <R0hi\n"
   "    stb     <R0hi\n"
   
   "    jmp     <opRET");
#else
num fmul(num a, num b) {
        unsigned long long m1 = (unsigned)a, m2 = (unsigned)b, m3 = m1*m2;
        num s3 = m3>>FIX_FRAC;
        if (a < 0) s3 -= b<<8;
        if (b < 0) s3 -= a<<8;
        return s3;
}

num fsqr(num a) {
        unsigned long long m1 = (unsigned)a, m3 = m1*m1;
        num s3 = m3>>FIX_FRAC;
        if (a < 0) s3 -= a<<9;
        return s3;
}
#endif

// #define fsqr(x) fmul(x,x)
#else /* !F8P24: float */
typedef float num;

/* No native fmul/fsqr here: plain C multiplies on the float num,
   lowered by the backend to the BASIC 512 ROM FP routines (EXTRA
   $EC0C) in Microsoft Binary Format. */
#define fmul(a,b) ((a)*(b))
#define fsqr(a)  ((a)*(a))
#endif /* F8P24 */

/* Decimal printer for num: sign slot + integer part padded to width
 * (so decimal points align), then dec fractional digits by repeated
 * frac *= 10. Width includes the sign slot ('-' or '+'). */
static int num_digits(unsigned long v) { int d = 1; while(v >= 10) { v /= 10; d++; } return d; }
#ifdef F8P24
static void putf_w(num v, int dec, int width) {
        int neg = 0, pad, i;
        unsigned long ip, frac;
        if(v < 0) { neg = 1; v = -v; }
        ip = (unsigned long)(v >> 24);
        pad = width - 1 - num_digits(ip);
        while(pad-- > 0) PUTC(' ');
        PUTC(neg ? '-' : '+');
        putu((unsigned)ip);
        if(dec > 0) {
                frac = (unsigned long)v & 0xFFFFFFUL;
                PUTC('.');
                for(i = 0; i < dec; i++) {
                        frac *= 10UL;
                        PUTC('0' + (int)(frac >> 24));
                        frac &= 0xFFFFFFUL;
                }
        }
}
static int num_pwidth(num v) {
        unsigned long ip;
        if(v < 0) v = -v;
        ip = (unsigned long)(v >> 24);
        return num_digits(ip) + 1;
}
#else /* float: scaled-integer printers (sv = value * 10^dec).
 * NOTE: a float-parameter putf_w trips a backend bug ("LD on
 * non-4-aligned slot") on v<0, so the float->micro conversion is
 * done by the caller (struct-field loads are fine) and this printer
 * is integer-only. num_pwidth_scaled() assumes dec = 6. */
static void putf_scaled(long sv, int dec, int width) {
        unsigned long uv, scale = 1, ip, frac;
        int neg = 0, pad, i, d;
        if(sv < 0) { neg = 1; uv = (unsigned long)(-sv); } else uv = (unsigned long)sv;
        for(i = 0; i < dec; i++) scale *= 10UL;
        ip = uv / scale; frac = uv % scale;
        pad = width - 1 - num_digits(ip);
        while(pad-- > 0) PUTC(' ');
        PUTC(neg ? '-' : '+');
        putu32(ip);
        if(dec > 0) {
                PUTC('.');
                for(i = 0; i < dec; i++) {
                        scale /= 10UL;
                        d = (int)(frac / scale);
                        PUTC('0' + d);
                        frac -= (unsigned long)d * scale;
                }
        }
}
static int num_pwidth_scaled(long sv) {
        unsigned long ip;
        if(sv < 0) sv = -sv;
        ip = (unsigned long)sv / 1000000UL;
        return num_digits(ip) + 1;
}
#endif

static void fast_plot(int x, int y, int col) {
#ifdef  __TO8__ 
        native(
        "ldd    8+2,s\n\t"
        "cmpd   #200\n\t"
        "bhs    _fast_plot_3\n\t"
        "lda    #40\n\t"
        "mul\n\t"
        "adda   #$40\n\t"
        "tfr    d,x\n\t"
        "ldd    4+2,s\n\t"
        "cmpd   #160\n\t"
        "bhs    _fast_plot_3\n\t"
        "lsrb\n\t"
        "eorb   #1\n\t"
        "lda    $e7c3\n\t"
        "rora\n\t"
        "lsrb\n\t"
        "rola\n\t"
        "sta    $e7c3\n\t"
        "abx\n\t"
	"ldd	#$0F8F\n\t"
	"andb	12+3,s\n\t"
	"bpl	_fast_plot_2\n\t"
	"eorb	#$8F\n\t"
	"lda	#0\n"
	"_fast_plot_2\n\t"
	"bcs	_fast_plot_1\n\t"
	"lslb\n\t"
	"lslb\n\t"
	"lslb\n\t"
	"lslb\n\t"
	"lsla\n\t"
	"lsla\n\t"
	"lsla\n\t"
	"lsla\n"
	"_fast_plot_1\n\t"
	"coma\n\t"
	"anda	,x\n\t"
	"sta	,x\n\t"
	"eorb   ,x\n\t"
        "stb    ,x\n"
        "_fast_plot_3 set *"
        );
#endif
}

typedef unsigned short iter_t;

/* col[] is indexed directly by the iteration count in plot_iter():
 * the largest index read is conf.max_iter, so max_iter must stay
 * <= COL_MAX-1. init_conf clamps at COL_MAX-2 on entry (its
 * conf->max_iter = max_iter + 1 then yields COL_MAX-1), and
 * auto_bump caps at COL_MAX-1. */
#define COL_MAX 2048


// Pixel color from the iteration count: SAME formula + dithering as the
// to8-mandel.c reference (the (x^y)&1 checkerboard is part of the image).
// #define COLOR(it, d) ((it) ? (MAX_ITER - (it)) : 0)

// ==================== MANDELBROT ====================

// n_iter counts iteration tours: sum over every iterate() call of
// (max_iter - returned value). Filled (non-computed) pixels involve
// no iterate() call and are not counted.
enum run_mode { MODE_STRIPE = 0, MODE_SAMPLE = 1 };
enum zoom_action { ZA_RESUME = 0, ZA_APPLY = 1, ZA_HOME = 2, ZA_QUIT = 3 };
struct run_stats { unsigned long time_ms; unsigned long n_iter; unsigned long n_filled; unsigned long start_ms; unsigned char timing; };
struct config {
        iter_t max_iter;
        num cr, ci, ch;
        num cr_min, ci_min;
        num cr_rng, ci_rng;
        num cr_dlt, ci_dlt;
        unsigned char col[COL_MAX];
        unsigned char last_key;
        int mode, auto_iter;
        unsigned near_count;
        int auto_trigger;
        struct run_stats stats[2];
} conf;
enum stripe_phase { PH_SCAN = 0, PH_SIDE = 1, PH_CHECK = 2, PH_FILL = 3, PH_LAST1 = 4, PH_INIT = 5 };
struct stripe_state {
        int started, done, next_x, bx, bw, y, prev_idx, phase;
        int col, yu, yf, v, check_v, fill_y;
        num cr, ci, ciF, cr_base, ci_base;
        iter_t right[HEIGHT];
} ss;
struct sample_state { int started, done; unsigned rng; } sm;
static int g_tours;   /* iterate() tour accumulator */
static unsigned long g_filled;  /* pixels filled by PH_FILL, no iterate() */
static void drain_tours(void) {
        struct run_stats *st = &conf.stats[conf.mode];
        st->n_iter += g_tours;
        g_tours = 0;
        st->n_filled += g_filled;
        g_filled = 0;
}

#define INIT(max_iter, cr, ci, h) \
        init_conf(&conf, max_iter, F2NUM(cr), F2NUM(ci), F2NUM(h))

void init_conf(struct config *conf, iter_t max_iter,
        num cr, num ci, num height) {
        const int one = 1, 
                  max = sizeof(conf->col)/sizeof(conf->col[0]);
        unsigned char *col = conf->col;
        
        // belt-and-braces: keep width=height*1.6 far from the num limit
        // (128) whatever the caller (zoom saturates earlier, with a BEEP).
        if(height > F2NUM(32)) height = F2NUM(32);
        const num width = fmul(height,F2NUM(1.6));
        
        // iterate() returns up to max_iter: keep it <= COL_MAX-1 so
        // the col[] access in plot_iter stays in bounds (fixes the
        // latent col[] overread of the full view - the pixels that
        // escaped on the first check now fall on the outermost band
        // instead of reading garbage). Bound derived from sizeof(col):
        // conf->max_iter = max_iter + 1 must not exceed max-1.
        if(max_iter > max - 2) max_iter = max - 2;
        
        conf->max_iter = max_iter + one;
        
        conf->cr = cr;
        conf->ci = ci;
	conf->ch = height;
        
#ifdef F8P24
        conf->cr_dlt = ((conf->cr_rng = width )+WIDTH/2)/WIDTH;
        conf->ci_dlt = ((conf->ci_rng = height)+HEIGHT/2)/HEIGHT;
#else
        /* plain /WIDTH: the +WIDTH/2 nudge is a fixed-point rounding aid
           only; in float (3.52+80)/160 = 0.52/px, 24x too wide */
        conf->cr_dlt = (conf->cr_rng = width)/WIDTH;
        conf->ci_dlt = (conf->ci_rng = height)/HEIGHT;
#endif
        
        conf->cr_min = cr - conf->cr_dlt*(WIDTH/2);
        conf->ci_min = ci - conf->ci_dlt*(HEIGHT/2);
                
        // fill colors: cyclic palette of 31 levels, c = 1..31 = 15 hardware
        // colors x (solid + 50/50 checkerboard toward the NEXT color), the
        // 31 -> 1 wrap being graded by the same checkerboard. Stored
        // pre-shifted by +1 so that plot_iter only does (p + ((x+y)&1))>>1.
        *col = 0;
        for(int z = 31, c = z, i = max; i -= one;) {
		col += one; *col = c;
                if(!((c -= one) - one)) c = z;
        }
}

void home(void)  {
	INIT(88, -0.74f ,0.00f, 2.20f);
}

// Plot a pixel from its iteration count. conf.col[] maps the iteration to
// the 31-level cycle, pre-shifted by +1 at fill time, so the only work is
// (p + ((x+y)&1)) >> 1: level p becomes the 50/50 (x+y)&1 checkerboard of
// hardware colors p..p+1, and 16 folds back to 1 (the red <-> purple wrap).
// col[0] = 0 still gives the black interior with no extra test.
void plot_iter(int x, int y, int iter) {
	int p = iter[conf.col];
	if(p) p = (p+((x+y)&1))>>1;
	fast_plot(x, y, p-16?p:1);
}

int iterate(num cr, num ci) {
    const int one = 1;
    num zr = cr, zi = ci;
    int iter = conf.max_iter;
    num m, zr2, zi2, t;

    if(KTST()) {
        int k = GETC();
        if(k) conf.last_key = k;
    }

    do {
        zi2 = fsqr(zi);
        zr2 = fsqr(zr);
        m   = zr2 + zi2;

#ifdef F8P24
        t   = fsqr(zr + zi);
        zi  = ci + (t - m);
#else
        /* classic cross form: zr*zi once + shift = 7 ROM calls/pass
           (vs 10 with fsqr(zr+zi)), and no w2-m cancellation */
        t   = zr * zi;
        zi  = ci + t * 2.0f;
#endif
        zr = cr + (zr2 - zi2);

        iter -= one;    } while (iter && m < NUM_ESC);

    // near-boundary window: escaped within the last 7 iterations
    // (!(iter&~7) = iter 1..7). near-pix are counted even when
    // auto-iter is off; only the trigger is gated.
    if(iter && !(iter&~7)) {
        conf.near_count += one;
        if(conf.auto_iter && conf.near_count>BUMP_ITER_THR) conf.auto_trigger = 1;
    }

    g_tours += conf.max_iter - iter;
    return iter;
}

static void pause_timing(void) {
        struct run_stats *st = &conf.stats[conf.mode];
        if(st->timing) { st->time_ms += (unsigned long)(readMillis() - st->start_ms); st->timing = 0; }
}
static void start_timing(void) {
        struct run_stats *st = &conf.stats[conf.mode];
        if(!st->timing) { st->start_ms = readMillis(); st->timing = 1; }
}

static void reset_sample(void) { sm.started = 1; sm.done = 0; sm.rng = 1; }
static int mandel_sample(void) {
        const num cr_base = conf.cr_min,
                    ci_base = conf.ci_min + conf.ci_rng,
                    cr_rng  = conf.cr_rng,
                    ci_rng  = conf.ci_rng;
        const int one = 1;
        int x, y, t, k = 0;
        unsigned rng;
        num cr, ci;
        if(sm.done) return 0;
        rng = sm.rng;
        for(;;) {
                if(rng < 128000) {
                        y = rng>>2; x = y/200; y -= x*200;
                        cr = cr_base + fmul(cr_rng, x*F2NUM(1/160.0));
                        ci = ci_base - fmul(ci_rng, y*F2NUM(1/200.0));
                        t = iterate(cr, ci);
                        plot_iter(x, y, t);
                }
                t = rng+rng;
                rng = 0x1FFFF & (rng+(t+t));
                if(!(rng - one)) { sm.started = sm.done = sm.rng = one; drain_tours(); return 0; }
                if(conf.auto_trigger) { k = -1; break; }
                k = conf.last_key;
                if(k) { conf.last_key = 0; break; }
        }
        sm.started = one; sm.done = 0; sm.rng = rng;
        drain_tours();
        return k;
}

// Compute and plot one line of the stripe, pixel by pixel, right to left.
// cr = cr of the stripe's RIGHT pixel (x = bx+bw-1), ci = the line's ci,
// y = the line. Stores the LEFT pixel's value into right[y] (the next
// stripe's right column) and returns the common value if the line is
// uniform, -1 if not.
int line_uniform(num cr, num ci, int bx, int bw, int y, iter_t *right) {
        int x, v, col, one = 1;
        num step = conf.cr_dlt;

        col = v = iterate(cr, ci);
        x = bw - one;
        plot_iter(bx + x, y, col);
        while(x) {
                v = iterate(cr -= step, ci);
                plot_iter(bx + (x -= one), y, v);
                if (v-col) {
                        while(x) {
                                v = iterate(cr -= step, ci);
                                plot_iter(bx + (x -= one), y, v);
                        } 
                        col= -1;
                        break;
                }
        }
        if(right) 0[right] = v;          // v = left pixel (x = bx)
        return col;
}

static void reset_stripe(void) {
        ss.started = 1; ss.done = 0; ss.next_x = WIDTH;
        ss.cr_base = conf.cr_min + conf.cr_rng; ss.ci_base = conf.ci_min;
        ss.bx = WIDTH; ss.bw = 0; ss.y = HEIGHT; ss.prev_idx = HEIGHT;
        ss.ci = ss.ci_base;   /* seed: PH_INIT walks ci upward */
        ss.phase = PH_INIT; ss.col = -1; ss.check_v = -1; ss.v = -1;
}
/* cr_base/ci_base/ciF stay in ss (touched once per stripe, not per line);
   ss.v and ss.check_v are write-only (never read back): not saved. */
#define STRIPE_NEXT \
        do { if(next_x<=0) { done = one; } else { \
                next_x -= BLK_W; \
                if(next_x>0) { bx = next_x; bw = BLK_W; } \
                else { bx = 0; bw = next_x + BLK_W; } \
                cr = ss.cr_base + (bx+bw-WIDTH)*step_x; \
                ci = ss.ci_base; y = HEIGHT; prev_idx = HEIGHT; \
                if(bw==one) phase = PH_LAST1; else phase = PH_SCAN; \
        } } while(0)

#define STRIPE_RESUME \
        do { if(yf<=0) { STRIPE_NEXT; } \
             else { y = yf; ci = ss.ciF; phase = PH_SCAN; } } while(0)

/* Long-running stripe renderer: ss is copied into local slots on entry,
   the loop runs until a key is pressed / auto_trigger / rendering done,
   then the state is stored back into ss. Returns 0=done, -1=auto, >0=key. */
static int mandel_stripe(void) {
        const int one = 1;
        const num step_y = conf.ci_dlt, step_x = conf.cr_dlt;
        int next_x = ss.next_x;
        int bx = ss.bx, bw = ss.bw, y = ss.y, prev_idx = ss.prev_idx;
        int phase = ss.phase;
        int col = ss.col, yu = ss.yu, yf = ss.yf;
        int fill_y = ss.fill_y;
        int done = ss.done, v = 0, old;   /* v doubles as return code at loop bottom */
        num cr = ss.cr, ci = ss.ci;
        if(done) return 0;
        for(;;) {
                switch(phase) {
                case PH_INIT:
                        ci += step_y; y -= one;
                        ss.right[y] = iterate(ss.cr_base + step_x, ci);
                        if(!y) STRIPE_NEXT;
                        break;
                case PH_LAST1:
                        ci += step_y; y -= one;
                        v = iterate(cr, ci);
                        plot_iter(bx, y, v);
                        if(!y) STRIPE_NEXT;
                        break;
                case PH_SCAN:
                        ci += step_y; y -= one; prev_idx -= one;
                        col = line_uniform(cr, ci, bx, bw, y, &ss.right[prev_idx]);
                        if(col>=0 && y) { yu = y; phase = PH_SIDE; }
                        else if(!y) STRIPE_NEXT;
                        break;
                case PH_SIDE: {
                        y -= one; ci += step_y;
                        v = iterate(cr + (one-bw)*step_x, ci);
                        plot_iter(bx, y, v);
                        prev_idx -= one; old = ss.right[prev_idx]; ss.right[prev_idx] = v;
                        if((v-col) || (v-old)) {
                                yf = y; ss.ciF = ci; phase = PH_CHECK;
                        } else if(!y) {
                                yf = 0; ss.ciF = ci; phase = PH_CHECK;
                        }
                        break; }
                case PH_CHECK:
                        v = line_uniform(cr, ci, bx+one, bw-one, y, NULL);
                        if(v==col) { fill_y = y; phase = PH_FILL; }
                        else { y += one; ci -= step_y; if(y>=yu) STRIPE_RESUME; }
                        break;
                case PH_FILL:
                        if(fill_y>=yu) { STRIPE_RESUME; break; }
                        /* first fill row (fill_y==y) was computed by PH_CHECK */
                        if(fill_y != y) g_filled += bw - one;
                        for(old=bw-one; old>=one; old -= one) plot_iter(bx+old, fill_y, col);
                        fill_y += one; if(fill_y>=yu) STRIPE_RESUME;
                        break;
                }
                if(conf.auto_trigger) { v = -1; break; }
                if(done) { v = 0; break; }
                v = conf.last_key;
                if(v) { conf.last_key = 0; break; }
        }
        ss.started = one; ss.done = done; ss.next_x = next_x;
        ss.bx = bx; ss.bw = bw; ss.y = y; ss.prev_idx = prev_idx; ss.phase = phase;
        ss.col = col; ss.yu = yu; ss.yf = yf;
        ss.fill_y = fill_y;
        ss.cr = cr; ss.ci = ci;
        drain_tours();
        return v;
}
#undef STRIPE_RESUME
#undef STRIPE_NEXT


static void flash(void) {
	BORDER(7);
	BEEP();
	BORDER(0);
}

/* p/P key code -> tmp: 112 ('p') -> -1, 80 ('P') -> +1, else 0 */
static int set_rot(int c) {
	if(c==112) return -1;
	if(c==80) return 1;
	return 0;
}

/* Rotate the palette tranches 1..15 (tranche 0 black, fixed): save one
 * end, shift the loop, copy the saved value to the other end; then
 * apply via SETP(0xFF,(int)rlap,0). Direction follows P_flag:
 * P_flag<0 -> indices decrease (new[i]=old[i+1], new[15]=old[1]);
 * P_flag>0 -> indices increase (new[i]=old[i-1], new[1]=old[15]). */
static void rot_palette(void) {
	unsigned short sv;
	if(P_flag < 0) {
		sv = rlap[1];
		for(int i = 1; i < 15; i++) rlap[i] = rlap[i+1];
		rlap[15] = sv;
	} else {
		sv = rlap[15];
		for(int i = 15; i > 1; i--) rlap[i] = rlap[i-1];
		rlap[1] = sv;
	}
	SETP(0xFF, (int)rlap, 0);
}

/* p/P key handler: critical section (IRQ idiom).
 * int old=IRQ(0); P_flag=(P_flag==tmp)?0:tmp;
 * _clkPtr=P_flag?rot_palette:0; IRQ(old); flash(); */
static void rot_key(int k) {
	int tmp = set_rot(k);
	if(!tmp) return;
	int old = IRQ(0);
	P_flag = (P_flag==tmp) ? 0 : tmp;
	_clkPtr = P_flag ? rot_palette : 0;
	IRQ(old);
	flash();
}
static void reset_renderers(void) {
        reset_stripe(); reset_sample();
        conf.near_count = 0; conf.auto_trigger = 0;
        /* per-view spared/calc counters: n_filled must stay within one
           screen (WIDTH*HEIGHT) for the spared percentage in
           print_stats; g_tours/g_filled are drained at every
           mandel_* exit, so they are normally 0 here. */
        conf.stats[MODE_STRIPE].n_filled = 0;
        conf.stats[MODE_SAMPLE].n_filled = 0;
        g_filled = 0;
}
static void auto_bump(void) {
        iter_t nm;
        int inc;
        conf.auto_trigger = 0; conf.near_count = 0;
        if(conf.max_iter >= COL_MAX - 1) return;
        pause_timing(); flash();
        /* generous floor of 32: at small max_iter a proportional
           bump (+10%) was only ~+9, so auto-iter fired again almost
           immediately after each restart. Above 512, +ITER>>4. */
        inc = conf.max_iter >> 4;
        if(inc < 32) inc = 32;
        nm = conf.max_iter + inc;
        if(nm > COL_MAX - 1) nm = COL_MAX - 1;
        if(nm <= conf.max_iter) nm = COL_MAX - 1;
        conf.max_iter = nm;
        reset_renderers(); start_timing();   /* no CLS: full repaint */
}


/* -- Interactive zoom selector ----------------------------------------- */

static void xor_vline(int x, int y, int len) {
#ifdef  __TO8__ 
        native(
	"ldd	4+2,s\n\t"
	"subd	#160\n\t"
	"bcc	_vline_5\n\t"
        "ldd    8+2,s\n\t"
	"bpl    _vline_1\n\t"
	"addd   12+2,s\n\t"
	"ble	_vline_5\n\t"
	"std    12+2,s\n\t"
	"ldd	#0\n\t"
	"std	8+2,s\n"
"_vline_1 set *\n\t"
	"cmpd	#200\n\t"
	"bcc	_vline_5\n\t"
	"addd   12+2,s\n\t"
	"cmpd	#200\n\t"
	"bcs	_vline_2\n\t"
	"ldd	#200\n"
"_vline_2 set *\n\t"
	"subd	8+2,s\n\t"
	"beq	_vline_5\n\t"
	"tfr	d,y\n\t"
	"ldb	8+3,s\n\t"
	"lda    #40\n\t"
        "mul\n\t"
        "adda   #$40\n\t"
        "tfr    d,x\n\t"
        "ldb    4+3,s\n\t"
	"eorb	#2\n\t"
        "lsrb\n\t"
        "lda    $e7c3\n\t"
        "rora\n\t"
        "lsrb\n\t"
        "rola\n\t"
	"sta    $e7c3\n\t"
        "abx\n\t"
        "ldd    #15*256+40\n\t"
        "bcs    _vline_3\n\t"
	"coma\n"
"_vline_3 set *\n\t"
	"sta	_vline_4+1\n"
"_vline_4 set *\n\t"			
	"lda	#0\n\t"
        "eora   ,x\n\t"
        "sta    ,x\n\t"
	"abx\n\t"
	"leay	-1,y\n\t"
	"bne	_vline_4\n"
"_vline_5 set *\n\t"
        );
#endif
}

static void xor_box(int x, int y, int w, int  h)  {
	xor_vline(x,y,h);
	xor_vline(x+w,y,h);
	int u = 1; for(h += y-u; x+=u, w-=u;) {
		fast_plot(x,y,~15);
		fast_plot(x,h,~15);
	}
}

void zoom_box(int x, int y, int h) {
	int w = (h*52429)>>16, one = 1;
	xor_box(x - w, y -  h + one, w+w, h+h);
}

/* One function, all state local: rubber-band rectangle over the rendered
 * fractal, drawn CENTERED on its zoom point with xbox() in XOR mode
 * (col 8: a second draw erases. NOT 15: the turbo palette is
 * luminance-symmetric under ^15 - on the black interior 0^15=15 is
 * dark red on black, the frame simply vanished - ^8 flips light<->dark): xbox(cx-w/2, cy-h/2, w, h, 15).
 * Arrows (Thomson 2/4/6/8 keys) move the center one pixel: xr/xi
 * lose/gain conf.cr_dlt (left/right) and conf.ci_dlt (up/down).
 * '+'/'-' scale the rectangle by 5% around the center. NOTE: the pixel
 * sizes CANNOT live in num directly (max +127.99: WIDTH=160,
 * HEIGHT=200 overflow to negative on day one, and the first '-' then
 * drives the box loops negative - observed as a wild jump into zeroed
 * RAM on target) - so the sizes live in num as VIRTUAL HALVES
 * (80/100 fit), the 5% is fmul on those halves, and the draw restores
 * the full sizes with w=(hw>>24)*2. fmul is also used on the COMPLEX
 * height (always < 2.3). ENTER validates: conf
 * is re-centered on the rectangle (cr=xr, ci=xi; "h" = the view height
 * rebuilt from the rect's pixel height, then dlts and mins exactly
 * like init_conf) and returns 1. ESC erases and returns 0 without
 * touching conf. GETC codes (ASCII, per the dcmoto key mapping):
 * 8=left 9=right 10=down 11=up, 27=ESC, 13=RETURN; '+'/'-' = 43/45
 * (33/95 also accepted: the raw PTCLAV codes of the +/- keys when
 * pressed without the dcmoto ASCII normalization). GETC polls 0 when
 * idle: spin until non-zero.
 */
int zoom(void) {
        num xr = conf.cr, xi = conf.ci;
        num dr = conf.cr_dlt, di;
#ifdef F8P24
        di = conf.ci_dlt<<1;
#else
        di = conf.ci_dlt*2;
#endif
        int x = WIDTH/2, y = HEIGHT/2, one = 1;
        int h = HEIGHT*0.35;

        zoom_box(x,y,h);
        for(;;) {
                int c; while(!(c = GETC()));
                zoom_box(x,y,h);
                switch(c)  {
                case 30: // HOME
                case 12: // RAZ
                        return ZA_HOME;
                case 13: { // ENTER
#ifdef F8P24
                        // ((h<<16)/100)<<8 == (h<<24)/100 in f8.24, safe
                        // for h up to 400 (h<<24 overflowed int32 at h>=128).
                        num nh = fmul(conf.ch, ((h<<16)/100)<<8);
#else
                        /* plain h/100 in float arithmetic */
                        num nh = fmul(conf.ch, h/100.0f);
#endif
                        if(nh > F2NUM(32)) { nh = F2NUM(32); flash(); }
                        init_conf(&conf,conf.max_iter-1,xr,xi,nh);
                        return ZA_APPLY;
                }
                case 3:  // CTRL-C
                        return ZA_QUIT;
                case 2:  // STOP
                case 27: // ESC
                        return ZA_RESUME;
                case '+': case 29: // DEL (zoom out, x1.05/press, cap 400)
                        if(h >= 400) { flash(); break; }
                        h = 1+((h*68813)>>16);
                        if(h > 400) h = 400;
                        break;
                case '-': case 28: // INS (zoom in, x0.952/press)
                        if(h > 4) h = (h*62415)>>16;
                        else flash();
                        break;
                case 8: //  left
                        x -= one; xr -= dr;
                        break;
                case 9: // right
                        x += one; xr += dr;
                        break;
                case 10: // down
                        y += one+one; xi -= di;
                        break;
                case 11: // up
                        y -= one+one; xi += di;
                        break;
                case 112: case 80: // p/P: rotate palette direction
                        rot_key(c);
                        break;
                }
                zoom_box(x,y,h);
        }
}

/* Palette table for ONE whole-palette SETP call (A=$FF, X=table): 16
* unsigned short words, $0BGR format (Y = (B<<8)+(G<<4)+R, M=0). Restored
* from git HEAD 378e4632 ("better palette"): the Google "Turbo" colormap
* (A. Mikhailov et al., 2019; matplotlib 'turbo') sampled at t = i/14,
* quantized to the HIGH nibbles of RGB888 -> $0BVR word (as the old
* per-color SETP path was fed). Index 1 = t 0.0 (dark purple,
* outer bands), 15 = t 1.0 (dark red, next to the set): the c-cycle wrap
* dithers two L~50 darks, red(198,0,0) <-> purple(149,103,149), instead of
* clashing full-intensity red(255) on navy.
*                                                R,V,B     word  display */
#if 0
static const unsigned short pal[16] = {  /* DCMOTO arc (full-intensity red) */
	0x0000, 0x0100, 0x0410, 0x0630, 0x0760, 0x0690, 0x04B0, 0x02D0,
	0x00F0, 0x00F1, 0x00E3, 0x00D5, 0x00C8, 0x008B, 0x004E, 0x000F,
};
#else
static const unsigned short pal[16] = {  /* Turbo sampled t=i/14 */
	0x0000, /*  0 (  0,  0,  0) black = interior            */
	0x0313, /*  1 (149,103,149) t=0.000 rgb(48,18,59)       */
	0x0A44, /*  2 (164,164,223) t=0.071 rgb(65,70,172)      */
	0x0E74, /*  3 (164,198,243) t=0.143 rgb(71,118,238)     */
	0x0FA3, /*  4 (149,223,255) t=0.214 rgb(58,163,252)     */
	0x0DC2, /*  5 (130,237,243) t=0.286 rgb(27,208,213)     */
	0x0AE2, /*  6 (130,243,223) t=0.357 rgb(37,236,167)     */
	0x06F6, /*  7 (188,255,188) t=0.429 rgb(97,252,108)     */
	0x04FA, /*  8 (223,255,164) t=0.500 rgb(164,252,60)     */
	0x03EC, /*  9 (237,243,149) t=0.571 rgb(210,233,53)     */
	0x03CE, /* 10 (243,237,149) t=0.643 rgb(244,199,58)     */
	0x039F, /* 11 (255,215,149) t=0.714 rgb(254,155,45)     */
	0x016E, /* 12 (243,188,103) t=0.786 rgb(243,99,21)      */
	0x003D, /* 13 (243,149,  0) t=0.857 rgb(218,57,7)       */
	0x002A, /* 14 (223,130,  0) t=0.929 rgb(178,26,1)       */
	0x0007, /* 15 (198,  0,  0) t=1.000 rgb(122,4,3) DARK RED */
};
#endif

void init_gfx(void) {
	CURSOR(0);
	INK(0);
	BORDER(0);
	GFX(GFX_MODE_BM16);
        SETP(0xFF, (int)pal, 0);
	for(int i = 0; i < 16; i++) rlap[i] = pal[i];
}

static int handle_zoom(int act) {
        if(act==ZA_QUIT) return 0;
        if(act==ZA_HOME) { home(); reset_renderers(); }   /* no CLS: full repaint */
        else if(act==ZA_APPLY) { reset_renderers(); }
        else if(conf.mode==MODE_STRIPE ? ss.done : sm.done) return 0;
        start_timing();
        return 1;
}
/* zoom = 2.2 / conf.ch (1.00x at the home view, ch = 2.20): two
 * decimals below 100, integer below 1e6, scientific (3 sig. digits)
 * above. Computed outside num (f8.24 saturates at +-128). */
static void put_zoom_sci(unsigned long z) {
        int e = 0, d;
        unsigned long div = 1, m, t = z;
        while(t >= 10) { t /= 10; e++; div *= 10; }
        div /= 100;
        m = (z + div/2) / div;
        if(m >= 1000) { m /= 10; e++; }
        putu((unsigned)(m/100));
        PUTC('.'); d = (int)(m % 100); PUTC('0' + d/10); PUTC('0' + d%10);
        PUTC('e'); putu((unsigned)e); PUTC('x');
}
static void put_zoom(void) {
#ifdef F8P24
        unsigned long h = (unsigned long)conf.ch, z, zh;
        int d;
        if(!h) { puts("inf x"); return; }
        z = (36909875UL + h/2) / h;   /* 2.2 << 24, rounded */
        if(z < 100) {
                zh = (3690987500UL + h/2) / h;
                if(zh >= 10000) { puts("100x"); return; }
                putu((unsigned)(zh/100));
                PUTC('.'); d = (int)(zh % 100); PUTC('0' + d/10); PUTC('0' + d%10);
                PUTC('x');
        } else if(z < 1000000UL) { putu32(z); PUTC('x'); }
        else put_zoom_sci(z);
#else
        float zf = 2.2f / conf.ch;
        int zh, d, e, m;
        if(!(zf > 0.0f)) { puts("inf x"); return; }
        if(zf < 100.0f) {
                zh = (int)(zf * 100.0f + 0.5f);
                if(zh >= 10000) { puts("100x"); return; }
                putu((unsigned)(zh/100));
                PUTC('.'); d = zh % 100; PUTC('0' + d/10); PUTC('0' + d%10);
                PUTC('x');
        } else if(zf < 1000000.0f) { putu((unsigned)(zf + 0.5f)); PUTC('x'); }
        else {
                e = 0;
                while(zf >= 10.0f) { zf /= 10.0f; e++; }
                m = (int)(zf * 100.0f + 0.5f);
                if(m >= 1000) { m /= 10; e++; }
                putu((unsigned)(m/100));
                PUTC('.'); d = m % 100; PUTC('0' + d/10); PUTC('0' + d%10);
                PUTC('e'); putu((unsigned)e); PUTC('x');
        }
#endif
}
static void print_stats(void) {
        unsigned long filled, pct10;
        GFX(GFX_MODE_40); PAPER(0); INK(8); CLS();
        /* center, each number at its own width (no shared-width pad:
           that left a hole before ci), one space between them */
        puts("center.....: ");
#ifdef F8P24
        putf_w(conf.cr, 6, num_pwidth(conf.cr)); PUTC(' ');
        putf_w(conf.ci, 6, num_pwidth(conf.ci));
#else
        { long scr = (long)(conf.cr * 1000000.0f);
          long sci = (long)(conf.ci * 1000000.0f);
          putf_scaled(scr, 6, num_pwidth_scaled(scr)); PUTC(' ');
          putf_scaled(sci, 6, num_pwidth_scaled(sci)); }
#endif
        puts(" i\r\n");
        puts("zoom.......: "); put_zoom(); puts("\r\n");
        puts("STRIPE.....: "); put_time32(conf.stats[MODE_STRIPE].time_ms); puts("\r\n");
        puts("  iter.....: "); putu32(conf.stats[MODE_STRIPE].n_iter); puts("\r\n");
        /* spared pixels as a percentage of the screen (n_filled is
           reset per view in reset_renderers(), so <= WIDTH*HEIGHT) */
        filled = conf.stats[MODE_STRIPE].n_filled;
        pct10 = filled * 1000UL / (unsigned long)(WIDTH * HEIGHT);
        if(pct10 > 1000UL) pct10 = 1000UL;
        puts("  spared...: "); putu32(pct10 / 10UL); PUTC('.');
        PUTC('0' + (int)(pct10 % 10UL)); PUTC('%'); puts("\r\n");
        puts("SAMPLE.....: "); put_time32(conf.stats[MODE_SAMPLE].time_ms); puts("\r\n");
        puts("  iter.....: "); putu32(conf.stats[MODE_SAMPLE].n_iter); puts("\r\n");
        puts("max-iter...: "); putu32(conf.max_iter); puts("\r\n");
        puts("auto-iter..: "); puts(conf.auto_iter ? "on" : "off"); puts("\r\n");
        /* current near_count over its trigger threshold (BUMP_ITER_THR) */
        puts("near-pix...: "); putu32(conf.near_count); PUTC('/');
        putu32(BUMP_ITER_THR); puts("\r\n");
}
/* Raccourcis clavier, puis ENTER pour lancer le dessin. Les autres
 * touches sont avalees (la touche de boot reste dans le tampon) :
 * le ENTER consomme ici ne basculera pas le mode stripe/sample. */
static void help_screen(void) {
        GFX(GFX_MODE_40); PAPER(0); INK(7); CURSOR(0); BORDER(0); CLS();
        puts("MANDELBROT - raccourcis\r\n"
             "\r\n"
             "Rendu:\r\n"
             "  ENTER    stripe/sample\r\n"
             "  STOP     zoom\r\n"
             "  A        auto-iter on/off\r\n"
             "  HOME,RAZ vue initiale\r\n"
             "  P/p     sens / autre sens (double = stop)\r\n"
             "\r\n"
             "Zoom:\r\n"
             "  FLECHES  deplacer centre\r\n"
             "  INS/DEL  taille cadre\r\n"
             "  ENTER    valider\r\n"
             "  STOP     reprendre\r\n"
             "  CTRL-C   quitter\r\n"
             "\r\n"
             "ENTER lance le dessin...");
        while(!(GETC()==13));
	GFX(GFX_MODE_BM16);
}
void main(int ac,  char **av) {
        int k;
        /* force le texte 40 colonnes: le mode laisse par le boot n'est
         * pas garanti (l'aide doit etre lisible, pas rendue en bitmap) */
        help_screen();
        init_gfx();
        conf.mode = MODE_STRIPE; conf.auto_iter = 1;   /* on by default (key A toggles) */
        conf.near_count = 0; conf.auto_trigger = 0; conf.last_key = 0;
        conf.stats[0].time_ms = 0; conf.stats[0].n_iter = 0; conf.stats[0].n_filled = 0;
        conf.stats[0].start_ms = 0; conf.stats[0].timing = 0;
        conf.stats[1].time_ms = 0; conf.stats[1].n_iter = 0; conf.stats[1].n_filled = 0;
        conf.stats[1].start_ms = 0; conf.stats[1].timing = 0;
        home(); CLS(); reset_renderers(); start_timing();
        for(;;) {
                int k;
                if(conf.mode==MODE_STRIPE) k = mandel_stripe();
                else k = mandel_sample();
                if(k==0) {
                        int act; pause_timing(); flash();
                        act = zoom(); if(!handle_zoom(act)) break; continue;
                }
                if(k<0) { auto_bump(); continue; }
                if(k==13) {
                        /* bascule de mode : l'etat de chaque rendu reste dans
                           sa struct (ss/sm), aucune reinitialisation :
                           a la re-entree, mandel_stripe()/mandel_sample()
                           reprennent exactement depuis la struct. */
                        pause_timing();
                        if(conf.mode==MODE_STRIPE) conf.mode = MODE_SAMPLE;
                        else conf.mode = MODE_STRIPE;
                        conf.near_count = 0; start_timing();
                } else if(k==2) {
                        int act; pause_timing();
                        act = zoom(); if(!handle_zoom(act)) break;
                } else if(k==30 || k==12) {
                        pause_timing(); home(); reset_renderers(); start_timing(); /* no CLS: full repaint */
                } else if(k==65 || k==97) {
                        conf.auto_iter = !conf.auto_iter; conf.near_count = 0;
                        flash();
                } else if(set_rot(k)) rot_key(k);
        }
        print_stats();
}
