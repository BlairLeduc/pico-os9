/* test_mc6809_oracle.c — the VM's CPUs held to XRoar's, instruction by
 * instruction (design.md §4.2). From pico-coco3, whose core this is.
 *
 * The core is compiled a second time with its memory traced
 * (traced_cpu.c) for the first two tests; `flat` runs the library itself.
 *
 * Both CPUs start from the same registers over the same memory: a
 * pattern hashed from a seed and the address, under the instruction's own
 * bytes. Each runs, and the two are compared on every register, the cycle
 * count (XRoar calls back once a bus cycle), every write in order, and the
 * reads: ours must be a subsequence of XRoar's, which has the dummy cycles
 * besides, so the core reads nothing the chip does not.
 *
 *   instructions  every opcode on each page, documented or not, 2048
 *                 trials each over random registers; an indexed opcode's
 *                 postbyte runs through all 256 values eight times, TFR's
 *                 and EXG's likewise
 *   chains        every opcode after two prefixes, in each of the four
 *                 orders, 64 trials each
 *   flat          a sample again with our core on the DAT's fast path over
 *                 a real 64 KB, memory compared whole
 *
 * What the VM does not do as the chip does (design.md §4.3), and how each
 * is held here:
 *
 *   SWI, SWI2, SWI3  go through the process's F$SSWI vectors rather than
 *                    $FFFA, $FFF4 and $FFF2. The vectors are loaded with
 *                    what memory has there, so the stacking, the masks and
 *                    the cycles are compared. The kernel's own path, a
 *                    vector of zero, is test_vm_trap's.
 *   HCF, an illegal  stop the process instead of locking or going through
 *   opcode, a        $FFF0. The trap must come exactly where the chip's
 *   division by 0    does, with the right reason and PC, and nothing
 *                    written; the chip's stacking is not compared.
 *   interrupts       no line is ever asserted in the VM, which takes
 *                    signals between slices (os9_vm_deliver_signal), so
 *                    pico-coco3's tests of them, of SYNC, CWAI, HALT and
 *                    RESET, are not carried over.
 *
 * Without XRoar's checkout this test is built as a skip; a skip is an
 * unverified CPU.
 *
 * Built a second time with ORACLE_HD6309 as test_hd6309_oracle: the
 * HD6309 against XRoar's hd6309.c, with W, V, MD and the hidden M besides,
 * MD's modes drawn at random so that every opcode runs in emulation and
 * native mode. A TFM runs to its end, a byte a step, over a W kept small.
 */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc6809.h"
#include "os9_vm.h"
#include "test_util.h"
#include "traced_cpu.h"
#include "xroar_cpu.h"

#if ORACLE_HD6309
#define CPU_STEP hd6309_step
#else
#define ORACLE_HD6309 0
#define CPU_STEP mc6809_step
#endif

/* ---- random numbers and the memory pattern --------------------------- */

static uint64_t rng_state = 0x6809C0C0DEADBEEFull;

static uint64_t mix(uint64_t z) {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static uint64_t rnd(void) {
    rng_state += 0x9E3779B97F4A7C15ull;
    return mix(rng_state);
}

/* Values that make flags interesting, given an eighth of the time. */
static const uint8_t special8[8] = { 0x00, 0x01, 0x7F, 0x80, 0x81, 0xFF, 0x99, 0x0F };

static uint8_t pattern(uint64_t h) {
    if (((h >> 8) & 7u) == 0) return special8[(h >> 11) & 7u];
    return (uint8_t)h;
}

static uint8_t rnd8(void) { return pattern(rnd()); }
static uint16_t rnd16(void) { return (uint16_t)((rnd8() << 8) | rnd8()); }

/* ---- memory: a pattern, the instruction's bytes, and logged writes ---- */

typedef struct { uint16_t a; uint8_t v; } access_t;

#define MAX_PRE    32
#define MAX_WRITES 64
#define MAX_READS  256

typedef struct {
    uint64_t seed;
    int      npre;
    access_t pre[MAX_PRE];
    int      nw, nr;
    access_t w[MAX_WRITES];
    uint16_t r[MAX_READS];
    bool     overflow;
} mem_t;

static uint8_t mem_base(const mem_t *mm, uint16_t a) {
    for (int i = mm->npre - 1; i >= 0; i--)
        if (mm->pre[i].a == a) return mm->pre[i].v;
    return pattern(mix(mm->seed ^ ((uint64_t)a * 0x9E3779B97F4A7C15ull)));
}

static uint8_t mem_read(mem_t *mm, uint16_t a) {
    if (mm->nr < MAX_READS) mm->r[mm->nr++] = a;
    else mm->overflow = true;
    for (int i = mm->nw - 1; i >= 0; i--)
        if (mm->w[i].a == a) return mm->w[i].v;
    return mem_base(mm, a);
}

static void mem_write(mem_t *mm, uint16_t a, uint8_t v) {
    if (mm->nw < MAX_WRITES) mm->w[mm->nw++] = (access_t){ a, v };
    else mm->overflow = true;
}

static void mem_start(mem_t *mm, uint64_t seed) {
    mm->seed = seed;
    mm->npre = mm->nw = mm->nr = 0;
    mm->overflow = false;
}

static void mem_pre(mem_t *mm, uint16_t a, uint8_t v) {
    if (mm->npre < MAX_PRE) mm->pre[mm->npre++] = (access_t){ a, v };
    else mm->overflow = true;
}

static mem_t ours_mem, theirs_mem;

uint8_t traced_read(uint16_t a) { return mem_read(&ours_mem, a); }
void traced_write(uint16_t a, uint8_t v) { mem_write(&ours_mem, a, v); }

static uint8_t xr_read(uint16_t a) { return mem_read(&theirs_mem, a); }
static void xr_write(uint16_t a, uint8_t v) { mem_write(&theirs_mem, a, v); }

/* ---- the two CPUs ---------------------------------------------------- */

static os9_vm_t ours;

/* Loaded after the instruction is placed, as the vectors may lie under it. */
static void ours_load(const xr_regs_t *r) {
    static const uint16_t swi[3] = { MC6809_VEC_SWI, MC6809_VEC_SWI2, MC6809_VEC_SWI3 };
    os9_vm_init(&ours, ORACLE_HD6309 ? OS9_VM_CPU_6309_NAT : OS9_VM_CPU_6809);
    mc6809_t *c = &ours.cpu;
    c->cc = r->cc; c->a = r->a; c->b = r->b; c->dp = r->dp;
    c->x = r->x; c->y = r->y; c->u = r->u; c->s = r->s; c->pc = r->pc;
    c->nmi_armed = r->nmi_armed;
    c->w = r->w; c->v = r->v; c->md = r->md; c->m = r->m;
    for (int i = 0; i < 3; i++)
        ours.swi_vec[i] = (uint16_t)((mem_base(&ours_mem, swi[i]) << 8) |
                                     mem_base(&ours_mem, (uint16_t)(swi[i] + 1u)));
}

static void ours_save(xr_regs_t *r) {
    const mc6809_t *c = &ours.cpu;
    *r = (xr_regs_t){ .cc = c->cc, .a = c->a, .b = c->b, .dp = c->dp, .x = c->x, .y = c->y,
                      .u = c->u, .s = c->s, .pc = c->pc, .nmi_armed = c->nmi_armed };
    if (ORACLE_HD6309) { r->w = c->w; r->v = c->v; r->md = c->md; r->m = c->m; }
}

static void random_regs(xr_regs_t *r) {
    r->cc = (uint8_t)rnd();
    r->a = rnd8(); r->b = rnd8(); r->dp = (uint8_t)rnd();
    r->x = rnd16(); r->y = rnd16(); r->u = rnd16(); r->s = rnd16();
    r->pc = (uint16_t)rnd();
    r->nmi_armed = (rnd() & 1u) != 0;
    r->w = r->v = 0;
    r->md = r->m = 0;
    if (ORACLE_HD6309) {
        r->w = rnd16(); r->v = rnd16();
        r->md = (uint8_t)(rnd() & 0xC3u);      /* D0, IL, FM, NM */
        r->m = rnd8();
    }
}

/* ---- comparison ------------------------------------------------------ */

static int failures;
static unsigned long compared;

static void print_regs(const char *who, const xr_regs_t *r, unsigned long cyc) {
    fprintf(stderr, "    %-6s CC=%02X A=%02X B=%02X DP=%02X X=%04X Y=%04X U=%04X S=%04X PC=%04X armed=%d cycles=%lu\n",
            who, r->cc, r->a, r->b, r->dp, r->x, r->y, r->u, r->s, r->pc, r->nmi_armed, cyc);
    if (ORACLE_HD6309)
        fprintf(stderr, "           W=%04X V=%04X MD=%02X M=%02X\n", r->w, r->v, r->md, r->m);
}

static void print_bytes(const mem_t *mm) {
    fprintf(stderr, "    bytes:");
    for (int i = 0; i < mm->npre; i++) fprintf(stderr, " $%04X=%02X", mm->pre[i].a, mm->pre[i].v);
    fprintf(stderr, "\n");
}

static bool regs_equal(const xr_regs_t *a, const xr_regs_t *b) {
    return a->cc == b->cc && a->a == b->a && a->b == b->b && a->dp == b->dp &&
           a->x == b->x && a->y == b->y && a->u == b->u && a->s == b->s &&
           a->pc == b->pc && a->nmi_armed == b->nmi_armed &&
           a->w == b->w && a->v == b->v && a->md == b->md && a->m == b->m;
}

/* XRoar 1.13's MULD sets N where it means Z when D is zero (hd6309.c,
 * "REG_CC |= CC_N"): N comes from D, so the flag that is meant is Z, as
 * hoglet67 measured. The core sets Z; XRoar's answer is corrected here. */
static void xroar_fixup(uint16_t op, xr_regs_t *t) {
    if (!ORACLE_HD6309) return;
    if ((op == 0x118F || op == 0x119F || op == 0x11AF || op == 0x11BF) && t->a == 0 && t->b == 0)
        t->cc = (uint8_t)((t->cc & ~MC6809_CC_N) | MC6809_CC_Z);
}

/* Our reads, in order, must appear in XRoar's, in order. */
static bool reads_within(const mem_t *ours_m, const mem_t *theirs_m) {
    int j = 0;
    for (int i = 0; i < ours_m->nr; i++) {
        while (j < theirs_m->nr && theirs_m->r[j] != ours_m->r[i]) j++;
        if (j == theirs_m->nr) return false;
        j++;
    }
    return true;
}

static bool writes_equal(const mem_t *a, const mem_t *b) {
    if (a->nw != b->nw) return false;
    for (int i = 0; i < a->nw; i++)
        if (a->w[i].a != b->w[i].a || a->w[i].v != b->w[i].v) return false;
    return true;
}

/* Compare one trial; report the first few failures in full. */
static bool compare(const char *what, const xr_regs_t *start,
                    const xr_regs_t *o, unsigned long ocyc,
                    const xr_regs_t *t, unsigned long tcyc, bool check_memory) {
    compared++;
    const char *why = NULL;
    if (ours_mem.overflow || theirs_mem.overflow) why = "access log overflow";
    else if (!regs_equal(o, t))                   why = "registers";
    else if (ocyc != tcyc)                        why = "cycles";
    else if (check_memory && !writes_equal(&ours_mem, &theirs_mem)) why = "writes";
    else if (check_memory && !reads_within(&ours_mem, &theirs_mem)) why = "a read XRoar does not make";
    if (!why) return true;

    if (++failures <= 12) {
        fprintf(stderr, "FAIL %s: %s\n", what, why);
        print_bytes(&ours_mem);
        print_regs("start", start, 0);
        print_regs("ours", o, ocyc);
        print_regs("xroar", t, tcyc);
        fprintf(stderr, "    writes ours:");
        for (int i = 0; i < ours_mem.nw; i++) fprintf(stderr, " $%04X=%02X", ours_mem.w[i].a, ours_mem.w[i].v);
        fprintf(stderr, "\n    writes xroar:");
        for (int i = 0; i < theirs_mem.nw; i++) fprintf(stderr, " $%04X=%02X", theirs_mem.w[i].a, theirs_mem.w[i].v);
        fprintf(stderr, "\n    reads ours:");
        for (int i = 0; i < ours_mem.nr; i++) fprintf(stderr, " $%04X", ours_mem.r[i]);
        fprintf(stderr, "\n");
    }
    return false;
}

static void both_pre(uint16_t a, uint8_t v) {
    mem_pre(&ours_mem, a, v);
    mem_pre(&theirs_mem, a, v);
}

static void both_start(uint64_t seed) {
    mem_start(&ours_mem, seed);
    mem_start(&theirs_mem, seed);
}

/* After loading, before running, the logs hold only the run's accesses. */
static void clear_logs(void) {
    ours_mem.nw = ours_mem.nr = 0;
    theirs_mem.nw = theirs_mem.nr = 0;
}

/* ---- instructions ---------------------------------------------------- */

static bool is_tfm(uint16_t op) { return ORACLE_HD6309 && op >= 0x1138 && op <= 0x113B; }

/* OIM, AIM, EIM and TIM: the immediate byte, then the postbyte. */
static bool imm_first(uint16_t op) {
    return ORACLE_HD6309 && (op == 0x61 || op == 0x62 || op == 0x65 || op == 0x6B);
}

static bool has_indexed(uint16_t op) {
    uint8_t lo = (uint8_t)op;
    if ((op >> 8) == 0 && lo >= 0x30 && lo <= 0x33) return true;
    uint8_t hi = lo & 0xF0u;
    return hi == 0xA0u || hi == 0xE0u || hi == 0x60u;
}

/* What test_instructions enumerates on each page: every byte but the
 * prefixes, which chain (test_chains), and SYNC and CWAI (test_waits). */
static bool enumerated(uint8_t lo) {
    return lo != 0x10 && lo != 0x11 && lo != 0x13 && lo != 0x3C;
}

static bool has_regpair(uint16_t op) {
    if (ORACLE_HD6309 && op >= 0x1030 && op <= 0x1037) return true;   /* ADDR ... CMPR */
    if (ORACLE_HD6309 && op >= 0x1130 && op <= 0x113B) return true;   /* bit ops, TFM */
    return op == 0x1E || op == 0x1F;
}

/* Place the instruction at PC: prefix, opcode, and a chosen postbyte. */
static void place(uint16_t pc, uint16_t op, int postbyte) {
    uint16_t a = pc;
    if (op >> 8) both_pre(a++, (uint8_t)(op >> 8));
    both_pre(a++, (uint8_t)op);
    if (imm_first(op)) both_pre(a++, rnd8());
    if (postbyte >= 0) both_pre(a, (uint8_t)postbyte);
}

/* DIVD and DIVQ. */
static bool is_div(uint16_t op) {
    uint8_t lo = (uint8_t)op;
    return ORACLE_HD6309 && (op >> 8) == 0x11 && (lo & 0xC0u) == 0x80u &&
           ((lo & 0x0Fu) == 0x0Du || (lo & 0x0Fu) == 0x0Eu);
}

typedef uint32_t (*step_fn)(os9_vm_t *vm);

/* One instruction, with all of a TFM's bytes. */
static unsigned long run_ours(step_fn step) {
    uint64_t before = ours.cpu.cycles;
    step(&ours);
    while (ours.cpu.wait == HD6309_TFM) step(&ours);
    return (unsigned long)(ours.cpu.cycles - before);
}

/* SWI2 or SWI3's or SWI's frame over the vectors, which the VM has read
 * already and the chip has not; or a vector of zero, which is the kernel's
 * (design.md §4.3). Not a trial. */
static bool swi_unlike(uint16_t op, const xr_regs_t *r) {
    if ((uint8_t)op != 0x3F) return false;
    for (int i = 0; i < 3; i++)
        if (ours.swi_vec[i] == 0) return true;
    return (uint16_t)(r->s - 0xFFF2u) < 14u + 14u;
}

/* ---- traps ----------------------------------------------------------- */

static int trapped;

/* Whether XRoar went through $FFF0, its two bytes read together. */
static bool xroar_trapped(void) {
    for (int i = 0; i + 1 < theirs_mem.nr; i++)
        if (theirs_mem.r[i] == HD6309_VEC_TRAP && theirs_mem.r[i + 1] == HD6309_VEC_TRAP + 1u) return true;
    return false;
}

/* The VM stopped the process: true, and checked, if it did. Where it did
 * not and the chip did, the registers differ and compare() says so. */
static bool check_trap(const char *what, uint16_t op, uint16_t pc) {
    if (ours.stop_reason == OS9_VM_STOP_SLICE) return false;
    trapped++;
    const char *why = NULL;
    uint8_t lo = (uint8_t)op;
    os9_vm_stop_t want = is_div(op) ? OS9_VM_STOP_TRAP_DIV0 : OS9_VM_STOP_TRAP_ILL;
    if (ORACLE_HD6309 ? !xroar_trapped() : !(lo == 0x14 || lo == 0x15 || lo == 0xCD))
        why = "a trap where the chip has none";
    else if (ours.stop_reason != want) why = "the wrong reason";
    else if (ours.fault_pc != pc)      why = "the wrong PC";
    else if (ours_mem.nw != 0)         why = "a write before the trap";
    if (why && ++failures <= 12)
        fprintf(stderr, "FAIL %s: %s (reason %d, PC $%04X, at $%04X)\n",
                what, why, (int)ours.stop_reason, ours.fault_pc, pc);
    return true;
}

#define TRIALS_PER_OP 2048

static int per_op_failures[3][256];

static void test_instructions(void) {
    int ops = 0;
    for (int page = 0; page < 3; page++) {
        for (int lo = 0; lo < 256; lo++) {
            uint16_t op = (uint16_t)((page == 0 ? 0 : page == 1 ? 0x1000 : 0x1100) | lo);
            if (!enumerated((uint8_t)lo)) continue;
            ops++;
            for (int t = 0; t < TRIALS_PER_OP; t++) {
                xr_regs_t start, o, th;
                random_regs(&start);
                if (is_tfm(op)) start.w &= 0x3Fu;
                both_start(rnd());
                int pb = (has_indexed(op) || has_regpair(op)) ? (t & 0xFF) : -1;
                place(start.pc, op, pb);

                ours_load(&start);
                if (swi_unlike(op, &start)) continue;
                xr_load(&start, false, false, false);
                clear_logs();

                unsigned long ocyc = run_ours(traced_step);
                unsigned long tcyc = xr_run(400, true);
                ours_save(&o);
                xr_save(&th);
                xroar_fixup(op, &th);

                char what[48];
                snprintf(what, sizeof what, "op $%04X postbyte %d trial %d", op, pb, t);
                if (check_trap(what, op, start.pc)) continue;
                if (!compare(what, &start, &o, ocyc, &th, tcyc, true))
                    per_op_failures[page][lo]++;
            }
        }
    }
    printf("instructions: %d opcodes, %d trials each\n", ops, TRIALS_PER_OP);
    for (int page = 0; page < 3; page++)
        for (int lo = 0; lo < 256; lo++)
            if (per_op_failures[page][lo])
                fprintf(stderr, "  $%s%02X: %d of %d trials differ\n",
                        page == 0 ? "" : page == 1 ? "10" : "11", lo,
                        per_op_failures[page][lo], TRIALS_PER_OP);
}

/* ---- prefixes chained ------------------------------------------------ */

/* Two prefixes, then an opcode: the first chose the page, the second is
 * a cycle (CoCo3 D12). */
static void test_chains(void) {
    static const uint8_t pre[4][2] = { { 0x10, 0x10 }, { 0x10, 0x11 }, { 0x11, 0x10 }, { 0x11, 0x11 } };
    int n = 0;
    for (int k = 0; k < 4; k++) {
        for (int lo = 0; lo < 256; lo++) {
            if (!enumerated((uint8_t)lo)) continue;
            for (int t = 0; t < 64; t++) {
                xr_regs_t start, o, th;
                random_regs(&start);
                start.w &= 0x3Fu;                       /* a TFM kept short */
                both_start(rnd());
                both_pre(start.pc, pre[k][0]);
                both_pre((uint16_t)(start.pc + 1u), pre[k][1]);
                both_pre((uint16_t)(start.pc + 2u), (uint8_t)lo);
                both_pre((uint16_t)(start.pc + 3u), (uint8_t)rnd());

                ours_load(&start);
                if (swi_unlike((uint16_t)lo, &start)) continue;
                xr_load(&start, false, false, false);
                clear_logs();

                unsigned long ocyc = run_ours(traced_step);
                unsigned long tcyc = xr_run(400, true);
                ours_save(&o);
                xr_save(&th);
                xroar_fixup((uint16_t)(pre[k][0] << 8 | lo), &th);

                char what[48];
                snprintf(what, sizeof what, "chain $%02X%02X%02X trial %d", pre[k][0], pre[k][1], lo, t);
                n++;
                if (check_trap(what, (uint16_t)(pre[k][0] << 8 | lo), start.pc)) continue;
                (void)compare(what, &start, &o, ocyc, &th, tcyc, true);
            }
        }
    }
    printf("chains: %d trials\n", n);
}

/* ---- the fast path, over a real 64 KB -------------------------------- */

static uint8_t flat[65536], flat_expect[65536], flat_base[65536];
#define FLAT_SEED 0xF1A7F1A7F1A7F1A7ull

static void map_flat(void) {
    for (unsigned slot = 0; slot < OS9_DAT_SLOTS; slot++)
        os9_vm_map_slot(&ours, slot, (uint16_t)slot, &flat[slot * OS9_BLOCK_SIZE], OS9_DAT_PROT_RW);
}

static void test_flat(void) {
    int n = 0;
    both_start(FLAT_SEED);
    for (unsigned a = 0; a < 65536u; a++) flat_base[a] = mem_base(&theirs_mem, (uint16_t)a);
    for (int page = 0; page < 3; page++) {
        for (int lo = 0; lo < 256; lo++) {
            uint16_t op = (uint16_t)((page == 0 ? 0 : page == 1 ? 0x1000 : 0x1100) | lo);
            if (!enumerated((uint8_t)lo)) continue;
            for (int t = 0; t < 32; t++) {
                xr_regs_t start, o, th;
                random_regs(&start);
                if (is_tfm(op)) start.w &= 0x3Fu;
                both_start(FLAT_SEED);
                int pb = (has_indexed(op) || has_regpair(op)) ? (int)(rnd() & 0xFF) : -1;
                place(start.pc, op, pb);
                memcpy(flat, flat_base, sizeof flat);
                for (int i = 0; i < theirs_mem.npre; i++) flat[theirs_mem.pre[i].a] = theirs_mem.pre[i].v;

                ours_load(&start);
                if (swi_unlike(op, &start)) continue;
                map_flat();
                xr_load(&start, false, false, false);
                clear_logs();
                memcpy(flat_expect, flat, sizeof flat);

                unsigned long ocyc = run_ours(CPU_STEP);
                unsigned long tcyc = xr_run(400, true);
                ours_save(&o);
                xr_save(&th);
                xroar_fixup(op, &th);
                for (int i = 0; i < theirs_mem.nw; i++) flat_expect[theirs_mem.w[i].a] = theirs_mem.w[i].v;

                char what[48];
                snprintf(what, sizeof what, "flat op $%04X trial %d", op, t);
                n++;
                if (check_trap(what, op, start.pc)) continue;
                if (compare(what, &start, &o, ocyc, &th, tcyc, false) &&
                    memcmp(flat, flat_expect, sizeof flat) != 0) {
                    if (++failures <= 12) fprintf(stderr, "FAIL %s: memory differs\n", what);
                }
            }
        }
    }
    printf("flat: %d trials on the fast path\n", n);
}

int main(void) {
    xr_hooks_t h = { xr_read, xr_write, NULL, NULL };
    xr_open(&h);

    test_instructions();
    test_chains();
    test_flat();

    printf("%d traps, each where XRoar traps\n", trapped);
    CHECK(trapped > 0, "no trial trapped: the traps went unchecked");
    printf("%lu comparisons\n", compared);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("ok\n");
    return 0;
}
