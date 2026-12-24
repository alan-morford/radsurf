//
//  m3_jit.c
//
//  NetSurf: a one-pass translator from WebAssembly to ARM (ARMv7, A32) code.
//
//  An interpreter spends its time between the operations.  That shows most in
//  code made of many tiny functions, where it is ten times slower than this.
//
//  - Integer code only.  A function with anything else in it (floating point,
//    several results, tables of branches that carry a value, ...) is refused
//    and stays with the interpreter; either kind calls the other.
//  - The frame is laid out as the interpreter's (results, arguments, locals,
//    8 bytes each, on the runtime's stack), then the operands.  An operand
//    stays in a register or unevaluated (a constant, a local) while it can.
//    Where control flow joins they are all in the frame.
//  - r4 frame, r5 M3MemoryHeader, r6-r11 the most used i32 locals, r0-r3
//    operands, ip and lr scratch.  A result is returned in r0 (r1).
//  - Every memory access is checked against the memory's length.
//  - The code pages are writable while something is written, and only then.
//
//  The function was validated before (CompileFunction), which this relies on.
//

#include "m3_jit.h"

bool m3_jitDisabled = false;
u32  m3_jitDone, m3_jitRefused;

#if defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH >= 7 && defined(__linux__) && d_m3Use32BitSlots

#include <sys/mman.h>
#include "m3_exec_defs.h"
#include "m3_exception.h"
#include "m3_compile.h"
#include "m3_validate.h"

#define JIT_BYTES       (6 * 1024 * 1024)   // address space, not memory
#define JIT_POLL        20000               // loop turns and calls between two m3_Yield
#define LEAF_MARGIN     1024                // stack a leaf may use unchecked
#define STUB_WORDS      4

enum { R0, R1, R2, R3, FP, MEM, L0, IP = 12, SP = 13, LR = 14, PC = 15 };
enum { EQ, NE, HS, LO, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };
enum { AND, EOR, SUB, RSB, ADD, ADC, SBC, RSC, TST, TEQ, CMP, CMN, ORR, MOV, BIC, MVN };
#define NLREG 6

typedef struct M3Jit {
    IM3Module module;
    u8*       mem;
    u32       used;
    u32       nfunc;
    u32       trapSp;           // sp of the innermost entry from the interpreter
    i32       poll;
    u8*       state;            // per function: 0 not tried, 1 native, 2 refused
    u32*      entry;            // per function: its code
    const void* (*pcs)[3];      // per function: what the interpreter runs
    // common code
    u32 stubs, tEnter, tLazy, tInterp, tPoll, tTrap, tOob, tDiv0, tOvf, tUnreach, tStack;
} M3Jit;

typedef struct { u8 k; u32 v; } Half;               // one 32-bit half of a value
enum { HC, HR, HM, HL };                            // constant, register, frame offset, local
typedef struct { Half h[2]; bool w; } Ent;          // w: 64 bits

typedef struct {
    u8   op;                    // 0x02 block, 0x03 loop, 0x04 if, 0 function
    u8   type;                  // 0x40 none, 0x7f i32, 0x7e i64
    bool dead, elseSeen;
    int  height;
    u32  start;                 // loop: its first instruction
    int  fix;                   // branches to its end
    u32  elseFix;
} Ctl;

typedef struct { u32 at; int next; bool abs; } Fix;
typedef struct { bool w; u8 reg; u32 off; u32 uses; } Loc;

#define ENTRY    13             // words left for the checks at a function's start
#define MAXSTACK 1000
#define MAXCTL   400
#define MAXFIX   6000

typedef struct {
    M3Jit*  j;
    IM3Module m;
    u32*    code;               // where the function starts
    u32     n, cap;             // words
    bool    bad;
    u32     cond;               // condition of the instructions written
    u32     minMem;
    Ent     st[MAXSTACK];
    int     sp, maxSp;
    u8      refs[4];
    Loc*    loc;
    u32     nloc, base, nret;
    Ctl     ctl[MAXCTL];
    int     nctl;
    Fix     fix[MAXFIX];
    int     nfix;
    bytes_t p, end;
    int     fused;              // condition left by a comparison, or -1
    const Ent* args;            // inlining: what the locals are
    bool    leaf;
} J;

// ---------------------------------------------------------------- instructions

static void W (J* j, u32 w)
{
    if (j->n >= j->cap) {
        j->bad = true;
        j->n = 0;
    }
    j->code[j->n++] = w;
}
#define C(j) ((j)->cond << 28)

static int Enc (u32 v)          // an instruction's 8-bit rotated constant, or -1
{
    for (u32 r = 0; r < 16; r++) {
        u32 x = r ? (v << (2 * r)) | (v >> (32 - 2 * r)) : v;
        if (x < 256) {
            return (int)(r << 8 | x);
        }
    }
    return -1;
}
static void DpR (J* j, u32 op, u32 s, u32 rd, u32 rn, u32 rm) { W(j, C(j) | op << 21 | s << 20 | rn << 16 | rd << 12 | rm); }
static void DpI (J* j, u32 op, u32 s, u32 rd, u32 rn, u32 e)  { W(j, C(j) | 1u << 25 | op << 21 | s << 20 | rn << 16 | rd << 12 | e); }
enum { LSL, LSR, ASR, ROR };
static void ShI (J* j, u32 rd, u32 rm, u32 t, u32 k)          // k: 0..31 (LSL), 1..31
{
    W(j, C(j) | MOV << 21 | rd << 12 | k << 7 | t << 5 | rm);
}
static void MovR (J* j, u32 rd, u32 rm)
{
    if (rd != rm) {
        DpR(j, MOV, 0, rd, 0, rm);
    }
}
static void MovI (J* j, u32 rd, u32 v)
{
    int e = Enc(v);
    if (e >= 0) {
        DpI(j, MOV, 0, rd, 0, e);
    } else if ((e = Enc(~v)) >= 0) {
        DpI(j, MVN, 0, rd, 0, e);
    } else {
        W(j, C(j) | 0x03000000 | (v >> 12 & 15) << 16 | rd << 12 | (v & 0xfff));
        if (v >> 16) {
            W(j, C(j) | 0x03400000 | (v >> 28) << 16 | rd << 12 | (v >> 16 & 0xfff));
        }
    }
}
static void AddI (J* j, u32 rd, u32 rn, u32 v, bool sub)      // no flags
{
    if (v == 0) {
        MovR(j, rd, rn);
        return;
    }
    while (v) {
        u32 s = (u32)__builtin_ctz(v) & ~1u;
        u32 part = v & (0xffu << s);
        DpI(j, sub ? SUB : ADD, 0, rd, rn, (u32)Enc(part));
        v &= ~part;
        rn = rd;
    }
}
static void Mem (J* j, u32 op, u32 rd, u32 rn, u32 off)       // op: 0x05900000 ldr, 0x05800000 str...
{
    if (off >= 4096) {          // (a frame of more than 4 kB)
        j->bad = true;
        return;
    }
    W(j, C(j) | op | rn << 16 | rd << 12 | off);
}
#define LDR 0x05900000
#define STR 0x05800000
static u32 Here (J* j) { return (u32)(j->code + j->n); }
static void BranchTo (J* j, u32 cc, bool link, u32 target)
{
    i32 d = (i32)(target - Here(j) - 8) >> 2;
    W(j, cc << 28 | (link ? 0x0b000000 : 0x0a000000) | ((u32)d & 0xffffff));
}
static void CallC (J* j, void* f)                             // uses ip
{
    MovI(j, IP, (u32)f);
    W(j, 0xe12fff3c);           // blx ip
}

// ------------------------------------------------------------------- operands

static u32 Home (J* j, int i) { return j->base + (u32)i * 8; }
static void Release (J* j, Half* h) { if (h->k == HR && h->v < 4) j->refs[h->v]--; }
static void ReleaseE (J* j, Ent* e) { Release(j, &e->h[0]); if (e->w) Release(j, &e->h[1]); }
static void Retain (J* j, const Half* h) { if (h->k == HR && h->v < 4) j->refs[h->v]++; }

// the register a half is in, loaded into scratch if it is not in one
static u32 In (J* j, const Half* h, u32 scratch)
{
    switch (h->k) {
    case HR: return h->v;
    case HC: MovI(j, scratch, h->v); break;
    case HM: Mem(j, LDR, scratch, FP, h->v); break;
    case HL: {
        Loc* l = &j->loc[h->v >> 1];
        if (l->reg) {
            return l->reg;
        }
        Mem(j, LDR, scratch, FP, l->off + 4 * (h->v & 1));
        break;
    }
    }
    return scratch;
}
static void Into (J* j, u32 rd, const Half* h) { MovR(j, rd, In(j, h, rd)); }

// a half to the frame (its reference stays); uses lr
static void ToFrame (J* j, const Half* h, u32 off)
{
    if (h->k == HM && h->v == off) {
        return;
    }
    Mem(j, STR, In(j, h, LR), FP, off);
}
static void Spill (J* j, int i, bool all)
{
    Ent* e = &j->st[i];
    for (int k = 0; k <= (e->w ? 1 : 0); k++) {
        u32 off = Home(j, i) + 4 * (u32)k;
        if (e->h[k].k == HR || all) {
            ToFrame(j, &e->h[k], off);
            Release(j, &e->h[k]);
            e->h[k].k = HM;
            e->h[k].v = off;
        }
    }
}
static void SpillAll (J* j, int upTo, bool all)
{
    for (int i = 0; i < upTo; i++) {
        Spill(j, i, all);
    }
}
static u32 NewReg (J* j)
{
    for (int i = -1; i < j->sp; i++) {
        if (i >= 0) {
            Spill(j, i, false);
        }
        for (u32 r = 0; r < 4; r++) {
            if (j->refs[r] == 0) {
                j->refs[r] = 1;
                return r;
            }
        }
    }
    j->bad = true;              // (rare: left to the interpreter)
    j->refs[0]++;
    return 0;
}
// a register for a result made from a and b, theirs when nobody else has it.
// The reference moves: the half given up is marked as a constant.
static u32 Dest (J* j, Half* a, Half* b)
{
    for (int turn = 0; turn < 2; turn++) {
        for (int k = 0; k < 2; k++) {
            Half* h = k ? b : a;
            if (h && h->k == HR && h->v < 4 && j->refs[h->v] == 1) {
                u32 r = h->v;
                h->k = HC;
                return r;
            }
        }
        for (u32 r = 0; r < 4 && turn == 0; r++) {
            if (j->refs[r] == 0) {
                j->refs[r] = 1;
                return r;
            }
        }
        if (turn == 0) {        // those on the stack go to the frame
            for (int i = 0; i < j->sp; i++) {
                Spill(j, i, false);
            }
        }
    }
    return NewReg(j);
}
static void Room (J* j)         // a free register, by way of lr
{
    if (j->refs[0] && j->refs[1] && j->refs[2] && j->refs[3]) {
        SpillAll(j, j->sp, false);
    }
}
static void Room2 (J* j)        // the stack holds no more than two
{
    u32 held = 0;
    for (int i = 0; i < j->sp; i++) {
        for (int k = 0; k <= (j->st[i].w ? 1 : 0); k++) {
            if (j->st[i].h[k].k == HR) {
                held |= 1u << j->st[i].h[k].v;
            }
        }
    }
    if (__builtin_popcount(held) > 2) {
        SpillAll(j, j->sp, false);
    }
}
static Ent* Push (J* j, bool w)
{
    if (j->sp >= MAXSTACK - 1) {
        j->bad = true;
        j->sp = 0;
    }
    Ent* e = &j->st[j->sp++];
    if (j->sp > j->maxSp) {
        j->maxSp = j->sp;
    }
    e->w = w;
    return e;
}
static void PushR (J* j, u32 r) { Ent* e = Push(j, false); e->h[0].k = HR; e->h[0].v = r; }
static void PushRR (J* j, u32 lo, u32 hi) { Ent* e = Push(j, true); e->h[0].k = e->h[1].k = HR; e->h[0].v = lo; e->h[1].v = hi; }
static void PushC (J* j, u32 v) { Ent* e = Push(j, false); e->h[0].k = HC; e->h[0].v = v; }
// what is in the frame must be in its own place there
static void Own (J* j, Half* h, u32 half)
{
    if (h->k == HM && h->v != Home(j, j->sp) + 4 * half) {
        u32 r = NewReg(j);
        Mem(j, LDR, r, FP, h->v);
        h->k = HR;
        h->v = r;
    }
}
static void PushH (J* j, Half lo) { Own(j, &lo, 0); Push(j, false)->h[0] = lo; }
static void PushHH (J* j, Half lo, Half hi)
{
    Own(j, &lo, 0);
    Own(j, &hi, 1);
    Ent* e = Push(j, true);
    e->h[0] = lo;
    e->h[1] = hi;
}
static Ent Pop (J* j)
{
    if (j->sp <= 0) {
        j->bad = true;
        j->sp = 1;
    }
    return j->st[--j->sp];
}
// make sure of a register that may be kept (an operand's, or a local's)
static u32 Reg (J* j, Half* h)
{
    if (h->k == HR) {
        return h->v;
    }
    if (h->k == HL && j->loc[h->v >> 1].reg) {
        return j->loc[h->v >> 1].reg;
    }
    u32 r = NewReg(j);
    Into(j, r, h);
    h->k = HR;
    h->v = r;
    return r;
}

// ------------------------------------------------------------ 32-bit operations

// rd = a op b (one half); b may be a constant.  s: set the flags
static void Op2 (J* j, u32 op, u32 s, u32 rd, const Half* a, const Half* b)
{
    if (b->k == HC) {
        int e = Enc(b->v);
        if (e < 0 && !s && op == ADD && (e = Enc(0 - b->v)) >= 0) op = SUB;
        else if (e < 0 && !s && op == SUB && (e = Enc(0 - b->v)) >= 0) op = ADD;
        else if (e < 0 && op == AND && (e = Enc(~b->v)) >= 0) op = BIC;
        else if (e < 0 && op == CMP && (e = Enc(0 - b->v)) >= 0 && b->v) op = CMN;
        if (e >= 0) {
            DpI(j, op, s, rd, In(j, a, IP), (u32)e);
            return;
        }
    }
    u32 rn = In(j, a, IP);
    DpR(j, op, s, rd, rn, In(j, b, LR));
}

static u32 Fold (u32 op, u32 x, u32 y)
{
    switch (op) {
    case 0x6a: return x + y;
    case 0x6b: return x - y;
    case 0x6c: return x * y;
    case 0x71: return x & y;
    case 0x72: return x | y;
    case 0x73: return x ^ y;
    case 0x74: return x << (y & 31);
    case 0x75: return (u32)((i32)x >> (y & 31));
    case 0x76: return x >> (y & 31);
    case 0x77: return (y & 31) ? x << (y & 31) | x >> (32 - (y & 31)) : x;
    default:   return (y & 31) ? x >> (y & 31) | x << (32 - (y & 31)) : x;
    }
}

// one half of a logic operation, giving the half it leaves
static Half Logic (J* j, u32 op, Half a, Half b)
{
    Half r;
    if (a.k == HC) {
        Half t = a;
        a = b;
        b = t;
    }
    if (a.k == HC) {
        r.k = HC;
        r.v = op == AND ? a.v & b.v : op == ORR ? a.v | b.v : a.v ^ b.v;
        return r;
    }
    if (b.k == HC) {
        if ((op == AND && b.v == 0) || (op == ORR && b.v == ~0u)) {
            Release(j, &a);
            return b;
        }
        if ((op == AND && b.v == ~0u) || (op != AND && b.v == 0)) {
            return a;
        }
    }
    Half x = a, y = b;
    r.v = Dest(j, &a, &b);
    r.k = HR;
    Op2(j, op, 0, r.v, &x, &y);
    Release(j, &a);
    Release(j, &b);
    return r;
}

static void Shift (J* j, u32 op, Ent a, Ent b)      // 0x74..0x78
{
    static const u8 kind[] = { LSL, ASR, LSR, ROR, ROR };
    u32 t = kind[op - 0x74];
    if (b.h[0].k == HC) {
        u32 k = b.h[0].v & 31;
        if (op == 0x77) {
            k = (32 - k) & 31;
        }
        if (k == 0) {
            PushH(j, a.h[0]);
            return;
        }
        u32 rn = In(j, &a.h[0], IP);
        u32 rd = Dest(j, &a.h[0], NULL);
        ShI(j, rd, rn, t, k);
        ReleaseE(j, &a);
        PushR(j, rd);
        return;
    }
    Room(j);
    u32 rs = In(j, &b.h[0], LR);
    if (op == 0x77) {
        DpI(j, RSB, 0, LR, rs, 0);
        rs = LR;
    }
    DpI(j, AND, 0, LR, rs, 31);
    u32 rn = In(j, &a.h[0], IP);
    u32 rd = Dest(j, &a.h[0], &b.h[0]);      // (without a spill: see Room)
    W(j, C(j) | MOV << 21 | rd << 12 | LR << 8 | t << 5 | 1 << 4 | rn);
    ReleaseE(j, &a);
    ReleaseE(j, &b);
    PushR(j, rd);
}

// n / d or n % d for a constant d > 0, unsigned
static void DivConst (J* j, Ent a, u32 d, bool rem)
{
    if ((d & (d - 1)) == 0) {
        u32 k = (u32)__builtin_ctz(d);
        if (k == 0) {
            if (rem) {
                ReleaseE(j, &a);
                PushC(j, 0);
            } else {
                PushH(j, a.h[0]);
            }
            return;
        }
        if (rem) {
            Half m = { HC, d - 1 };
            PushH(j, Logic(j, AND, a.h[0], m));
            return;
        }
        u32 rn = In(j, &a.h[0], IP);
        u32 rd = Dest(j, &a.h[0], NULL);
        ShI(j, rd, rn, LSR, k);
        ReleaseE(j, &a);
        PushR(j, rd);
        return;
    }
    // Hacker's Delight: multiply by the reciprocal
    u32 p = 31, nc = ~0u - (0u - d) % d, q1 = 0x80000000u / nc, r1 = 0x80000000u - q1 * nc;
    u32 q2 = 0x7fffffffu / d, r2 = 0x7fffffffu - q2 * d, delta;
    bool add = false;
    do {
        p++;
        if (r1 >= nc - r1) { q1 = 2 * q1 + 1; r1 = 2 * r1 - nc; } else { q1 = 2 * q1; r1 = 2 * r1; }
        if (r2 + 1 >= d - r2) {
            if (q2 >= 0x7fffffffu) add = true;
            q2 = 2 * q2 + 1; r2 = 2 * r2 + 1 - d;
        } else {
            if (q2 >= 0x80000000u) add = true;
            q2 = 2 * q2; r2 = 2 * r2 + 1;
        }
        delta = d - 1 - r2;
    } while (p < 64 && (q1 < delta || (q1 == delta && r1 == 0)));
    u32 s = p - 32;
    Half* h = &a.h[0];
    u32 n = Reg(j, h);
    Half keep = *h;
    u32 rd = Dest(j, h, NULL);
    MovI(j, IP, q2 + 1);
    W(j, 0xe0800090 | LR << 16 | IP << 12 | IP << 8 | n);       // umull ip, lr, n, ip
    if (add) {
        DpR(j, SUB, 0, IP, n, LR);
        W(j, C(j) | ADD << 21 | LR << 16 | LR << 12 | 1 << 7 | LSR << 5 | IP);
        s--;
    }
    u32 q = rem ? LR : rd;
    if (s) {
        ShI(j, q, LR, LSR, s);
    } else {
        MovR(j, q, LR);
    }
    if (rem) {
        MovI(j, IP, d);
        W(j, 0xe0600090 | rd << 16 | n << 12 | IP << 8 | LR);   // mls rd, lr, ip, n
    }
    (void)keep;
    ReleaseE(j, &a);
    PushR(j, rd);
}

// ------------------------------------------------------------------ C helpers

static u64 Num (u32 op, u64 a, u64 b, const char** trap)
{
    u32 x = (u32)a, y = (u32)b;
    switch (op) {
    case 0x69: return (u32)__builtin_popcount(x);
    case 0x6d:
        if (y == 0) goto zero;
        if (x == 0x80000000u && y == ~0u) goto over;
        return (u32)((i32)x / (i32)y);
    case 0x6e: if (y == 0) goto zero; return x / y;
    case 0x6f: if (y == 0) goto zero; return y == ~0u ? 0 : (u32)((i32)x % (i32)y);
    case 0x70: if (y == 0) goto zero; return x % y;
    case 0x79: return a ? (u64)__builtin_clzll(a) : 64;
    case 0x7a: return a ? (u64)__builtin_ctzll(a) : 64;
    case 0x7b: return (u64)__builtin_popcountll(a);
    case 0x7f:
        if (b == 0) goto zero;
        if (a == 0x8000000000000000ull && b == ~0ull) goto over;
        return (u64)((i64)a / (i64)b);
    case 0x80: if (b == 0) goto zero; return a / b;
    case 0x81: if (b == 0) goto zero; return b == ~0ull ? 0 : (u64)((i64)a % (i64)b);
    case 0x82: if (b == 0) goto zero; return a % b;
    case 0x86: return a << (b & 63);
    case 0x87: return (u64)((i64)a >> (b & 63));
    case 0x88: return a >> (b & 63);
    case 0x89: b &= 63; return b ? a << b | a >> (64 - b) : a;
    case 0x8a: b &= 63; return b ? a >> b | a << (64 - b) : a;
    }
zero:
    *trap = m3Err_trapDivisionByZero;
    return 0;
over:
    *trap = m3Err_trapIntegerOverflow;
    return 0;
}
static const char* NumC (u32 op, u64* v)
{
    const char* trap = NULL;
    v[0] = Num(op, v[0], v[1], &trap);
    return trap;
}

static M3Result RunInterp (IM3Function f, u64* fp)
{
    f = Function_Implementation(f);
    IM3Runtime rt = f->module->runtime;
    M3Result   r;
    if (rt->stackLimit && __builtin_frame_address(0) < rt->stackLimit) {
        return m3Err_trapStackOverflow;
    }
    if (!f->compiled && (r = CompileFunction(f)) != m3Err_none) {
        return r;
    }
    return (M3Result)RunCode(f->compiled, (m3stack_t)fp, 0, Module_MemoryHeader(f->module), 0.);
}
static M3Result Interp (M3Jit* t, u64* fp, u32 index)
{
    return RunInterp(&t->module->functions[index], fp);
}
static M3Result Indirect (IM3Table table, IM3FuncType type, u64* fp, u32 index)
{
    IM3Function f;
    if (index >= table->size) {
        return m3Err_trapTableIndexOutOfRange;
    }
    f = (IM3Function)table->elements[index];
    if (!f) {
        return m3Err_trapTableElementIsNull;
    }
    if (f->funcType != type) {
        return m3Err_trapIndirectCallTypeMismatch;
    }
    return RunInterp(f, fp);
}
static M3Result PollC (M3Jit* t)
{
    t->poll = JIT_POLL;
    return m3_Yield();
}

static u32 StubOf (M3Jit* t, u32 i) { return t->stubs + i * STUB_WORDS * 4; }

static void Unlock (M3Jit* t) { mprotect(t->mem, JIT_BYTES, PROT_READ | PROT_WRITE); }
static void Lock (M3Jit* t, u32 from, u32 to)
{
    __builtin___clear_cache((char*)from, (char*)to);
    mprotect(t->mem, JIT_BYTES, PROT_READ | PROT_EXEC);
}
static void SetStub (M3Jit* t, u32 i, u32 target)
{
    ((u32*)StubOf(t, i))[3] = target;       // (data: no cache to clear)
}
// a function called for the first time from native code: where to go
static u32 Lazy (M3Jit* t, u32 i)
{
    IM3Function f = &t->module->functions[i];
    if (t->state[i] == 0 && f->wasm && !f->compiled) {
        CompileFunction(f);                 // (an error comes back from Interp)
    }
    if (t->state[i] == 1) {
        return t->entry[i];
    }
    Unlock(t);
    SetStub(t, i, t->tInterp);
    mprotect(t->mem, JIT_BYTES, PROT_READ | PROT_EXEC);
    return t->tInterp;
}

#define immediate(TYPE) (*(TYPE*)_pc++)
d_m3Op(Native)
{
    M3Jit* t = immediate(M3Jit*);
    u32    entry = immediate(u32);
    IM3Runtime rt = t->module->runtime;
    // the start of a frame is not checked by a leaf; see also Args
    if ((u8*)_sp + 2 * LEAF_MARGIN > (u8*)m3MemInfo(_mem)->mallocated->maxStack ||
        (rt->stackLimit && (u8*)__builtin_frame_address(0) < (u8*)rt->stackLimit + rt->stackSize)) {
        return m3Err_trapStackOverflow;
    }
    return ((M3Result(*)(u32, u64*, M3MemoryHeader*))t->tEnter)(entry, (u64*)_sp, Module_MemoryHeader(t->module));
}

// -------------------------------------------------------------- common code

static bool Setup (J* j, M3Jit* t)
{
    IM3Module m = t->module;
    u32 i;
    j->code = (u32*)t->mem;
    j->cap = m->numFunctions * STUB_WORDS + 400;
    if (j->cap * 4 > JIT_BYTES / 2) {
        return false;
    }
    // trap: r0 is the message
    t->tTrap = Here(j);
    MovI(j, IP, (u32)&t->trapSp);
    W(j, 0xe59cd000);                       // ldr sp, [ip]
    u32 out = Here(j);
    W(j, 0xe8bd0006);                       // pop {r1, r2}: the outer trapSp
    MovI(j, IP, (u32)&t->trapSp);
    W(j, 0xe58c1000);                       // str r1, [ip]
    W(j, 0xe8bd8ff0);                       // pop {r4-r11, pc}
    // enter(r0 code, r1 frame, r2 memory)
    t->tEnter = Here(j);
    W(j, 0xe92d4ff0);                       // push {r4-r11, lr}
    MovI(j, IP, (u32)&t->trapSp);
    W(j, 0xe59c3000);                       // ldr r3, [ip]
    W(j, 0xe92d000c);                       // push {r2, r3}
    // (popped as r1 = memory, r2 = outer sp: put them right)
    W(j, 0xe58d3000);                       // str r3, [sp]
    W(j, 0xe58cd000);                       // str sp, [ip]
    MovR(j, FP, R1);
    MovR(j, MEM, R2);
    W(j, 0xe24dd004);                       // sub sp, #4 (alignment)
    W(j, 0xe12fff30);                       // blx r0
    W(j, 0xe28dd004);                       // add sp, #4
    W(j, 0xe5840000);                       // str r0, [r4]
    W(j, 0xe5841004);                       // str r1, [r4, #4]
    MovI(j, R0, 0);
    BranchTo(j, AL, false, out);
    // first call of a function: ip is its number, r4 its frame
    t->tLazy = Here(j);
    W(j, 0xe92d5000);                       // push {ip, lr}
    MovR(j, R1, IP);
    MovI(j, R0, (u32)t);
    CallC(j, (void*)Lazy);
    W(j, 0xe8bd5000);                       // pop {ip, lr}
    W(j, 0xe12fff10);                       // bx r0
    // a function that is the interpreter's
    t->tInterp = Here(j);
    W(j, 0xe92d4008);                       // push {r3, lr}
    MovR(j, R2, IP);
    MovR(j, R1, FP);
    MovI(j, R0, (u32)t);
    CallC(j, (void*)Interp);
    DpI(j, CMP, 1, 0, R0, 0);
    BranchTo(j, NE, false, t->tTrap);
    MovI(j, IP, (u32)&m->memory0->mallocated);
    W(j, 0xe59c5000);                       // ldr r5, [ip]
    W(j, 0xe5940000);                       // ldr r0, [r4]
    W(j, 0xe5941004);                       // ldr r1, [r4, #4]
    W(j, 0xe8bd8008);                       // pop {r3, pc}
    // now and then: may it go on
    t->tPoll = Here(j);
    W(j, 0xe92d4008);
    MovI(j, R0, (u32)t);
    CallC(j, (void*)PollC);
    DpI(j, CMP, 1, 0, R0, 0);
    BranchTo(j, NE, false, t->tTrap);
    MovI(j, IP, (u32)&m->memory0->mallocated);
    W(j, 0xe59c5000);
    W(j, 0xe8bd8008);
#define TRAP(WHERE, MSG) t->WHERE = Here(j); MovI(j, R0, (u32)(MSG)); BranchTo(j, AL, false, t->tTrap)
    TRAP(tOob, m3Err_trapOutOfBoundsMemoryAccess);
    TRAP(tDiv0, m3Err_trapDivisionByZero);
    TRAP(tOvf, m3Err_trapIntegerOverflow);
    TRAP(tUnreach, m3Err_trapUnreachable);
    TRAP(tStack, m3Err_trapStackOverflow);
    t->stubs = Here(j);
    for (i = 0; i < m->numFunctions; i++) {
        W(j, 0xe300c000 | (i >> 12 & 15) << 16 | (i & 0xfff));  // movw ip, #i
        if (i >> 16) {
            return false;
        }
        W(j, 0xe59ff000);                   // ldr pc, [pc]: the word after next
        W(j, 0xe320f000);                   // nop
        W(j, t->tLazy);
    }
    t->used = j->n * 4;
    return !j->bad;
}

// --------------------------------------------------------------- control flow

static void Link (J* j, Ctl* c, bool abs)   // the word just written goes to c's end
{
    if (j->nfix >= MAXFIX) {
        j->bad = true;
        return;
    }
    Fix* f = &j->fix[j->nfix];
    f->at = j->n - 1;
    f->abs = abs;
    f->next = c->fix;
    c->fix = j->nfix++;
}
static void PatchB (J* j, u32 at, u32 to)
{
    j->code[at] = (j->code[at] & 0xff000000) | ((to - at - 2) & 0xffffff);
}
static bool Carries (Ctl* c) { return c->op != 3 && c->type != 0x40; }

// put the value on top where the end of c expects it
static void ToLabel (J* j, Ctl* c)
{
    Ent* e = &j->st[j->sp - 1];
    if (c->op == 0) {                       // function: r0, r1
        if (e->w && e->h[1].k == HR && e->h[1].v == R0) {
            MovR(j, IP, R0);
            Into(j, R0, &e->h[0]);
            MovR(j, R1, IP);
        } else {
            Into(j, R0, &e->h[0]);
            if (e->w) {
                Into(j, R1, &e->h[1]);
            }
        }
        return;
    }
    ToFrame(j, &e->h[0], Home(j, c->height));
    if (e->w) {
        ToFrame(j, &e->h[1], Home(j, c->height) + 4);
    }
}
static void Jump (J* j, u32 cc, Ctl* c)
{
    if (c->op == 3) {
        BranchTo(j, cc, false, c->start);
    } else {
        W(j, cc << 28 | 0x0a000000);
        Link(j, c, false);
    }
}
static void Clear (J* j, int height)        // forget what is above
{
    while (j->sp > height) {
        ReleaseE(j, &j->st[--j->sp]);
    }
}
static void Poll (J* j)                     // only where no operand is in a register
{
    MovI(j, IP, (u32)&j->j->poll);
    W(j, 0xe59ce000);                       // ldr lr, [ip]
    W(j, 0xe25ee001);                       // subs lr, lr, #1
    W(j, 0xe58ce000);                       // str lr, [ip]
    BranchTo(j, MI, true, j->j->tPoll);
}
static u32 PopCond (J* j)                   // the condition a branch depends on
{
    if (j->fused >= 0) {
        u32 cc = (u32)j->fused;
        j->fused = -1;
        return cc;
    }
    Ent e = Pop(j);
    DpI(j, CMP, 1, 0, In(j, &e.h[0], IP), 0);
    ReleaseE(j, &e);
    return NE;
}
// a comparison was made: leave the condition to what follows, or push 0 or 1
static void Cond (J* j, u32 cc)
{
    while (j->p < j->end && *j->p == 0x45) {
        cc ^= 1;
        j->p++;
    }
    if (j->p < j->end && (*j->p == 0x04 || *j->p == 0x0d || *j->p == 0x1b) && !j->args) {
        j->fused = (int)cc;
        return;
    }
    u32 rd = NewReg(j);
    DpI(j, MOV, 0, rd, 0, 0);
    j->cond = cc;
    DpI(j, MOV, 0, rd, 0, 1);
    j->cond = AL;
    PushR(j, rd);
}

// ---------------------------------------------------------------- the memory

// checks an access; ip + the offset returned is where it is.  Uses ip and lr
static u32 Address (J* j, Ent* a, u32 off, u32 size)
{
    u64 need = (u64)off + size;
    if (need > j->minMem) {
        j->bad = true;                      // (rare)
        return 0;
    }
    if (a->h[0].k == HC && (u64)a->h[0].v + need <= j->minMem) {
        AddI(j, IP, MEM, (a->h[0].v + off) & ~0x7fu, false);
        return ((a->h[0].v + off) & 0x7f) + sizeof(M3MemoryHeader);
    }
    u32 rn = In(j, &a->h[0], LR);
    Mem(j, LDR, IP, MEM, offsetof(M3MemoryHeader, length));
    AddI(j, IP, IP, (u32)need, true);
    DpR(j, CMP, 1, 0, rn, IP);
    BranchTo(j, HI, false, j->j->tOob);
    DpR(j, ADD, 0, IP, MEM, rn);
    if (off > 0xef) {
        AddI(j, IP, IP, off & ~0x7fu, false);
        off &= 0x7f;
    }
    return off + sizeof(M3MemoryHeader);
}
static void MemH (J* j, u32 op, u32 rd, u32 off)             // halfword and signed forms
{
    W(j, C(j) | op | IP << 16 | rd << 12 | (off >> 4) << 8 | (off & 15));
}
static void Load (J* j, u32 op, u32 off)
{
    Ent a = Pop(j);
    static const u8 size[] = { 4, 8, 4, 8, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4 };
    bool w = op == 0x29 || op >= 0x30;
    u32 o = Address(j, &a, off, size[op - 0x28]);
    // (ip is live now: Dest and NewReg spill through lr)
    Half x = a.h[0];
    u32 rd = Dest(j, &x, NULL), hi = 0;
    Release(j, &x);
    if (op == 0x29) {
        hi = NewReg(j);
    }
    switch (op) {
    case 0x28: case 0x34: case 0x35: W(j, 0xe5900000 | IP << 16 | rd << 12 | o); break;
    case 0x29:
        W(j, 0xe5900000 | IP << 16 | rd << 12 | o);
        W(j, 0xe5900000 | IP << 16 | hi << 12 | (o + 4));
        break;
    case 0x2d: case 0x31: W(j, 0xe5d00000 | IP << 16 | rd << 12 | o); break;
    case 0x2c: case 0x30: MemH(j, 0x01d000d0, rd, o); break;
    case 0x2e: case 0x32: MemH(j, 0x01d000f0, rd, o); break;
    case 0x2f: case 0x33: MemH(j, 0x01d000b0, rd, o); break;
    }
    if (!w) {
        PushR(j, rd);
    } else if (op == 0x29) {
        PushRR(j, rd, hi);
    } else if (op == 0x31 || op == 0x33 || op == 0x35) {
        Half l = { HR, rd }, z = { HC, 0 };
        PushHH(j, l, z);
    } else {
        hi = NewReg(j);
        ShI(j, hi, rd, ASR, 31);
        PushRR(j, rd, hi);
    }
}
static void Store (J* j, u32 op, u32 off)
{
    Ent v = Pop(j), a = Pop(j);
    static const u8 size[] = { 4, 8, 4, 8, 1, 2, 1, 2, 4 };
    u32 o = Address(j, &a, off, size[op - 0x36]);
    u32 r = In(j, &v.h[0], LR);
    switch (op) {
    case 0x36: case 0x3e: W(j, 0xe5800000 | IP << 16 | r << 12 | o); break;
    case 0x37:
        W(j, 0xe5800000 | IP << 16 | r << 12 | o);
        r = In(j, &v.h[1], LR);
        W(j, 0xe5800000 | IP << 16 | r << 12 | (o + 4));
        break;
    case 0x3a: case 0x3c: W(j, 0xe5c00000 | IP << 16 | r << 12 | o); break;
    case 0x3b: case 0x3d: MemH(j, 0x01c000b0, r, o); break;
    }
    ReleaseE(j, &v);
    ReleaseE(j, &a);
}

// --------------------------------------------------------------------- calls

static bool IntType (m3type_t t) { return t == c_m3Type_i32 || t == c_m3Type_i64; }
static bool TypeOk (IM3FuncType t)
{
    if (t->numRets > 1) {
        return false;
    }
    for (u32 i = 0; i < (u32)t->numRets + t->numArgs; i++) {
        if (!IntType(t->types[i])) {
            return false;
        }
    }
    return true;
}
// arguments into the callee's frame, everything else out of the registers
// (a step of 32 bytes at least, which is what a call may take of the C stack:
// so the limit of one is that of the other)
static u32 Args (J* j, IM3FuncType t)
{
    int h = j->sp - t->numArgs;
    if (h < 0) {
        j->bad = true;
        return 0;
    }
    SpillAll(j, h, false);
    u32 d = Home(j, h) < 32 ? 32 : Home(j, h);
    for (int i = t->numArgs - 1; i >= 0; i--) {
        Ent* e = &j->st[h + i];
        u32 off = d + (u32)(i + t->numRets) * 8;
        for (int k = e->w ? 1 : 0; k >= 0; k--) {
            ToFrame(j, &e->h[k], off + 4 * (u32)k);
        }
    }
    Clear(j, h);
    if (h + t->numArgs + t->numRets + 4 > j->maxSp) {
        j->maxSp = h + t->numArgs + t->numRets + 4;
    }
    return d;
}
static void Result (J* j, IM3FuncType t)
{
    if (t->numRets) {
        j->refs[R0] = 1;
        if (t->types[0] == c_m3Type_i64) {
            j->refs[R1] = 1;
            PushRR(j, R0, R1);
        } else {
            PushR(j, R0);
        }
    }
}
static u32 Leb (J* j) { u32 v = 0; if (ReadLEB_u32(&v, &j->p, j->end)) j->bad = true; return v; }

static bool Simple (J* j, u32 op);

// A function of one i32 that is one expression goes where it is called
static bool Inline (J* j, IM3Function f)
{
    IM3FuncType t = f->funcType;
    bytes_t p = f->wasm, e = f->wasmEnd, q;
    u32 v, n = 0;
    i64 s;
    if (!p || j->args || t->numArgs != 1 || t->numRets != 1 || t->types[1] != c_m3Type_i32) {
        return false;
    }
    if (ReadLEB_u32(&v, &p, e) || ReadLEB_u32(&v, &p, e) || v != 0 || e - p > 40) {
        return false;
    }
    for (q = p; q < e - 1; n++) {
        u8 op = *q++;
        if (op == 0x20) {
            if (ReadLEB_u32(&v, &q, e)) return false;
        } else if (op == 0x41) {
            if (ReadLebSigned(&s, 32, &q, e)) return false;
            // (a constant divisor only)
            if ((*q == 0x6e || *q == 0x70) && s != 0) q++;
        } else if (op == 0x28 || op == 0x29 || op == 0x2d) {
            if (ReadLEB_u32(&v, &q, e) || v > 3 || ReadLEB_u32(&v, &q, e) || v > 0xffff) return false;
        } else if (op != 0x6a && op != 0x6b && op != 0x71 && op != 0x72 && op != 0x73 && op != 0x6c) {
            return false;
        }
    }
    if (n > 16) {
        return false;
    }
#if d_m3EnableValidation
    if (ValidateFunction(f)) {
        return false;
    }
#endif
    Ent arg = Pop(j);
    if (arg.h[0].k == HM) {
        Reg(j, &arg.h[0]);
    }
    bytes_t p0 = j->p, e0 = j->end;
    j->p = p;
    j->end = e;
    j->args = &arg;
    while (j->p < e - 1 && !j->bad) {
        u8 op = *j->p++;
        if (!Simple(j, op)) {
            j->bad = true;
        }
    }
    j->args = NULL;
    j->p = p0;
    j->end = e0;
    ReleaseE(j, &arg);
    return true;
}
static void CallF (J* j, u32 i)
{
    if (i >= j->m->numFunctions) {
        j->bad = true;
        return;
    }
    IM3Function f = &j->m->functions[i];
    if (!TypeOk(f->funcType)) {
        j->bad = true;
        return;
    }
    if (Inline(j, f)) {
        return;
    }
    j->leaf = false;
    u32 d = Args(j, f->funcType);
    AddI(j, FP, FP, d, false);
    BranchTo(j, AL, true, j->j->state[i] == 1 ? j->j->entry[i] : StubOf(j->j, i));
    AddI(j, FP, FP, d, true);
    Result(j, f->funcType);
}
static void CallI (J* j, u32 type, u32 table)
{
    IM3FuncType t = type < j->m->numFuncTypes ? j->m->funcTypes[type] : NULL;
    if (!t || !TypeOk(t) || table >= j->m->numTables || j->m->tables[table]->isTable64) {
        j->bad = true;
        return;
    }
    j->leaf = false;
    Ent e = Pop(j);
    // the index waits in its own place, above the arguments' new ones
    u32 at = Home(j, j->sp + 6);
    ToFrame(j, &e.h[0], at);
    ReleaseE(j, &e);
    if (j->sp + 7 > j->maxSp) {
        j->maxSp = j->sp + 7;
    }
    u32 d = Args(j, t);
    Mem(j, LDR, R3, FP, at);
    AddI(j, R2, FP, d, false);
    MovI(j, R1, (u32)t);
    MovI(j, R0, (u32)j->m->tables[table]);
    CallC(j, (void*)Indirect);
    DpI(j, CMP, 1, 0, R0, 0);
    BranchTo(j, NE, false, j->j->tTrap);
    MovI(j, IP, (u32)&j->m->memory0->mallocated);
    W(j, 0xe59c5000);
    if (t->numRets) {
        Mem(j, LDR, R0, FP, d);
        if (t->types[0] == c_m3Type_i64) {
            Mem(j, LDR, R1, FP, d + 4);
        }
    }
    Result(j, t);
}
// an operation left to C
static void Helper (J* j, u32 op, int args, bool wide)
{
    SpillAll(j, j->sp, false);
    int h = j->sp - args;
    if (h < 0) {
        j->bad = true;
        return;
    }
    for (int i = h; i < j->sp; i++) {
        Spill(j, i, true);
    }
    Clear(j, h);
    if (h + 2 > j->maxSp) {
        j->maxSp = h + 2;
    }
    AddI(j, R1, FP, Home(j, h), false);
    MovI(j, R0, op);
    CallC(j, (void*)NumC);
    DpI(j, CMP, 1, 0, R0, 0);
    BranchTo(j, NE, false, j->j->tTrap);
    Ent* e = Push(j, wide);
    e->h[0].k = e->h[1].k = HM;
    e->h[0].v = Home(j, h);
    e->h[1].v = Home(j, h) + 4;
}

// ------------------------------------------------------------- 64-bit operations

static void AddSub64 (J* j, bool sub)
{
    Ent b = Pop(j), a = Pop(j), x = a, y = b;
    if (!sub && x.h[0].k == HC && x.h[1].k == HC) {
        Ent t = x; x = y; y = t;
        t = a; a = b; b = t;
    }
    u32 lo = Dest(j, NULL, NULL);
    // (the flags live from the first to the second)
    Op2(j, sub ? SUB : ADD, 1, lo, &x.h[0], &y.h[0]);
    u32 hi = Dest(j, NULL, NULL);
    Op2(j, sub ? SBC : ADC, 1, hi, &x.h[1], &y.h[1]);
    ReleaseE(j, &a);
    ReleaseE(j, &b);
    PushRR(j, lo, hi);
}
static void Mul64 (J* j)
{
    Ent b = Pop(j), a = Pop(j);
    if (a.h[1].k == HC) {
        Ent t = a; a = b; b = t;
    }
    Room2(j);
    u32 al = Reg(j, &a.h[0]), bl = Reg(j, &b.h[0]);
    bool ah = !(a.h[1].k == HC && a.h[1].v == 0), bh = !(b.h[1].k == HC && b.h[1].v == 0);
    u32 ahr = ah ? Reg(j, &a.h[1]) : 0, bhr = bh ? Reg(j, &b.h[1]) : 0;
    W(j, 0xe0800090 | LR << 16 | IP << 12 | bl << 8 | al);
    if (bh) {
        W(j, 0xe0200090 | LR << 16 | LR << 12 | bhr << 8 | al);
    }
    if (ah) {
        W(j, 0xe0200090 | LR << 16 | LR << 12 | bl << 8 | ahr);
    }
    ReleaseE(j, &a);
    ReleaseE(j, &b);
    // two of the four are free unless others share them; no store may come
    // between, as it would use lr
    u32 r[2], n = 0;
    for (u32 i = 0; i < 4 && n < 2; i++) {
        if (j->refs[i] == 0) {
            r[n++] = i;
        }
    }
    if (n < 2) {
        j->bad = true;
        return;
    }
    j->refs[r[0]] = j->refs[r[1]] = 1;
    MovR(j, r[0], IP);
    MovR(j, r[1], LR);
    PushRR(j, r[0], r[1]);
}
static void Shift64 (J* j, u32 op, u32 k)           // by a constant
{
    Ent a = Pop(j);
    Half zero = { HC, 0 };
    k &= 63;
    if (op == 0x8a) {
        op = 0x89;
        k = (64 - k) & 63;
    }
    if (k == 0) {
        *Push(j, true) = a;
        return;
    }
    if (op == 0x89 && k >= 32) {
        Half t = a.h[0]; a.h[0] = a.h[1]; a.h[1] = t;
        k -= 32;
        if (k == 0) {
            PushHH(j, a.h[0], a.h[1]);
            return;
        }
    }
    if (op != 0x89 && k >= 32) {
        Half* from = op == 0x86 ? &a.h[0] : &a.h[1];
        Half* lost = op == 0x86 ? &a.h[1] : &a.h[0];
        Release(j, lost);
        Half r = *from;
        if (k > 32) {
            u32 rn = In(j, from, IP);
            r.v = Dest(j, from, NULL);
            r.k = HR;
            ShI(j, r.v, rn, op == 0x86 ? LSL : op == 0x87 ? ASR : LSR, k - 32);
            Release(j, from);
        }
        if (op == 0x86) {
            PushHH(j, zero, r);
        } else if (op == 0x88) {
            PushHH(j, r, zero);
        } else {
            Half s;
            u32 rn = In(j, &r, IP);
            s.k = HR;
            s.v = NewReg(j);
            ShI(j, s.v, rn, ASR, 31);
            PushHH(j, r, s);
        }
        return;
    }
    Room2(j);
    u32 l = Reg(j, &a.h[0]), h = Reg(j, &a.h[1]);
#define SHORR(RD, RN, RM, T, K) W(j, 0xe0000000 | ORR << 21 | (RN) << 16 | (RD) << 12 | (K) << 7 | (T) << 5 | (RM))
    switch (op) {
    case 0x86:
        ShI(j, LR, h, LSL, k); SHORR(LR, LR, l, LSR, 32 - k); ShI(j, IP, l, LSL, k); break;
    case 0x87:
        ShI(j, IP, l, LSR, k); SHORR(IP, IP, h, LSL, 32 - k); ShI(j, LR, h, ASR, k); break;
    case 0x88:
        ShI(j, IP, l, LSR, k); SHORR(IP, IP, h, LSL, 32 - k); ShI(j, LR, h, LSR, k); break;
    default:
        ShI(j, LR, h, LSL, k); SHORR(LR, LR, l, LSR, 32 - k);
        ShI(j, IP, l, LSL, k); SHORR(IP, IP, h, LSR, 32 - k); break;
    }
    ReleaseE(j, &a);
    u32 r[2], n = 0;
    for (u32 i = 0; i < 4 && n < 2; i++) {
        if (j->refs[i] == 0) {
            r[n++] = i;
        }
    }
    if (n < 2) {
        j->bad = true;
        return;
    }
    j->refs[r[0]] = j->refs[r[1]] = 1;
    MovR(j, r[0], IP);
    MovR(j, r[1], LR);
    PushRR(j, r[0], r[1]);
}
static void Cmp64 (J* j, u32 op)                    // 0x51 eq ... 0x5a ge_u
{
    Ent b = Pop(j), a = Pop(j);
    u32 cc;
    if (op <= 0x52) {
        Op2(j, CMP, 1, 0, &a.h[0], &b.h[0]);
        // the second only if the first was equal; its operands may be loaded
        Half* x = &a.h[1];
        Half* y = &b.h[1];
        u32 rn = In(j, x, IP), rm = In(j, y, LR);
        j->cond = EQ;
        DpR(j, CMP, 1, 0, rn, rm);
        j->cond = AL;
        cc = op == 0x51 ? EQ : NE;
    } else {
        // lt_s lt_u gt_s gt_u le_s le_u ge_s ge_u: less and not less, swapped if need be
        static const u8 swap[] = { 0, 0, 1, 1, 1, 1, 0, 0 };
        static const u8 ccs[] = { LT, LO, LT, LO, GE, HS, GE, HS };
        Ent* x = swap[op - 0x53] ? &b : &a;
        Ent* y = swap[op - 0x53] ? &a : &b;
        u32 rn = In(j, &x->h[0], IP);
        DpR(j, CMP, 1, 0, rn, In(j, &y->h[0], LR));
        rn = In(j, &x->h[1], IP);
        DpR(j, SBC, 1, IP, rn, In(j, &y->h[1], LR));
        cc = ccs[op - 0x53];
    }
    ReleaseE(j, &a);
    ReleaseE(j, &b);
    Cond(j, cc);
}

// ----------------------------------------------------- operations without control

static bool Simple (J* j, u32 op)
{
    i64 s;
    u32 v;
    Ent a, b;
    switch (op) {
    case 0x01:
        return true;
    case 0x1a:
        a = Pop(j);
        ReleaseE(j, &a);
        return true;
    case 0x1b: {
        u32 cc = PopCond(j);
        b = Pop(j);
        a = Pop(j);
        Ent r;
        r.w = a.w;
        // (loads and stores leave the flags alone)
        for (int k = 0; k <= (a.w ? 1 : 0); k++) {
            Half x = a.h[k];
            u32 rd = Dest(j, &a.h[k], NULL);
            Into(j, rd, &x);
            j->cond = cc ^ 1;
            Into(j, rd, &b.h[k]);
            j->cond = AL;
            Release(j, &a.h[k]);
            Release(j, &b.h[k]);
            r.h[k].k = HR;
            r.h[k].v = rd;
        }
        *Push(j, r.w) = r;
        return true;
    }
    case 0x20: {
        v = Leb(j);
        if (j->args) {
            a = *j->args;
            Retain(j, &a.h[0]);
            PushH(j, a.h[0]);
            return true;
        }
        if (v >= j->nloc) {
            return false;
        }
        Ent* e = Push(j, j->loc[v].w);
        e->h[0].k = e->h[1].k = HL;
        e->h[0].v = v * 2;
        e->h[1].v = v * 2 + 1;
        return true;
    }
    case 0x21: case 0x22: {
        v = Leb(j);
        if (v >= j->nloc) {
            return false;
        }
        Loc* l = &j->loc[v];
        a = Pop(j);
        // whoever still wants the old value takes it now
        for (int i = 0; i < j->sp; i++) {
            Ent* e = &j->st[i];
            for (int k = 0; k <= (e->w ? 1 : 0); k++) {
                if (e->h[k].k == HL && e->h[k].v >> 1 == v) {
                    ToFrame(j, &e->h[k], Home(j, i) + 4 * (u32)k);
                    e->h[k].k = HM;
                    e->h[k].v = Home(j, i) + 4 * (u32)k;
                }
            }
        }
        if (l->reg) {
            Into(j, l->reg, &a.h[0]);
        } else {
            if (l->w && a.h[1].k == HL && a.h[1].v == v * 2) {
                Reg(j, &a.h[1]);            // (its own halves, exchanged)
            }
            Half x = a.h[0], y = a.h[1];
            ToFrame(j, &x, l->off);
            if (l->w) {
                ToFrame(j, &y, l->off + 4);
            }
        }
        if (op == 0x22) {
            if (l->reg || a.h[0].k != HR || (a.w && a.h[1].k != HR)) {
                ReleaseE(j, &a);
                Ent* e = Push(j, l->w);
                e->h[0].k = e->h[1].k = HL;
                e->h[0].v = v * 2;
                e->h[1].v = v * 2 + 1;
            } else {
                *Push(j, a.w) = a;          // still in its registers
            }
        } else {
            ReleaseE(j, &a);
        }
        return true;
    }
    case 0x23: case 0x24: {
        v = Leb(j);
        if (v >= j->m->numGlobals) {
            return false;
        }
        M3Global* g = &j->m->globals[v];
        while (g->resolved) {
            g = g->resolved;
        }
        bool w = g->type == c_m3Type_i64;
        if (!IntType(g->type)) {
            return false;
        }
        u32 at = (u32)&g->i64Value;
        if (op == 0x23) {
            u32 lo = NewReg(j), hi = w ? NewReg(j) : 0;
            MovI(j, IP, at);
            if (w) {
                W(j, 0xe59c0004 | hi << 12);
            }
            W(j, 0xe59c0000 | lo << 12);
            if (w) {
                PushRR(j, lo, hi);
            } else {
                PushR(j, lo);
            }
        } else {
            a = Pop(j);
            for (int k = 0; k <= (w ? 1 : 0); k++) {
                u32 r = In(j, &a.h[k], LR);
                MovI(j, IP, at + 4 * (u32)k);
                W(j, 0xe58c0000 | r << 12);
            }
            ReleaseE(j, &a);
        }
        return true;
    }
    case 0x3f:
        if (Leb(j) != 0 || j->m->memory0->pageSize != 65536) {
            return false;
        }
        v = NewReg(j);
        Mem(j, LDR, v, MEM, offsetof(M3MemoryHeader, length));
        ShI(j, v, v, LSR, 16);
        PushR(j, v);
        return true;
    case 0x41:
        if (ReadLebSigned(&s, 32, &j->p, j->end)) {
            return false;
        }
        PushC(j, (u32)s);
        return true;
    case 0x42: {
        if (ReadLebSigned(&s, 64, &j->p, j->end)) {
            return false;
        }
        Half l = { HC, (u32)s }, h = { HC, (u32)((u64)s >> 32) };
        PushHH(j, l, h);
        return true;
    }
    case 0x45:
        a = Pop(j);
        DpI(j, CMP, 1, 0, In(j, &a.h[0], IP), 0);
        ReleaseE(j, &a);
        Cond(j, EQ);
        return true;
    case 0x50:
        a = Pop(j);
        v = In(j, &a.h[0], IP);
        DpR(j, ORR, 1, IP, v, In(j, &a.h[1], LR));
        ReleaseE(j, &a);
        Cond(j, EQ);
        return true;
    case 0x67: case 0x68:
        a = Pop(j);
        v = In(j, &a.h[0], IP);
        {
            u32 rd = Dest(j, &a.h[0], NULL);
            if (op == 0x68) {
                W(j, 0xe6ff0f30 | rd << 12 | v);    // rbit
                v = rd;
            }
            W(j, 0xe16f0f10 | rd << 12 | v);        // clz
            ReleaseE(j, &a);
            PushR(j, rd);
        }
        return true;
    case 0x69: Helper(j, op, 1, false); return true;
    case 0x79: case 0x7a: case 0x7b: Helper(j, op, 1, true); return true;
    case 0x6d: case 0x6f: Helper(j, op, 2, false); return true;
    case 0x7f: case 0x80: case 0x81: case 0x82: Helper(j, op, 2, true); return true;
    case 0x6e: case 0x70:
        b = j->st[j->sp > 0 ? j->sp - 1 : 0];
        if (b.h[0].k == HC && b.h[0].v != 0) {
            Pop(j);
            a = Pop(j);
            DivConst(j, a, b.h[0].v, op == 0x70);
        } else {
            Helper(j, op, 2, false);
        }
        return true;
    case 0x6a: case 0x6b: case 0x6c: case 0x71: case 0x72: case 0x73:
    case 0x74: case 0x75: case 0x76: case 0x77: case 0x78:
        b = Pop(j);
        a = Pop(j);
        if (a.h[0].k == HC && b.h[0].k == HC) {
            PushC(j, Fold(op, a.h[0].v, b.h[0].v));
        } else if (op >= 0x74) {
            Shift(j, op, a, b);
        } else if (op >= 0x71) {
            PushH(j, Logic(j, op == 0x71 ? AND : op == 0x72 ? ORR : EOR, a.h[0], b.h[0]));
        } else {
            if (op != 0x6b && a.h[0].k == HC) {
                Ent t = a; a = b; b = t;
            }
            if (op == 0x6c && b.h[0].k == HC && b.h[0].v && (b.h[0].v & (b.h[0].v - 1)) == 0) {
                b.h[0].v = (u32)__builtin_ctz(b.h[0].v);
                Shift(j, 0x74, a, b);
                return true;
            }
            if (op != 0x6c && b.h[0].k == HC && b.h[0].v == 0) {
                PushH(j, a.h[0]);
                return true;
            }
            Half x = a.h[0], y = b.h[0];
            u32 rd = Dest(j, &a.h[0], &b.h[0]);
            if (op == 0x6c) {
                u32 rn = In(j, &x, IP);
                W(j, 0xe0000090 | rd << 16 | In(j, &y, LR) << 8 | rn);
            } else {
                Op2(j, op == 0x6a ? ADD : SUB, 0, rd, &x, &y);
            }
            ReleaseE(j, &a);
            ReleaseE(j, &b);
            PushR(j, rd);
        }
        return true;
    case 0x7c: AddSub64(j, false); return true;
    case 0x7d: AddSub64(j, true); return true;
    case 0x7e: Mul64(j); return true;
    case 0x83: case 0x84: case 0x85: {
        b = Pop(j);
        a = Pop(j);
        u32 o = op == 0x83 ? AND : op == 0x84 ? ORR : EOR;
        Half lo = Logic(j, o, a.h[0], b.h[0]);
        Half hi = Logic(j, o, a.h[1], b.h[1]);
        PushHH(j, lo, hi);
        return true;
    }
    case 0x86: case 0x87: case 0x88: case 0x89: case 0x8a:
        b = j->st[j->sp > 0 ? j->sp - 1 : 0];
        if (b.h[0].k == HC) {
            Pop(j);
            Release(j, &b.h[1]);
            Shift64(j, op, b.h[0].v);
        } else {
            Helper(j, op, 2, true);
        }
        return true;
    case 0xa7:
        a = Pop(j);
        Release(j, &a.h[1]);
        PushH(j, a.h[0]);
        return true;
    case 0xad: {
        Half z = { HC, 0 };
        a = Pop(j);
        PushHH(j, a.h[0], z);
        return true;
    }
    case 0xac: case 0xc2: case 0xc3: case 0xc4: {
        // to i64 with the sign: of an i32, or of the low 8, 16, 32 bits
        a = Pop(j);
        if (op != 0xac) {
            Release(j, &a.h[1]);
        }
        u32 lo = Reg(j, &a.h[0]);
        if (op == 0xc2 || op == 0xc3) {
            Half x = a.h[0];
            u32 rd = Dest(j, &x, NULL);
            W(j, (op == 0xc2 ? 0xe6af0070 : 0xe6bf0070) | rd << 12 | lo);
            Release(j, &x);
            a.h[0].k = HR;
            a.h[0].v = lo = rd;
        }
        Half h;
        h.k = HR;
        h.v = NewReg(j);
        ShI(j, h.v, lo, ASR, 31);
        PushHH(j, a.h[0], h);
        return true;
    }
    case 0xc0: case 0xc1:
        a = Pop(j);
        v = In(j, &a.h[0], IP);
        {
            u32 rd = Dest(j, &a.h[0], NULL);
            W(j, (op == 0xc0 ? 0xe6af0070 : 0xe6bf0070) | rd << 12 | v);
            ReleaseE(j, &a);
            PushR(j, rd);
        }
        return true;
    }
    if (op >= 0x46 && op <= 0x4f) {
        static const u8 ccs[] = { EQ, NE, LT, LO, GT, HI, LE, LS, GE, HS };
        static const u8 rev[] = { EQ, NE, GT, HI, LT, LO, GE, HS, LE, LS };
        u32 cc = ccs[op - 0x46];
        b = Pop(j);
        a = Pop(j);
        if (a.h[0].k == HC) {
            Ent t = a; a = b; b = t;
            cc = rev[op - 0x46];
        }
        // (CMN with minus the constant sets the same flags, but for 0 and
        // the smallest number, which are encodable)
        Op2(j, CMP, 1, 0, &a.h[0], &b.h[0]);
        ReleaseE(j, &a);
        ReleaseE(j, &b);
        Cond(j, cc);
        return true;
    }
    if (op >= 0x51 && op <= 0x5a) {
        Cmp64(j, op);
        return true;
    }
    if (op >= 0x28 && op <= 0x3e && op != 0x2a && op != 0x2b && op != 0x38 && op != 0x39) {
        u32 align = Leb(j), off = Leb(j);
        if (align > 3 || j->m->memory0->isMemory64) {
            return false;
        }
        if (op < 0x36) {
            Load(j, op, off);
        } else {
            Store(j, op, off);
        }
        return true;
    }
    return false;
}

// ----------------------------------------------------------------- a function

// skips an operation's operands; false for one that is not translated
static bool Skip (J* j, u32 op, u32* o_local)
{
    i64 s;
    u32 v, n;
    *o_local = ~0u;
    switch (op) {
    case 0x02: case 0x03: case 0x04:
        v = *j->p++;
        return v == 0x40 || v == 0x7f || v == 0x7e;
    case 0x0c: case 0x0d: case 0x23: case 0x24: case 0x3f: Leb(j); return true;
    case 0x10: Leb(j); return true;
    case 0x11: Leb(j); Leb(j); return true;
    case 0x20: case 0x21: case 0x22: *o_local = Leb(j); return true;
    case 0x0e:
        n = Leb(j);
        for (v = 0; v <= n && !j->bad; v++) {
            Leb(j);
        }
        return true;
    case 0x41: return !ReadLebSigned(&s, 32, &j->p, j->end);
    case 0x42: return !ReadLebSigned(&s, 64, &j->p, j->end);
    case 0x00: case 0x01: case 0x05: case 0x0b: case 0x0f: case 0x1a: case 0x1b: return true;
    }
    if (op >= 0x28 && op <= 0x3e && op != 0x2a && op != 0x2b && op != 0x38 && op != 0x39) {
        Leb(j);
        Leb(j);
        return true;
    }
    return (op >= 0x45 && op <= 0x5a) || (op >= 0x67 && op <= 0x8a) || op == 0xa7 || op == 0xac || op == 0xad ||
           (op >= 0xc0 && op <= 0xc4);
}

static void EndBlock (J* j)
{
    Ctl* c = &j->ctl[j->nctl - 1];
    bool value = c->type != 0x40, wide = c->type == 0x7e;
    bool joined = c->fix >= 0 || (c->op == 4 && !c->elseSeen);

    if (c->op == 4 && !c->elseSeen) {       // (no value then)
        PatchB(j, c->elseFix, j->n);
    }
    if (!c->dead && value && joined) {
        ToLabel(j, c);
        Clear(j, c->height);
    }
    for (int i = c->fix; i >= 0; i = j->fix[i].next) {
        Fix* f = &j->fix[i];
        if (f->abs) {
            j->code[f->at] = Here(j);
        } else {
            PatchB(j, f->at, j->n);
        }
    }
    j->nctl--;
    if (!joined) {
        if (c->dead) {                      // nobody gets here
            Clear(j, c->height);
            j->ctl[j->nctl - 1].dead = true;
        }
        return;                             // a value stays as it is
    }
    if (value) {
        Clear(j, c->height);
        Ent* e = Push(j, wide);
        e->h[0].k = e->h[1].k = HM;
        e->h[0].v = Home(j, c->height);
        e->h[1].v = Home(j, c->height) + 4;
    }
}

static bool Body (J* j, IM3Function f)
{
    IM3FuncType t = f->funcType;
    M3Jit*      jit = j->j;
    u32         i, v, op, weight = 1, depth = 0, nargs = t->numArgs;
    u32         perDepth[64];
    bytes_t     start;

    // locals
    j->p = f->wasm;
    j->end = f->wasmEnd;
    j->nret = t->numRets;
    Leb(j);
    u32 groups = Leb(j);
    start = j->p;
    j->nloc = nargs;
    for (i = 0; i < groups && !j->bad; i++) {
        v = Leb(j);
        u32 ty = *j->p++;
        if ((ty != 0x7f && ty != 0x7e) || v > 2000 || j->nloc + v > 2000) {
            return false;
        }
        j->nloc += v;
    }
    if (j->bad) {
        return false;
    }
    j->loc = calloc(j->nloc + 1, sizeof(Loc));
    if (!j->loc) {
        return false;
    }
    for (i = 0; i < nargs; i++) {
        j->loc[i].w = t->types[t->numRets + i] == c_m3Type_i64;
    }
    j->p = start;
    for (u32 g = 0; g < groups; g++) {
        v = Leb(j);
        bool w = *j->p++ == 0x7e;
        while (v--) {
            j->loc[i++].w = w;
        }
    }
    for (i = 0; i < j->nloc; i++) {
        j->loc[i].off = (j->nret + i) * 8;
    }
    j->base = (j->nret + j->nloc) * 8;
    start = j->p;

    // which locals are used most, and is all of it known here
    while (j->p < j->end && !j->bad) {
        op = *j->p++;
        if (op == 0x03 || op == 0x02 || op == 0x04) {
            if (depth < 64) {
                perDepth[depth] = weight;
            }
            depth++;
            if (op == 0x03 && weight < 4096) {
                weight *= 8;
            }
        }
        if (!Skip(j, op, &v)) {
            return false;
        }
        if (op == 0x0b && depth) {
            depth--;
            weight = depth < 64 ? perDepth[depth] : 1;
        }
        if (v != ~0u) {
            if (v >= j->nloc) {
                return false;
            }
            j->loc[v].uses += weight;
        }
    }
    if (j->bad) {
        return false;
    }
    u32 nreg = 0;
    while (nreg < NLREG) {
        u32 best = 0, bi = 0;
        for (i = 0; i < j->nloc; i++) {
            if (!j->loc[i].w && !j->loc[i].reg && j->loc[i].uses > best) {
                best = j->loc[i].uses;
                bi = i;
            }
        }
        if (best < 3) {
            break;
        }
        j->loc[bi].reg = (u8)(L0 + nreg++);
    }

    // entry
    u32 list = ((1u << nreg) - 1) << L0;
    u32 push = list | 1u << LR | ((nreg & 1) ? 0 : 1u << R3);
    W(j, 0xe92d0000 | push);
    u32 check = j->n;
    for (i = 0; i < ENTRY; i++) {
        W(j, 0xe320f000);
    }
    for (i = 0; i < j->nloc; i++) {
        Loc* l = &j->loc[i];
        if (l->reg) {
            if (i < nargs) {
                Mem(j, LDR, l->reg, FP, l->off);
            } else {
                MovI(j, l->reg, 0);
            }
        } else if (i >= nargs && l->uses) {
            if (l == j->loc + nargs || !j->loc[i - 1].uses || j->loc[i - 1].reg || i == nargs) {
                MovI(j, LR, 0);
            }
            Mem(j, STR, LR, FP, l->off);
            if (l->w) {
                Mem(j, STR, LR, FP, l->off + 4);
            }
        }
    }

    j->p = start;
    j->nctl = 1;
    memset(&j->ctl[0], 0, sizeof(Ctl));
    j->ctl[0].type = t->numRets ? (t->types[0] == c_m3Type_i64 ? 0x7e : 0x7f) : 0x40;
    j->ctl[0].fix = -1;
    j->leaf = true;

    while (j->p < j->end && !j->bad) {
        Ctl* c = &j->ctl[j->nctl - 1];
        op = *j->p++;
        if (c->dead && op != 0x0b && op != 0x05) {
            // nothing reaches this
            if (op == 0x02 || op == 0x03 || op == 0x04) {
                u32 d = 1;
                Skip(j, op, &v);
                while (d && j->p < j->end) {
                    op = *j->p++;
                    d += op == 0x02 || op == 0x03 || op == 0x04;
                    d -= op == 0x0b;
                    if (!Skip(j, op, &v)) {
                        return false;
                    }
                }
            } else if (!Skip(j, op, &v)) {
                return false;
            }
            continue;
        }
        switch (op) {
        case 0x00:
            BranchTo(j, AL, false, jit->tUnreach);
            c->dead = true;
            Clear(j, c->height);
            break;
        case 0x02: case 0x03: case 0x04: {
            u32 cc = op == 4 ? PopCond(j) : AL;
            SpillAll(j, j->sp, true);
            if (j->nctl >= MAXCTL) {
                return false;
            }
            Ctl* n = &j->ctl[j->nctl++];
            memset(n, 0, sizeof *n);
            n->op = (u8)op;
            n->type = *j->p++;
            n->height = j->sp;
            n->fix = -1;
            if (op == 4) {
                W(j, (cc ^ 1) << 28 | 0x0a000000);
                n->elseFix = j->n - 1;
            } else if (op == 3) {
                n->start = Here(j);
                Poll(j);
            }
            break;
        }
        case 0x05:
            if (!c->dead) {
                if (c->type != 0x40) {
                    ToLabel(j, c);
                }
                W(j, 0xea000000);
                Link(j, c, false);
            }
            Clear(j, c->height);
            PatchB(j, c->elseFix, j->n);
            c->elseSeen = true;
            c->dead = false;
            break;
        case 0x0b:
            if (j->nctl == 1) {
                if (!c->dead && t->numRets) {
                    ToLabel(j, c);
                }
                Clear(j, 0);
                goto done;
            }
            EndBlock(j);
            break;
        case 0x0c: case 0x0f: {
            v = op == 0x0f ? (u32)j->nctl - 1 : Leb(j);
            if (v >= (u32)j->nctl) {
                return false;
            }
            Ctl* to = &j->ctl[j->nctl - 1 - (int)v];
            if (Carries(to)) {
                ToLabel(j, to);
            }
            Jump(j, AL, to);
            c->dead = true;
            Clear(j, c->height);
            break;
        }
        case 0x0d: {
            v = Leb(j);
            if (v >= (u32)j->nctl) {
                return false;
            }
            Ctl* to = &j->ctl[j->nctl - 1 - (int)v];
            u32 cc = PopCond(j);
            // a loop's start has nothing in registers
            if (Carries(to)) {
                u32 at = j->n;
                W(j, (cc ^ 1) << 28 | 0x0a000000);
                ToLabel(j, to);
                Jump(j, AL, to);
                PatchB(j, at, j->n);
            } else {
                Jump(j, cc, to);
            }
            break;
        }
        case 0x0e: {
            u32 n = Leb(j);
            Ent e = Pop(j);
            u32 r = In(j, &e.h[0], LR);
            Half lim = { HC, n };
            Half x = { HR, r };
            Op2(j, CMP, 1, 0, &x, &lim);        // (lr may be used for n: not with r in lr)
            if (n > 4000 || (Enc(n) < 0 && r == LR)) {
                return false;
            }
            ReleaseE(j, &e);
            W(j, 0x379ff100 | r);               // ldrlo pc, [pc, r, lsl #2]
            u32 dflt = j->n;
            W(j, 0xea000000);
            for (u32 k = 0; k <= n; k++) {
                v = Leb(j);
                if (v >= (u32)j->nctl) {
                    return false;
                }
                Ctl* to = &j->ctl[j->nctl - 1 - (int)v];
                if (Carries(to)) {
                    return false;
                }
                if (k == n) {
                    if (to->op == 3) {
                        PatchB(j, dflt, (to->start - (u32)j->code) / 4);
                    } else {
                        u32 keep = j->n;
                        j->n = dflt + 1;
                        Link(j, to, false);
                        j->n = keep;
                    }
                } else {
                    W(j, to->op == 3 ? to->start : 0);
                    if (to->op != 3) {
                        Link(j, to, true);
                    }
                }
            }
            c->dead = true;
            Clear(j, c->height);
            break;
        }
        case 0x10: CallF(j, Leb(j)); break;
        case 0x11: {
            u32 ty = Leb(j);
            CallI(j, ty, Leb(j));
            break;
        }
        default:
            if (!Simple(j, op)) {
                return false;
            }
        }
    }
    return false;

done:
    for (int k = j->ctl[0].fix; k >= 0; k = j->fix[k].next) {
        Fix* x = &j->fix[k];
        if (x->abs) {
            j->code[x->at] = Here(j);
        } else {
            PatchB(j, x->at, j->n);
        }
    }
    W(j, 0xe8bd0000 | (push & ~(1u << LR)) | 1u << PC);
    {
        u32 size = Home(j, j->maxSp + 1), keep = j->n;
        if (size > 200000) {
            return false;
        }
        j->n = check;
        if (!j->leaf || size > LEAF_MARGIN) {
            MovI(j, IP, size + LEAF_MARGIN);        // (at most 2)
            DpR(j, ADD, 0, IP, IP, FP);
            W(j, 0xe595e004);                       // ldr lr, [r5, #4]: maxStack
            DpR(j, CMP, 1, 0, IP, LR);
            BranchTo(j, HS, false, jit->tStack);
        }
        if (!j->leaf) {
            Poll(j);
        }
        if (j->n < check + ENTRY) {
            BranchTo(j, AL, false, (u32)(j->code + check + ENTRY));
        }
        j->n = keep;
    }
    return !j->bad;
}

static M3Jit* Create (IM3Module m)
{
    M3Jit* t = calloc(1, sizeof *t);
    if (!t) {
        return NULL;
    }
    t->module = m;
    t->poll = JIT_POLL;
    t->nfunc = m->numFunctions;
    t->state = calloc(m->numFunctions, 1);
    t->entry = calloc(m->numFunctions, sizeof(u32));
    t->pcs = calloc(m->numFunctions, sizeof(*t->pcs));
    t->mem = mmap(NULL, JIT_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (t->mem == MAP_FAILED) {
        t->mem = NULL;
    }
    J* j = calloc(1, sizeof *j);
    bool ok = t->state && t->entry && t->pcs && t->mem && j;
    if (ok) {
        j->j = t;
        j->cond = AL;
        ok = Setup(j, t);
    }
    if (ok) {
        __builtin___clear_cache((char*)t->mem, (char*)t->mem + t->used);
        ok = mprotect(t->mem, JIT_BYTES, PROT_READ | PROT_EXEC) == 0;
    }
    free(j);
    if (!ok) {
        m->jit = t;
        m3Jit_Free(m);
        return NULL;
    }
    return t;
}

bool m3Jit_Compile (IM3Function f)
{
    IM3Module m = f->module;
    M3Jit*    t;
    if (m3_jitDisabled || m->noJit || !f->wasm || !m->memory0 || !m->memory0->mallocated) {
        return false;
    }
    if (!m->jit && !(m->jit = Create(m))) {
        m->noJit = true;
        return false;
    }
    t = m->jit;
    u32 i = (u32)(f - m->functions);
    if (i >= t->nfunc || t->state[i] || t->used + 65536 > JIT_BYTES) {
        return false;
    }
    t->state[i] = 2;
    if (!TypeOk(f->funcType)) {
        m3_jitRefused++;
        return false;
    }
    J* j = malloc(sizeof *j);
    if (!j) {
        return false;
    }
    memset(j, 0, offsetof(J, st));
    memset(j->refs, 0, sizeof j->refs);
    j->sp = j->maxSp = j->nctl = j->nfix = 0;
    j->loc = NULL;
    j->args = NULL;
    j->fused = -1;
    j->j = t;
    j->m = m;
    j->cond = AL;
    j->minMem = (u32)m->memory0->mallocated->length;
    j->code = (u32*)(t->mem + t->used);
    j->cap = (JIT_BYTES - t->used) / 4 - 64;
    Unlock(t);
    bool ok = Body(j, f) && !j->bad;
    u32 from = (u32)j->code, to = Here(j);
    if (ok) {
        t->entry[i] = from;
        t->used += (j->n * 4 + 15) & ~15u;
        t->state[i] = 1;
        SetStub(t, i, from);
    }
    Lock(t, from, ok ? to : from + 4);
    free(j->loc);
    free(j);
    if (!ok) {
        m3_jitRefused++;
        return false;
    }
    m3_jitDone++;
    t->pcs[i][0] = (const void*)op_Native;
    t->pcs[i][1] = t;
    t->pcs[i][2] = (const void*)from;
    f->compiled = (pc_t)t->pcs[i];
    f->numRetSlots = f->funcType->numRets * 2;
    f->numRetAndArgSlots = (f->funcType->numRets + f->funcType->numArgs) * 2;
    return true;
}

void m3Jit_Free (IM3Module m)
{
    M3Jit* t = m->jit;
    if (t) {
        if (t->mem) {
            munmap(t->mem, JIT_BYTES);
        }
        free(t->state);
        free(t->entry);
        free(t->pcs);
        free(t);
        m->jit = NULL;
    }
}

#else

bool m3Jit_Compile (IM3Function f) { (void)f; return false; }
void m3Jit_Free (IM3Module m) { (void)m; }

#endif
