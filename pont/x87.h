// x87.h (PontVST) - 32-bit plugins on Apple Silicon: Rosetta runs x87 instructions in software, about 20 times slower
// than SSE2. Old plugins compute all their sound with x87, so one note can need more than the time there is.
// x87_accelerate() makes, in memory only, an SSE2 copy of the x87 functions of a loaded DLL and puts a jump to the copy
// at the start of each function. The file on disk is never changed. PONT_X87=0 in the environment turns it off.
//
// How it stays correct:
//  - The control word is read at each entry. Windows' normal setting (53 bits, nearest) is what SSE2 doubles do. Some
//    plugins (Nexus) set 24 bits and "truncate" while they render: each function has one copy for each of the two, and
//    one with the original x87 code for other settings. The results are the same as those of x87, bit for bit, except
//    for values outside the range of a float or double (denormals, overflow) and for what sin, pow ... keep beyond a double.
//  - Within a function the depth of the x87 stack is known at each instruction; stack slot k lives in xmm<k> (k < 6)
//    or in a thread-local double. Around calls and for the rare instructions without an SSE2 form (fsin, fscale ...)
//    the live values go back to the real x87 stack, so callers and callees see what they expect.
//  - In "24 bits, truncate" mode the values that are exact singles (nearly all: results are rounded to 24 bits) are kept
//    as singles and computed with addss, mulss ... That gives the same bits with a third of the instructions.
//  - In that mode translated functions call each other's "inner" copy directly: the mode is known and a result comes back
//    in xmm0 instead of on the x87 stack.
//  - A called function may return with another mode than it was called with (Nexus has some that do). So the copies look
//    at the control word again after each call; if it is not theirs, the function goes on in its raw x87 copy, which is
//    right in every mode. The same when it returns a value with more bits than a double (pow, sin ...). Inner copies cannot do that: only functions that call nothing but inner copies have one.
//  - Code that uses the flags across the start of a function or a comparison gets them back (pushfl, popfl).
//  - A function with anything not understood (unknown depth, status word used in an unusual way, SSE code ...) is
//    left as it is. The original code stays complete behind the jump, so jumps into its middle keep working.
#ifndef PONT_X87_H
#define PONT_X87_H
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int candidates, translated, fpu; } X87Stats;

#ifdef _WIN64
static int x87_accelerate(HMODULE dll, X87Stats* s) { (void)dll; memset(s, 0, sizeof *s); return 0; }
#else

#define X8_MAXINS 16384
#define X8_REGS   6                     // slots held in xmm0..5; xmm6 and xmm7 are scratch
enum { XT_START = 1, XT_TARGET = 2, XT_RELOC = 4, XT_TABLE = 8, XT_CALLED = 16 };
enum { XK_PLAIN, XK_FPU, XK_JMP, XK_JCC, XK_CALL, XK_CALLIND, XK_JMPIND, XK_RET, XK_STOP, XK_BAD };

typedef struct {
    uint32_t addr, target;              // target: of a direct branch or call
    uint8_t  len, kind, op, modrm;      // op: the (last) opcode byte; modrm: valid if has_modrm
    uint8_t  opoff, has_modrm, two, pfx; // opoff: offset of op; two: 0F xx
} X8Ins;

enum { XM_NEAREST, XM_TRUNC, XM_RAW };
enum { XP_OK = 1, XP_INNER = 2, XP_VALUE = 4, XP_SINGLE = 8 };         // translated; has an inner copy; returns a value; as a single
enum { X8_MAXLINK = 65536 };
static const uint32_t x8_mxcsr_trunc = 0x7F80;                   // truncate; denormals are kept, as x87 does (they cost nothing on Apple Silicon)

typedef struct {
    X8Ins   i;
    int8_t  depth, delta;               // depth before; delta: of a call
    uint8_t unknown, is_target, fused;  // unknown: delta is a guess; fused: fcom / fnstsw pair (1 adjacent, 2 apart)
    int     last;                       // last guessed call on the path to here
    int     ty;                         // truncate mode: bit k = slot k holds a single (before the instruction); -1 not reached
    uint8_t* out;
    uint8_t* post;                      // raw copy: right after this call
} X8Node;

typedef struct { uint32_t site; } X8Flip;
typedef struct { uint8_t* at; uint32_t target; int table; } X8Fix;

typedef struct {
    uint8_t* base; uint32_t lo, hi;     // the code section
    uint8_t* tag;                       // per byte: XT_*
    int8_t*  memo;                      // per byte: 0 not analysed, 1 in progress, 2 failed, 10 + delta
    int32_t* map;                       // per byte: node of the current walk + 1
    X8Node*  n; int nn;
    int      minimum, ret, fpu, has_cw; // results of a walk; ret: -100 none, -101 unknown
    uint32_t fail_site;
    X8Flip   flip[64]; int nflip;
    uint8_t *out, *p, *end;             // generated code
    X8Fix*   fix; int nfix;
    uint32_t tls;                       // fs offset of 5 doubles: slots 6, 7, two temporaries, saved state
    int      keep;                      // the flags are in use at the entry
    int      mode, typed, inner;        // copy being made: XM_*; typed: n[].ty is valid; inner: called by other copies
    uint32_t* map2;                     // per byte: address of the inner copy
    uint8_t* plan;                      // per byte: XP_* of the function that starts there
    X8Fix*   back; int nback;           // jumps to the raw copy after a call that changed the mode; target: index in n
    X8Fix*   link; int nlink;           // calls of inner copies
} X8;

static const __attribute__((aligned(16))) uint64_t x8_abs[2]  = { 0x7FFFFFFFFFFFFFFFull, 0x7FFFFFFFFFFFFFFFull };
static const __attribute__((aligned(16))) uint64_t x8_sign[2] = { 0x8000000000000000ull, 0x8000000000000000ull };
static const double x8_const[7] = { 1.0, 3.321928094887362348, 1.442695040888963407, 3.141592653589793238, 0.301029995663981195, 0.693147180559945309, 0.0 };

// ---------------------------------------------------------------------------------------------- decoder

static int x8_modrm_len(const uint8_t* m)
{
    int mod = m[0] >> 6, rm = m[0] & 7, n = 1;
    if (mod == 3) return 1;
    if (rm == 4) { n++; if (mod == 0 && (m[1] & 7) == 5) n += 4; }
    else if (mod == 0 && rm == 5) n += 4;
    return n + (mod == 1 ? 1 : mod == 2 ? 4 : 0);
}

// lit une instruction du plugin pour savoir ce que c
static void x8_decode(uint32_t addr, X8Ins* i)
{
    const uint8_t* s = (const uint8_t*)(uintptr_t)addr; const uint8_t* p = s;
    int o16 = 0, imm = 0, modrm = 0;
    memset(i, 0, sizeof *i);
    i->addr = addr; i->kind = XK_PLAIN;
    for (; p - s < 6; p++) {
        if (*p == 0x66) o16 = 1;
        else if (*p != 0xF2 && *p != 0xF3 && *p != 0xF0 && *p != 0x26 && *p != 0x2E && *p != 0x36 && *p != 0x3E && *p != 0x64 && *p != 0x65) break;
        i->pfx = *p;
    }
    int z = o16 ? 2 : 4;
    if (*p == 0x67) goto bad;
    uint8_t b = *p++;
    if (b == 0x0F) {
        i->two = 1; b = *p++;
        if (b == 0x38) { p++; modrm = 1; }
        else if (b == 0x3A) { p++; modrm = 1; imm = 1; }
        else if (b >= 0x80 && b <= 0x8F) { if (o16) goto bad; imm = 4; i->kind = XK_JCC; }
        else if (b == 0x0B) i->kind = XK_STOP;
        else if (b == 0x05 || b == 0x06 || b == 0x08 || b == 0x09 || (b >= 0x30 && b <= 0x37) || b == 0x77 || b == 0xA0 || b == 0xA1 || b == 0xA2
                 || b == 0xA8 || b == 0xA9 || b == 0xAA || (b >= 0xC8 && b <= 0xCF)) ;
        else { modrm = 1; if ((b >= 0x70 && b <= 0x73) || b == 0xA4 || b == 0xAC || b == 0xBA || b == 0xC2 || (b >= 0xC4 && b <= 0xC6)) imm = 1; }
    } else if (b < 0x40) {
        int l = b & 7;
        if (l < 4) modrm = 1; else if (l == 4) imm = 1; else if (l == 5) imm = z;
    } else if (b < 0x60) ;
    else if (b == 0x62 || b == 0x63) modrm = 1;
    else if (b == 0x68) imm = z;
    else if (b == 0x69) { modrm = 1; imm = z; }
    else if (b == 0x6A) imm = 1;
    else if (b == 0x6B) { modrm = 1; imm = 1; }
    else if (b < 0x70) ;
    else if (b < 0x80) { imm = 1; i->kind = XK_JCC; }
    else if (b < 0x90) { modrm = 1; if (b == 0x81) imm = z; else if (b < 0x84) imm = 1; }
    else if (b == 0x9A || b == 0xEA) goto bad;
    else if (b < 0xA0) ;
    else if (b < 0xA4) imm = 4;
    else if (b == 0xA8) imm = 1;
    else if (b == 0xA9) imm = z;
    else if (b < 0xB0) ;
    else if (b < 0xB8) imm = 1;
    else if (b < 0xC0) imm = z;
    else if (b == 0xC0 || b == 0xC1) { modrm = 1; imm = 1; }
    else if (b == 0xC2) { imm = 2; i->kind = XK_RET; }
    else if (b == 0xC3) i->kind = XK_RET;
    else if (b == 0xC4 || b == 0xC5) { if (*p >= 0xC0) goto bad; modrm = 1; }
    else if (b == 0xC6) { modrm = 1; imm = 1; }
    else if (b == 0xC7) { modrm = 1; imm = z; }
    else if (b == 0xC8) imm = 3;
    else if (b == 0xC9) ;
    else if (b == 0xCA || b == 0xCB || b == 0xCF) goto bad;
    else if (b == 0xCC) i->kind = XK_STOP;
    else if (b == 0xCD) imm = 1;
    else if (b < 0xD0) ;
    else if (b < 0xD4) modrm = 1;
    else if (b < 0xD6) imm = 1;
    else if (b < 0xD8) ;
    else if (b < 0xE0) { modrm = 1; i->kind = XK_FPU; }
    else if (b < 0xE4) { imm = 1; i->kind = XK_BAD; }           // loop, jecxz: known length, not translated
    else if (b < 0xE8) imm = 1;
    else if (b == 0xE8) { imm = 4; i->kind = XK_CALL; }
    else if (b == 0xE9) { imm = 4; i->kind = XK_JMP; }
    else if (b == 0xEB) { imm = 1; i->kind = XK_JMP; }
    else if (b == 0xF6 || b == 0xF7) { modrm = 1; if (((*p >> 3) & 7) < 2) imm = b == 0xF6 ? 1 : z; }
    else if (b == 0xFE) modrm = 1;
    else if (b == 0xFF) {
        modrm = 1; int r = (*p >> 3) & 7;
        if (r == 2) i->kind = XK_CALLIND; else if (r == 4) i->kind = XK_JMPIND; else if (r == 3 || r == 5 || r == 7) goto bad;
    }
    i->op = b; i->opoff = (uint8_t)(p - s - 1);
    if (modrm) { i->has_modrm = 1; i->modrm = *p; p += x8_modrm_len(p); }
    if (i->kind == XK_JMP || i->kind == XK_JCC || i->kind == XK_CALL || i->kind == XK_BAD) {
        int32_t d; if (imm == 1) d = (int8_t)*p; else memcpy(&d, p, 4);
        i->target = addr + (uint32_t)(p - s) + (uint32_t)imm + (uint32_t)d;
    }
    i->len = (uint8_t)(p - s + imm);
    if (o16 && i->kind != XK_PLAIN) i->kind = XK_BAD;
    if (i->pfx && i->kind == XK_FPU) i->kind = XK_BAD;
    return;
bad:
    i->kind = XK_BAD; i->len = 1;
}

// touches mmx / xmm registers (or is an extension this file does not know)
static int x8_is_simd(const X8Ins* i)
{
    if (!i->two) return 0;
    uint8_t b = i->op;
    return b == 0x38 || b == 0x3A || (b >= 0x10 && b <= 0x17) || (b >= 0x28 && b <= 0x2F) || (b >= 0x50 && b <= 0x7F) || b == 0xAE
        || b == 0xC2 || (b >= 0xC4 && b <= 0xC6) || b >= 0xD0;
}

// ---------------------------------------------------------------------------------------------- x87 effects

enum { XF_BAD = -1, XF_SSE = 0, XF_REAL = 1, XF_FNSTSW = 2, XF_CMP = 3, XF_COPY = 4 };  // REAL: run by the FPU; COPY: no stack use
typedef struct { int kind, use, delta; } X8Fx;

static X8Fx x8_effect(const X8Ins* i, int has_cw)
{
    int r = (i->modrm >> 3) & 7, k = i->modrm & 7, mem = i->modrm < 0xC0;
    #define FX(a, u, d) return (X8Fx){ a, u, d }
    if (mem) switch (i->op) {
    case 0xD8: case 0xDC: case 0xDA: case 0xDE: {
        int kind = i->op == 0xDE ? XF_REAL : XF_SSE;
        if (r == 2 || r == 3) { if (i->op == 0xDE) FX(XF_BAD, 0, 0); FX(XF_CMP, 1, r == 3 ? -1 : 0); }
        FX(kind, 1, 0);
    }
    case 0xD9:
        if (r == 0) FX(XF_SSE, 0, 1);
        if (r == 2) FX(XF_SSE, 1, 0);
        if (r == 3) FX(XF_SSE, 1, -1);
        if (r == 5 || r == 7) FX(XF_COPY, 0, 0);                    // fldcw, fnstcw
        FX(XF_BAD, 0, 0);
    case 0xDB:
        if (r == 0) FX(XF_SSE, 0, 1);
        if (r == 1) FX(XF_SSE, 1, -1);
        if (r == 2) FX(has_cw ? XF_REAL : XF_SSE, 1, 0);
        if (r == 3) FX(has_cw ? XF_REAL : XF_SSE, 1, -1);
        if (r == 5) FX(XF_REAL, 0, 1);
        if (r == 7) FX(XF_REAL, 1, -1);
        FX(XF_BAD, 0, 0);
    case 0xDD:
        if (r == 0) FX(XF_SSE, 0, 1);
        if (r == 1) FX(XF_REAL, 1, -1);
        if (r == 2) FX(XF_SSE, 1, 0);
        if (r == 3) FX(XF_SSE, 1, -1);
        FX(XF_BAD, 0, 0);
    case 0xDF:
        if (r == 0 || r == 4 || r == 5) FX(XF_REAL, 0, 1);
        if (r == 2) FX(XF_REAL, 1, 0);
        FX(XF_REAL, 1, -1);
    }
    switch (i->op) {
    case 0xD8:
        if (r == 2 || r == 3) FX(XF_CMP, k + 1, r == 3 ? -1 : 0);
        FX(XF_SSE, k + 1, 0);
    case 0xD9:
        if (r == 0) FX(XF_SSE, k + 1, 1);
        if (r == 1) FX(XF_SSE, k + 1, 0);
        switch (i->modrm) {
        case 0xD0: FX(XF_COPY, 0, 0);
        case 0xE0: case 0xE1: case 0xFA: FX(XF_SSE, 1, 0);
        case 0xE4: FX(XF_CMP, 1, 0);
        case 0xE8: case 0xE9: case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE: FX(XF_SSE, 0, 1);
        case 0xF0: case 0xFC: case 0xFE: case 0xFF: FX(XF_REAL, 1, 0);
        case 0xF1: case 0xF3: case 0xF9: FX(XF_REAL, 2, -1);
        case 0xF2: case 0xF4: case 0xFB: FX(XF_REAL, 1, 1);
        case 0xFD: FX(XF_REAL, 2, 0);
        }
        FX(XF_BAD, 0, 0);
    case 0xDA:
        if (i->modrm == 0xE9) FX(XF_CMP, 2, -2);
        if (r < 4) FX(XF_REAL, k + 1, 0);
        FX(XF_BAD, 0, 0);
    case 0xDB:
        if (i->modrm == 0xE2) FX(XF_COPY, 0, 0);
        if (r == 5 || r == 6) FX(XF_SSE, k + 1, 0);
        if (r < 4) FX(XF_REAL, k + 1, 0);
        FX(XF_BAD, 0, 0);
    case 0xDC:
        if (r == 2 || r == 3) FX(XF_BAD, 0, 0);
        FX(XF_SSE, k + 1, 0);
    case 0xDD:
        if (r == 2) FX(XF_SSE, k + 1, 0);
        if (r == 3) FX(XF_SSE, k + 1, -1);
        if (r == 4) FX(XF_CMP, k + 1, 0);
        if (r == 5) FX(XF_CMP, k + 1, -1);
        FX(XF_BAD, 0, 0);
    case 0xDE:
        if (i->modrm == 0xD9) FX(XF_CMP, 2, -2);
        if (r == 2 || r == 3 || k == 0) FX(XF_BAD, 0, 0);
        FX(XF_SSE, k + 1, -1);
    case 0xDF:
        if (i->modrm == 0xE0) FX(XF_FNSTSW, 0, 0);
        if (r == 5 || r == 6) FX(XF_SSE, k + 1, -1);
        FX(XF_BAD, 0, 0);
    }
    FX(XF_BAD, 0, 0);
    #undef FX
}

// ---------------------------------------------------------------------------------------------- analysis

static int x8_in(const X8* x, uint32_t a) { return a >= x->lo && a < x->hi; }
static uint8_t* x8_tag(const X8* x, uint32_t a) { return &x->tag[a - x->lo]; }
static int x8_analyse(X8* x, uint32_t entry, int level);

static int x8_jump_table(const X8Ins* i, uint32_t* t)               // jmp *table(,%reg,4)
{
    const uint8_t* m = (const uint8_t*)(uintptr_t)i->addr + i->opoff + 1;
    if (i->pfx || m[0] != 0x24 || (m[1] & 0xC7) != 0x85) return 0;
    memcpy(t, m + 2, 4);
    return 1;
}
static uint32_t x8_table_entry(const X8* x, uint32_t t, int k)
{
    uint32_t a = t + 4u * (uint32_t)k, v;
    if (!x8_in(x, a) || !x8_in(x, a + 3) || k > 1023 || !(*x8_tag(x, a) & XT_RELOC) || (k && (*x8_tag(x, a) & XT_TABLE))) return 0;
    memcpy(&v, (void*)(uintptr_t)a, 4);
    return x8_in(x, v) ? v : 0;
}

// Three helpers of Microsoft's C library contain SSE code, so they cannot be analysed, but what they do to the x87 stack is
// fixed: float to integer, and functions with one (exp ...) or two (pow ...) arguments on the stack. Returns the number of
// values they use, 0 = something else; *delta is the change of the depth.
// des fonctions de microsoft quon reconnait direct. sans ca un seul preset (CL Angels Harp) bouffait 70% du cpu
static int x8_library(const X8* x, uint32_t entry, int* delta)
{
    static const uint8_t ftol[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x83, 0xE4, 0xF8, 0xDD, 0x1C, 0x24, 0xF2, 0x0F, 0x2C, 0x04, 0x24, 0xC9, 0xC3 };
    static const uint8_t math[] = { 0x83, 0xEC, 0x08, 0x0F, 0xAE, 0x5C, 0x24, 0x04 };
    static const uint8_t one[]  = { 0x83, 0xEC, 0x0C, 0xDD, 0x14, 0x24 };
    static const uint8_t two[]  = { 0x83, 0xEC, 0x14, 0xD9, 0xC9, 0xDD, 0x1C, 0x24, 0xDD, 0x54, 0x24, 0x08 };
    const uint8_t* b = (const uint8_t*)(uintptr_t)entry;                    // cmpl $0,mem; je other
    if (!x8_in(x, entry) || !x8_in(x, entry + 192) || b[0] != 0x83 || b[1] != 0x3D || b[6] || b[7] != 0x74 || b[8] >= 0x80) return 0;
    const uint8_t *next = b + 9, *other = next + b[8];
    if (!memcmp(next, ftol, sizeof ftol)) { *delta = -1; return 1; }
    if (memcmp(next, math, sizeof math)) return 0;
    if (!memcmp(other, one, sizeof one)) { *delta = 0; return 1; }
    if (!memcmp(other, two, sizeof two)) { *delta = -1; return 2; }
    return 0;
}

typedef struct { uint32_t a; int d, last; } X8Work;

// follows all paths from entry; 1 = the stack depth is known everywhere. neg: the function may use its caller's values.
// suit tous les chemins de la fonction, si on est pas sur a 100% on y touche pas
static int x8_walk(X8* x, uint32_t entry, int neg)
{
    static X8Work w[X8_MAXINS]; int nw = 0;
    for (int k = 0; k < x->nn; k++) x->map[x->n[k].i.addr - x->lo] = 0;
    x->nn = 0; x->minimum = 0; x->ret = -100; x->fpu = 0; x->has_cw = 0; x->fail_site = 0;
    w[nw++] = (X8Work){ entry, 0, 0 };
    while (nw) {
        X8Work c = w[--nw];
        for (;;) {
            #define FAIL do { x->fail_site = (uint32_t)c.last; return 0; } while (0)
            #define PUSH(t) do { if (nw >= X8_MAXINS) return 0; w[nw++] = (X8Work){ (t), c.d, c.last }; } while (0)
            if (!x8_in(x, c.a) || !x8_in(x, c.a + 16)) return 0;
            int m = x->map[c.a - x->lo];
            if (m) { if (x->n[m - 1].depth != c.d) { if (!c.last) c.last = x->n[m - 1].last; FAIL; } break; }
            if (x->nn >= X8_MAXINS) return 0;
            X8Node* n = &x->n[x->nn++];
            memset(n, 0, sizeof *n);
            x->map[c.a - x->lo] = x->nn;
            x8_decode(c.a, &n->i);
            n->depth = (int8_t)c.d; n->last = c.last;
            X8Ins* i = &n->i;
            uint32_t next = c.a + i->len;
            if (i->kind == XK_BAD || x8_is_simd(i)) return 0;
            if (i->kind == XK_FPU) {
                X8Fx f = x8_effect(i, 0);
                if (f.kind == XF_BAD) return 0;
                x->fpu++;
                if (i->op == 0xD9 && i->modrm < 0xC0 && ((i->modrm >> 3) & 7) == 5) x->has_cw = 1;
                if (c.d - f.use < x->minimum) x->minimum = c.d - f.use;
                if (!neg && c.d < f.use) FAIL;
                c.d += f.delta;
                if (c.d > 8 || c.d < -8) FAIL;
            } else if (i->kind == XK_RET) {
                if (x->ret != -100 && x->ret != -101 && x->ret != c.d) FAIL;
                if (!neg && c.d != 0 && c.d != 1) FAIL;
                x->ret = c.d; break;
            } else if (i->kind == XK_STOP) break;
            else if (i->kind == XK_JCC) PUSH(i->target);
            else if (i->kind == XK_JMP) {
                if (x8_in(x, i->target) && i->target != entry && (*x8_tag(x, i->target) & XT_CALLED)) {     // tail call
                    if (c.d) return 0;
                    n->unknown = 2; if (x->ret == -100) x->ret = -101;
                    break;
                }
                next = i->target;
            } else if (i->kind == XK_JMPIND) {
                uint32_t t, v;
                if (!x8_jump_table(i, &t)) { if (c.d) return 0; if (x->ret == -100) x->ret = -101; break; }
                int k = 0;
                for (; (v = x8_table_entry(x, t, k)) != 0; k++) PUSH(v);
                if (!k) return 0;
                break;
            } else if (i->kind == XK_CALL || i->kind == XK_CALLIND) {
                int known = i->kind == XK_CALL && x8_in(x, i->target) ? x->memo[i->target - x->lo] : 2;
                int lib = 0, use = i->kind == XK_CALL ? x8_library(x, i->target, &lib) : 0;
                if (use) {
                    if (c.d < use && !neg) FAIL;
                    if (c.d - use < x->minimum) x->minimum = c.d - use;
                    n->delta = (int8_t)lib;
                } else if (known >= 5) n->delta = (int8_t)(known - 10);
                else {
                    n->unknown = 1; c.last = (int)c.a;
                    for (int k = 0; k < x->nflip; k++) if (x->flip[k].site == c.a) n->delta = 1;
                }
                if (c.d + n->delta < 0 && !neg) return 0;
                c.d += n->delta;
                if (c.d < x->minimum) x->minimum = c.d;
                if (c.d > 7) FAIL;
            }
            c.a = next;
        }
    }
    return 1;
}

// walks with guesses for calls whose result is not known (0 = nothing on the x87 stack, else one value)
static int x8_solve(X8* x, uint32_t entry, int neg)
{
    x->nflip = 0;
    for (;;) {
        if (x8_walk(x, entry, neg)) return 1;
        uint32_t s = x->fail_site;
        if (!s || x->nflip >= 64) return 0;
        for (int k = 0; k < x->nflip; k++) if (x->flip[k].site == s) return 0;
        x->flip[x->nflip++].site = s;
    }
}

// what a call of entry does to the depth of the x87 stack: in memo
static int x8_analyse(X8* x, uint32_t entry, int level)
{
    int8_t* m = &x->memo[entry - x->lo];
    if (*m) return *m;
    *m = 1;
    // callees first
    if (level < 40) {
        uint32_t todo[256]; int nt = 0;
        x->nflip = 0; x8_walk(x, entry, 1);                         // also a failed walk names the callees it met
        for (int k = 0; k < x->nn && nt < 256; k++)
            if (x->n[k].i.kind == XK_CALL && x8_in(x, x->n[k].i.target) && !x->memo[x->n[k].i.target - x->lo]) todo[nt++] = x->n[k].i.target;
        for (int k = 0; k < nt; k++) x8_analyse(x, todo[k], level + 1);
    }
    int ok = x8_solve(x, entry, 1) && x->ret >= -4 && x->ret <= 1;
    if (ok && x->ret != 0) for (int k = 0; k < x->nn; k++) if (x->n[k].unknown) ok = 0;    // a guess is not a fact
    if (ok && x->ret == 0) for (int k = 0; k < x->nn; k++) if (x->n[k].unknown) ok = 0;
    *m = (int8_t)(ok ? 10 + x->ret : 2);
    return *m;
}

// ---------------------------------------------------------------------------------------------- code generation

static void e1(X8* x, int b) { *x->p++ = (uint8_t)b; }
static void e4(X8* x, uint32_t v) { memcpy(x->p, &v, 4); x->p += 4; }
static void e_rr(X8* x, int pfx, int op, int reg, int rm) { if (pfx) e1(x, pfx); e1(x, 0x0F); e1(x, op); e1(x, 0xC0 | reg << 3 | rm); }
static void e_abs(X8* x, int pfx, int op, int reg, const void* a) { if (pfx) e1(x, pfx); e1(x, 0x0F); e1(x, op); e1(x, 0x05 | reg << 3); e4(x, (uint32_t)(uintptr_t)a); }
static void e_fs(X8* x, int pfx, int op, int reg, int t) { e1(x, 0x64); if (pfx) e1(x, pfx); e1(x, 0x0F); e1(x, op); e1(x, 0x05 | reg << 3); e4(x, x->tls + 8u * (uint32_t)t); }
static void e_mem(X8* x, int pfx, int op, int reg, const X8Ins* i)          // the memory operand of i
{
    const uint8_t* m = (const uint8_t*)(uintptr_t)i->addr + i->opoff + 1;
    int n = x8_modrm_len(m);
    if (pfx) e1(x, pfx);
    e1(x, 0x0F); e1(x, op); e1(x, (m[0] & 0xC7) | reg << 3);
    memcpy(x->p, m + 1, (size_t)n - 1); x->p += n - 1;
}
static void e_raw(X8* x, const X8Ins* i) { memcpy(x->p, (void*)(uintptr_t)i->addr, i->len); x->p += i->len; }

static void s_load(X8* x, int xmm, int slot)
{
    if (slot >= X8_REGS) e_fs(x, 0xF2, 0x10, xmm, slot - X8_REGS);
    else if (slot != xmm) e_rr(x, 0, 0x28, xmm, slot);
}
static void s_store(X8* x, int slot, int xmm)
{
    if (slot >= X8_REGS) e_fs(x, 0xF2, 0x11, xmm, slot - X8_REGS);
    else if (slot != xmm) e_rr(x, 0, 0x28, slot, xmm);
}
static int s_reg(X8* x, int slot, int scratch) { if (slot < X8_REGS) return slot; s_load(x, scratch, slot); return scratch; }

static void fs_x87(X8* x, int store, int t) { e1(x, 0x64); e1(x, 0xDD); e1(x, store ? 0x1D : 0x05); e4(x, x->tls + 8u * (uint32_t)t); }
static const __attribute__((aligned(16))) uint32_t x8_abs1[4]  = { 0x7FFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
static const __attribute__((aligned(16))) uint32_t x8_sign1[4] = { 0x80000000u, 0, 0, 0 };
static const float x8_one1 = 1.0f;

static void fs_x87s(X8* x, int store, int t) { e1(x, 0x64); e1(x, 0xD9); e1(x, store ? 0x1D : 0x05); e4(x, x->tls + 8u * (uint32_t)t); }
static void s_push_real(X8* x, int slot)                                    // slot -> real x87 stack
{
    if (slot >= X8_REGS) { fs_x87(x, 0, slot - X8_REGS); return; }
    e_fs(x, 0xF2, 0x11, slot, 2); fs_x87(x, 0, 2);
}
static void s_pop_real(X8* x, int slot)
{
    if (slot >= X8_REGS) { fs_x87(x, 1, slot - X8_REGS); return; }
    fs_x87(x, 1, 2); e_fs(x, 0xF2, 0x10, slot, 2);
}

// larrondi doit etre exactement le meme que loriginal, sinon c plus le meme son
static void e_round(X8* x, int r)                                           // 24-bit precision
{
    if (x->mode == XM_TRUNC) { e_rr(x, 0xF2, 0x5A, r, r); e_rr(x, 0xF3, 0x5A, r, r); }
}
static void e_leave(X8* x)                                                  // to code that is not ours
{
    if (x->mode == XM_TRUNC) e_fs(x, 0, 0xAE, 2, 4);                        // ldmxcsr
}
static void e_enter(X8* x)
{
    if (x->mode == XM_TRUNC) e_abs(x, 0, 0xAE, 2, &x8_mxcsr_trunc);
}

static const uint8_t x8_sse_op[8] = { 0x58, 0x59, 0, 0, 0x5C, 0x5C, 0x5E, 0x5E };

// the memory operand as a double in xmm
static void m_load(X8* x, int xmm, const X8Ins* i)
{
    switch (i->op) {
    case 0xD8: case 0xD9: e_mem(x, 0xF3, 0x10, xmm, i); e_rr(x, 0xF3, 0x5A, xmm, xmm); break;       // movss, cvtss2sd
    case 0xDA: case 0xDB: e_rr(x, 0, 0x57, xmm, xmm); e_mem(x, 0xF2, 0x2A, xmm, i); break;          // cvtsi2sd
    default: e_mem(x, 0xF2, 0x10, xmm, i); break;                                                   // movsd
    }
}

// slot dst = a op b, where a or b is dst; b < 0: xmm7
static void s_arith(X8* x, int op, int dst, int a, int b)
{
    int o = x8_sse_op[op];
    if (dst != a && op < 2) { int t = a; a = b; b = t; }                    // commutative
    int r;
    if (dst == a) r = s_reg(x, a, 6); else { if (a < 0) e_rr(x, 0, 0x28, 6, 7); else s_load(x, 6, a); r = 6; }
    if (b < 0) e_rr(x, 0xF2, o, r, 7);
    else if (b < X8_REGS) e_rr(x, 0xF2, o, r, b);
    else e_fs(x, 0xF2, o, r, b - X8_REGS);
    e_round(x, r);
    s_store(x, dst, r);
}

static void cmp_operands(X8* x, const X8Ins* i, int top, int* a, int* b)    // registers that hold st(0) and the other value
{
    *a = s_reg(x, top, 6);
    if (i->modrm < 0xC0) { m_load(x, 7, i); *b = 7; }
    else if (i->op == 0xD9) { e_rr(x, 0, 0x57, 7, 7); *b = 7; }             // ftst
    else {
        int k = i->op == 0xDE || i->op == 0xDA ? 1 : i->modrm & 7;
        *b = s_reg(x, top - k, 7);
    }
}

static void g_fpu(X8* x, X8Node* n, X8Node* pair)
{
    const X8Ins* i = &n->i;
    X8Fx f = x8_effect(i, x->has_cw);
    int d = n->depth, top = d - 1, r = (i->modrm >> 3) & 7, k = i->modrm & 7, mem = i->modrm < 0xC0;
    if (f.kind == XF_COPY) { e_raw(x, i); return; }
    if (f.kind == XF_REAL) {
        for (int s = d - f.use; s < d; s++) s_push_real(x, s);
        e_raw(x, i);
        for (int s = d + f.delta - 1; s >= d - f.use; s--) s_pop_real(x, s);
        return;
    }
    if (f.kind == XF_CMP) {
        if (n->fused == 1) return;                                          // done at the fnstsw right after it
        int a, b; cmp_operands(x, i, top, &a, &b);
        e_fs(x, 0xF2, 0x11, a, 2); e_fs(x, 0xF2, 0x11, b, 3);
        return;
    }
    if (f.kind == XF_FNSTSW) {                                              // ZF, PF, CF of ucomisd are C3, C2, C0 in AH after lahf
        if (n->fused == 1) { int a, b; cmp_operands(x, &pair->i, pair->depth - 1, &a, &b); e_rr(x, 0x66, 0x2E, a, b); }
        else {
            if (n->fused == 3) e1(x, 0x9C);                                 // pushfl
            e_fs(x, 0xF2, 0x10, 6, 2); e_fs(x, 0x66, 0x2E, 6, 3);
        }
        e1(x, 0x9F);
        if (n->fused == 3) e1(x, 0x9D);                                     // popfl
        return;
    }
    if (mem) switch (i->op) {
    case 0xD8: case 0xDA: case 0xDC:
        m_load(x, 7, i);
        if (r == 5 || r == 7) s_arith(x, r, top, -1, top); else s_arith(x, r, top, top, -1);
        return;
    case 0xD9: case 0xDB: case 0xDD:
        if (r == 0) { int t = d < X8_REGS ? d : 6; m_load(x, t, i); s_store(x, d, t); return; }
        {
            int s = s_reg(x, top, 6);
            if (i->op == 0xD9) { e_rr(x, 0xF2, 0x5A, 7, s); e_mem(x, 0xF3, 0x11, 7, i); }           // cvtsd2ss, movss
            else if (i->op == 0xDD) e_mem(x, 0xF2, 0x11, s, i);
            else { e_rr(x, r == 1 || x->mode == XM_TRUNC ? 0x66 : 0xF2, 0xE6, 7, s); e_mem(x, 0x66, 0x7E, 7, i); }         // cvt(t)pd2dq, movd
        }
        return;
    }
    switch (i->op) {
    case 0xD8:
        if (r == 5 || r == 7) s_arith(x, r, top, top - k, top); else s_arith(x, r, top, top, top - k);
        return;
    case 0xDC: case 0xDE:                                                   // the other way round: E0 = st(0) - st(i)
        if (r == 4 || r == 6) s_arith(x, r, top - k, top, top - k); else s_arith(x, r, top - k, top - k, top);
        return;
    case 0xDB: case 0xDF: {                                                 // f(u)comi(p)
        int a = s_reg(x, top, 6), b = s_reg(x, top - k, 7);
        e_rr(x, 0x66, 0x2E, a, b);
        return;
    }
    case 0xDD:                                                              // fst(p) st(i)
        if (k) { int s = s_reg(x, top, 6); s_store(x, top - k, s); }
        return;
    case 0xD9:
        if (r == 0) { int t = d < X8_REGS ? d : 6; s_load(x, t, top - k); s_store(x, d, t); return; }
        if (r == 1) { if (k) { s_load(x, 6, top); s_load(x, 7, top - k); s_store(x, top, 7); s_store(x, top - k, 6); } return; }
        if (i->modrm == 0xE0 || i->modrm == 0xE1 || i->modrm == 0xFA) {
            int s = s_reg(x, top, 6);
            if (i->modrm == 0xE0) e_abs(x, 0, 0x57, s, x8_sign);
            else if (i->modrm == 0xE1) e_abs(x, 0, 0x54, s, x8_abs);
            else { e_rr(x, 0xF2, 0x51, s, s); e_round(x, s); }
            s_store(x, top, s);
            return;
        }
        { int t = d < X8_REGS ? d : 6; e_abs(x, 0xF2, 0x10, t, &x8_const[i->modrm - 0xE8]); s_store(x, d, t); }
        return;
    }
}

// ---- the same in truncate mode with singles where the value is one

static int ty_set(int ty, int slot, int single) { return single ? ty | 1 << slot : ty & ~(1 << slot); }

// which slots hold singles after n, if ty holds before it
static int x8_type_after(const X8* x, const X8Node* n, int ty)
{
    const X8Ins* i = &n->i;
    int d = n->depth, top = d - 1, r = (i->modrm >> 3) & 7, k = i->modrm & 7, mem = i->modrm < 0xC0;
    if (i->kind == XK_CALL || i->kind == XK_CALLIND) {
        int lib = 0, use = i->kind == XK_CALL ? x8_library(x, i->target, &lib) : 0;
        if (use) return ty_set(ty, d - use, 0) & ((1 << (d + lib)) - 1);    // a result of pow ... is a double
        if (n->delta < 1) return ty;
        int p = i->kind == XK_CALL && x8_in(x, i->target) ? x->plan[i->target - x->lo] : 0;
        return ty_set(ty, d, (p & XP_INNER) && (p & XP_SINGLE));
    }
    if (i->kind != XK_FPU) return ty;
    X8Fx f = x8_effect(i, x->has_cw);
    int nd = d + f.delta;
    if (f.kind == XF_REAL) {
        if (!(mem && f.delta <= 0 && i->op != 0xDE && i->op != 0xDA)) for (int s = d - f.use; s < nd; s++) ty = ty_set(ty, s, 0);
    } else if (f.kind == XF_SSE) {
        if (mem) switch (i->op) {
        case 0xD8: case 0xDA: case 0xDC: ty = ty_set(ty, top, 1); break;
        default: if (r == 0) ty = ty_set(ty, d, i->op == 0xD9);
        } else switch (i->op) {
        case 0xD8: ty = ty_set(ty, top, 1); break;
        case 0xDC: case 0xDE: ty = ty_set(ty, top - k, 1); break;
        case 0xDD: ty = ty_set(ty, top - k, ty >> top & 1); break;
        case 0xD9:
            if (r == 0) ty = ty_set(ty, d, ty >> (top - k) & 1);
            else if (r == 1) { int a = ty >> top & 1, b = ty >> (top - k) & 1; ty = ty_set(ty_set(ty, top, b), top - k, a); }
            else if (i->modrm == 0xFA) ty = ty_set(ty, top, 1);
            else if (i->modrm >= 0xE8) ty = ty_set(ty, d, i->modrm == 0xE8 || i->modrm == 0xEE);
        }
    }
    return ty & ((1 << (nd > 0 ? nd : 0)) - 1);
}

// 1 = each slot has one type at each instruction. n is sorted.
static int x8_types(X8* x, uint32_t entry)
{
    static int w[X8_MAXINS]; int nw = 0;
    for (int k = 0; k < x->nn; k++) x->n[k].ty = -1;
    int e = x->map[entry - x->lo] - 1;
    x->n[e].ty = 0; w[nw++] = e;
    #define FLOW(a) do { int m_ = x->map[(a) - x->lo] - 1; if (m_ < 0) return 0; if (x->n[m_].ty < 0) { x->n[m_].ty = after; w[nw++] = m_; } else if (x->n[m_].ty != after) return 0; } while (0)
    while (nw) {
        X8Node* n = &x->n[w[--nw]]; const X8Ins* i = &n->i; uint32_t t, v;
        int after = x8_type_after(x, n, n->ty);
        if (i->kind == XK_RET || i->kind == XK_STOP) continue;
        if (i->kind == XK_JMP) { if (n->unknown != 2) FLOW(i->target); continue; }
        if (i->kind == XK_JMPIND) { if (x8_jump_table(i, &t)) for (int k = 0; (v = x8_table_entry(x, t, k)) != 0; k++) FLOW(v); continue; }
        if (i->kind == XK_JCC) FLOW(i->target);
        FLOW(i->addr + i->len);
    }
    #undef FLOW
    return 1;
}

static void t_push_real(X8* x, int slot, int ty)
{
    if (!(ty >> slot & 1)) { s_push_real(x, slot); return; }
    if (slot >= X8_REGS) { fs_x87s(x, 0, slot - X8_REGS); return; }
    e_fs(x, 0xF3, 0x11, slot, 2); fs_x87s(x, 0, 2);
}
static void t_pop_real(X8* x, int slot, int ty)
{
    if (!(ty >> slot & 1)) { s_pop_real(x, slot); return; }
    if (slot >= X8_REGS) { fs_x87s(x, 1, slot - X8_REGS); return; }
    fs_x87s(x, 1, 2); e_fs(x, 0xF3, 0x10, slot, 2);
}
static int t_double(X8* x, int slot, int ty, int scratch)                   // the slot's value as a double in a register
{
    int r = s_reg(x, slot, scratch);
    if (ty >> slot & 1) { e_rr(x, 0xF3, 0x5A, scratch, r); r = scratch; }
    return r;
}

static void t_arith(X8* x, const X8Ins* i, int op, int dst, int a, int b, int ty)   // a or b < 0: the memory operand
{
    int o = x8_sse_op[op], m1 = i->op == 0xD8, s = (a < 0 ? m1 : ty >> a & 1) && (b < 0 ? m1 : ty >> b & 1);
    if (!s) {
        int ra = 6, rb = 7;
        if (a < 0) m_load(x, 6, i); else ra = t_double(x, a, ty, 6);
        if (b < 0) m_load(x, 7, i); else rb = t_double(x, b, ty, 7);
        if (ra != 6) e_rr(x, 0, 0x28, 6, ra);
        e_rr(x, 0xF2, o, 6, rb); e_rr(x, 0xF2, 0x5A, 6, 6);
        s_store(x, dst, 6);
        return;
    }
    if (dst != a && op < 2) { int t = a; a = b; b = t; }
    int r = 6;
    if (a < 0) e_mem(x, 0xF3, 0x10, 6, i); else if (a == dst) r = s_reg(x, a, 6); else s_load(x, 6, a);
    if (b < 0) e_mem(x, 0xF3, o, r, i);
    else if (b < X8_REGS) e_rr(x, 0xF3, o, r, b);
    else e_fs(x, 0xF3, o, r, b - X8_REGS);
    s_store(x, dst, r);
}

static void t_compare(X8* x, const X8Ins* i, int top, int ty, int to_memory)
{
    int mem = i->modrm < 0xC0, zero = !mem && i->op == 0xD9;
    int k = i->op == 0xDE || i->op == 0xDA ? 1 : i->modrm & 7, ts = ty >> top & 1;
    if (!to_memory && ts && (zero || (mem ? i->op == 0xD8 : ty >> (top - k) & 1))) {    // ucomiss
        int a = s_reg(x, top, 6);
        if (zero) { e_rr(x, 0, 0x57, 7, 7); e_rr(x, 0, 0x2E, a, 7); }
        else if (mem) e_mem(x, 0, 0x2E, a, i);
        else e_rr(x, 0, 0x2E, a, s_reg(x, top - k, 7));
        return;
    }
    int a = t_double(x, top, ty, 6), b = 7;
    if (zero) e_rr(x, 0, 0x57, 7, 7); else if (mem) m_load(x, 7, i); else b = t_double(x, top - k, ty, 7);
    if (to_memory) { e_fs(x, 0xF2, 0x11, a, 2); e_fs(x, 0xF2, 0x11, b, 3); } else e_rr(x, 0x66, 0x2E, a, b);
}

// la version rapide, c elle qui fait que les layers de nexus passent sans craquer
static void t_fpu(X8* x, X8Node* n, X8Node* pair)
{
    const X8Ins* i = &n->i;
    X8Fx f = x8_effect(i, x->has_cw);
    int d = n->depth, top = d - 1, r = (i->modrm >> 3) & 7, k = i->modrm & 7, mem = i->modrm < 0xC0, ty = n->ty;
    int single = d > 0 && (ty >> top & 1);
    if (f.kind == XF_COPY) { e_raw(x, i); return; }
    if (f.kind == XF_REAL) {
        int after = x8_type_after(x, n, ty);
        for (int s = d - f.use; s < d; s++) t_push_real(x, s, ty);
        e_raw(x, i);
        for (int s = d + f.delta - 1; s >= d - f.use; s--) t_pop_real(x, s, after);
        return;
    }
    if (f.kind == XF_CMP) { if (n->fused != 1) t_compare(x, i, top, ty, 1); return; }
    if (f.kind == XF_FNSTSW) {
        if (n->fused == 1) t_compare(x, &pair->i, pair->depth - 1, pair->ty, 0);
        else {
            if (n->fused == 3) e1(x, 0x9C);                                 // pushfl
            e_fs(x, 0xF2, 0x10, 6, 2); e_fs(x, 0x66, 0x2E, 6, 3);
        }
        e1(x, 0x9F);
        if (n->fused == 3) e1(x, 0x9D);                                     // popfl
        return;
    }
    if (mem) switch (i->op) {
    case 0xD8: case 0xDA: case 0xDC:
        if (r == 5 || r == 7) t_arith(x, i, r, top, -1, top, ty); else t_arith(x, i, r, top, top, -1, ty);
        return;
    default:
        if (r == 0) {
            int t = d < X8_REGS ? d : 6;
            if (i->op == 0xD9) e_mem(x, 0xF3, 0x10, t, i); else m_load(x, t, i);
            s_store(x, d, t);
            return;
        }
        {
            int s = s_reg(x, top, 6);
            if (i->op == 0xD9) { if (!single) { e_rr(x, 0xF2, 0x5A, 7, s); s = 7; } e_mem(x, 0xF3, 0x11, s, i); }
            else if (i->op == 0xDD) { if (single) { e_rr(x, 0xF3, 0x5A, 7, s); s = 7; } e_mem(x, 0xF2, 0x11, s, i); }
            else { if (single) e_rr(x, 0xF3, 0x5B, 7, s); else e_rr(x, 0x66, 0xE6, 7, s); e_mem(x, 0x66, 0x7E, 7, i); }     // cvttps2dq, cvttpd2dq
        }
        return;
    }
    switch (i->op) {
    case 0xD8: if (r == 5 || r == 7) t_arith(x, i, r, top, top - k, top, ty); else t_arith(x, i, r, top, top, top - k, ty); return;
    case 0xDC: case 0xDE: if (r == 4 || r == 6) t_arith(x, i, r, top - k, top, top - k, ty); else t_arith(x, i, r, top - k, top - k, top, ty); return;
    case 0xDB: case 0xDF:
        if (single && (ty >> (top - k) & 1)) { int a = s_reg(x, top, 6); e_rr(x, 0, 0x2E, a, s_reg(x, top - k, 7)); }
        else { int a = t_double(x, top, ty, 6); e_rr(x, 0x66, 0x2E, a, t_double(x, top - k, ty, 7)); }
        return;
    case 0xD9:
        if (!single || (i->modrm != 0xE0 && i->modrm != 0xE1 && i->modrm != 0xFA)) {
            if (i->modrm == 0xFA) { int a = s_reg(x, top, 6); e_rr(x, 0xF2, 0x51, 6, a); e_rr(x, 0xF2, 0x5A, 6, 6); s_store(x, top, 6); return; }
            if (i->modrm == 0xE8) { int t = d < X8_REGS ? d : 6; e_abs(x, 0xF3, 0x10, t, &x8_one1); s_store(x, d, t); return; }
            break;                                                          // copies and the rest: as with doubles
        }
        {
            int s = s_reg(x, top, 6);
            if (i->modrm == 0xE0) e_abs(x, 0, 0x57, s, x8_sign1);
            else if (i->modrm == 0xE1) e_abs(x, 0, 0x54, s, x8_abs1);
            else e_rr(x, 0xF3, 0x51, s, s);
            s_store(x, top, s);
        }
        return;
    }
    g_fpu(x, n, pair);
}

static int x8_by_addr(const void* a, const void* b) { uint32_t p = ((const X8Node*)a)->i.addr, q = ((const X8Node*)b)->i.addr; return p < q ? -1 : p > q; }

// fnstsw %ax is replaced with lahf, which is only right if the code looks at nothing but the comparison bits in AH.
// 0 = it is not, 1 = it is and sets the flags anew first, 2 = it is, but uses older flags before (they must be kept)
static int x8_status_first(X8* x, int k, int level);
static int x8_status_use_ok(X8* x, int k, int level)
{
    for (int j = k + 1; j < x->nn && j < k + 10; j++) {
        const X8Ins* i = &x->n[j].i;
        if (i->addr != x->n[j - 1].i.addr + x->n[j - 1].i.len || i->two) return 0;
        if (i->kind == XK_FPU) { if (x8_effect(i, 0).kind == XF_FNSTSW || i->op == 0xDB || i->op == 0xDF) return 0; continue; }
        if (i->kind == XK_JCC) {                                            // both ways must be fine
            int next = x->map[i->addr + i->len - x->lo] - 1, to = x->map[i->target - x->lo] - 1;
            if (level > 1 || next < 1 || to < 1) return 0;
            return x8_status_first(x, next, level + 1) && x8_status_first(x, to, level + 1) ? 2 : 0;
        }
        if (i->kind != XK_PLAIN) return 0;
        const uint8_t* b = (const uint8_t*)(uintptr_t)i->addr + i->opoff;
        switch (i->op) {
        case 0xF6: return i->modrm == 0xC4 && !(b[2] & ~0x45);              // test $imm,%ah
        case 0x9E: return 1;                                                // sahf
        case 0x80: return i->modrm == 0xE4 && !(b[2] & ~0x45);              // and $imm,%ah
        case 0x89: case 0x88: if (((i->modrm >> 3) & 3) == 0 && ((i->modrm >> 3) & 7) != 4) return 0; continue;
        case 0x8B: case 0x8D: if (((i->modrm >> 3) & 7) == 0 || i->modrm == 0xC0) return 0; continue;
        case 0xC7: continue;
        case 0x5B: case 0x5D: case 0x5E: case 0x5F: case 0x59: case 0x5A: continue;                  // pop, not %eax
        default: return 0;
        }
    }
    return 0;
}
// the same from instruction k on (not after it), which must not depend on the instruction before it in memory
static int x8_status_first(X8* x, int k, int level)
{
    const X8Ins* i = &x->n[k].i;
    if (i->kind == XK_PLAIN && !i->two && (i->op == 0xF6 || i->op == 0x80)) {
        const uint8_t* b = (const uint8_t*)(uintptr_t)i->addr + i->opoff;
        return i->modrm == (i->op == 0xF6 ? 0xC4 : 0xE4) && !(b[2] & ~0x45);
    }
    (void)level;
    return 0;
}

// si un preset bouffe trop de cpu c souvent ici que ca refuse une fonction, regarder la en premier
static int x8_prepare(X8* x, uint32_t entry)
{
    if (!x8_solve(x, entry, 0) || x->fpu < 3 || x->minimum < 0 || x->has_cw) return 0;   // has_cw: the mode changes inside
    // a guess of 0 with live values must be the only possible one
    uint32_t doubt[64]; int nd = 0;
    for (int k = 0; k < x->nn; k++) if (x->n[k].unknown == 1 && x->n[k].depth > 0) { if (x->n[k].delta || nd == 64) return 0; doubt[nd++] = x->n[k].i.addr; }
    if (nd) {
        X8Flip keep[64]; int nk = x->nflip; memcpy(keep, x->flip, sizeof keep);
        for (int k = 0; k < nd; k++) {
            if (nk >= 64) return 0;
            memcpy(x->flip, keep, sizeof keep); x->nflip = nk; x->flip[x->nflip++].site = doubt[k];
            if (x8_walk(x, entry, 0)) return 0;
        }
        memcpy(x->flip, keep, sizeof keep); x->nflip = nk;
        if (!x8_walk(x, entry, 0)) return 0;
    }
    qsort(x->n, (size_t)x->nn, sizeof *x->n, x8_by_addr);
    for (int k = 0; k < x->nn; k++) x->map[x->n[k].i.addr - x->lo] = k + 1;
    for (int k = 1; k < x->nn; k++) if (x->n[k - 1].i.addr + x->n[k - 1].i.len > x->n[k].i.addr) return 0;
    for (int k = 0; k < x->nn; k++) {
        const X8Ins* i = &x->n[k].i; uint32_t t, v;
        if ((i->kind == XK_JMP && x->n[k].unknown != 2) || i->kind == XK_JCC) x->n[x->map[i->target - x->lo] - 1].is_target = 1;
        if (i->kind == XK_JMPIND && x8_jump_table(i, &t)) for (int j = 0; (v = x8_table_entry(x, t, j)) != 0; j++) x->n[x->map[v - x->lo] - 1].is_target = 1;
    }
    // each comparison needs its fnstsw in the same straight piece of code, and the other way round
    for (int k = 0; k < x->nn; k++) {
        if (x->n[k].i.kind != XK_FPU) continue;
        int kind = x8_effect(&x->n[k].i, 0).kind;
        if (kind == XF_FNSTSW && !x->n[k].fused) return 0;
        if (kind != XF_CMP) continue;
        int j = k + 1, found = 0;
        for (; j < x->nn && j < k + 10; j++) {
            const X8Ins* i = &x->n[j].i;
            if (x->n[j].is_target || i->addr != x->n[j - 1].i.addr + x->n[j - 1].i.len) break;
            if (i->kind == XK_FPU) {
                X8Fx f = x8_effect(i, x->has_cw);
                if (f.kind == XF_FNSTSW) { found = 1; break; }
                if (f.kind != XF_SSE) break;                                // REAL uses the temporaries too
            } else if (i->kind != XK_PLAIN) break;
        }
        int use = found ? x8_status_use_ok(x, j, 0) : 0;
        if (!use) return 0;
        x->n[k].fused = x->n[j].fused = j == k + 1 ? 1 : 2;
        if (use == 2) { x->n[k].fused = 2; x->n[j].fused = 3; }             // 3: keep the flags
    }
    // the jump at the entry must not cover a place that something jumps to
    uint32_t a = entry;
    while (a < entry + 5) {
        int m = x->map[a - x->lo]; if (!m) return 0;
        if (a != entry && x->n[m - 1].is_target) return 0;
        a += x->n[m - 1].i.len;
    }
    for (a = entry + 1; a < entry + 5; a++) if (*x8_tag(x, a) & (XT_TARGET | XT_CALLED)) return 0;
    return 1;
}

static uint8_t* e_jcc(X8* x, int cc) { e1(x, 0x0F); e1(x, 0x80 | cc); e4(x, 0); return x->p - 4; }
static int x8_copy(X8* x, uint32_t entry)
{
    int raw = x->mode == XM_RAW, typed = x->mode == XM_TRUNC && x->typed;
    if (x->end - x->p < (ptrdiff_t)x->nn * 200 + 65536) return 0;
    x->nfix = 0;
    if (x->n[0].i.addr != entry) { e1(x, 0xE9); x->fix[x->nfix++] = (X8Fix){ x->p, entry, 0 }; e4(x, 0); }
    for (int k = 0; k < x->nn; k++) {
        X8Node* n = &x->n[k]; const X8Ins* i = &n->i; uint32_t t;
        n->out = x->p;
        int falls = 1;
        #define BRANCH(tgt) do { x->fix[x->nfix++] = (X8Fix){ x->p, (tgt), 0 }; e4(x, 0); } while (0)
        switch (i->kind) {
        case XK_PLAIN: e_raw(x, i); break;
        case XK_STOP: e_raw(x, i); falls = 0; break;
        case XK_FPU: if (raw) e_raw(x, i); else if (typed) t_fpu(x, n, k ? &x->n[k - 1] : 0); else g_fpu(x, n, k ? &x->n[k - 1] : 0); break;
        case XK_RET:
            if (x->inner) {                                                 // the value is in xmm0 as the plan says
                int is = typed && (n->ty & 1), want = (x->plan[entry - x->lo] & XP_SINGLE) != 0;
                if (n->depth == 1 && is != want) e_rr(x, is ? 0xF3 : 0xF2, 0x5A, 0, 0);     // to single: exact, see the plan
                e_raw(x, i); falls = 0; break;
            }
            if (n->depth == 1 && !raw) t_push_real(x, 0, typed ? n->ty : 0);
            e_leave(x); e_raw(x, i); falls = 0; break;
        case XK_JCC: e1(x, 0x0F); e1(x, 0x80 | (i->op & 15)); BRANCH(i->target); break;
        case XK_JMP:
            if (n->unknown == 2) e_leave(x);
            e1(x, 0xE9); falls = 0;
            if (n->unknown == 2) e4(x, i->target - (uint32_t)(uintptr_t)x->p - 4); else BRANCH(i->target);
            break;
        case XK_JMPIND:
            falls = 0;
            if (x8_jump_table(i, &t)) {
                const uint8_t* m = (const uint8_t*)(uintptr_t)i->addr + i->opoff + 1;
                uint32_t v; int c = 0; while (x8_table_entry(x, t, c)) c++;
                if (x->end - x->p < c * 4 + 65536 || x->nfix + c >= X8_MAXINS * 2) return 0;
                e1(x, 0xFF); e1(x, m[0]); e1(x, m[1]); e4(x, (uint32_t)(uintptr_t)x->p + 4);
                for (int j = 0; j < c; j++) { v = x8_table_entry(x, t, j); x->fix[x->nfix++] = (X8Fix){ x->p, v, 1 }; e4(x, 0); }
            } else { e_leave(x); e_raw(x, i); }
            break;
        case XK_CALL: case XK_CALLIND:
            if (!raw) for (int s = 0; s < n->depth; s++) t_push_real(x, s, typed ? n->ty : 0);
            if (x->mode == XM_TRUNC && i->kind == XK_CALL && x8_in(x, i->target) && (x->plan[i->target - x->lo] & XP_INNER) && n->delta == !!(x->plan[i->target - x->lo] & XP_VALUE)) {
                int p = x->plan[i->target - x->lo];
                if (x->nlink >= X8_MAXLINK) return 0;
                e1(x, 0xE8); x->link[x->nlink++] = (X8Fix){ x->p, i->target, 0 }; e4(x, 0);
                if (p & XP_VALUE) {
                    if ((p & XP_SINGLE) && !typed) e_rr(x, 0xF3, 0x5A, 0, 0);
                    s_store(x, n->depth, 0);
                }
                for (int s = n->depth - 1; s >= 0; s--) t_pop_real(x, s, typed ? n->ty : 0);
                break;
            }
            e_leave(x);
            if (i->kind == XK_CALL) { e1(x, 0xE8); e4(x, i->target - (uint32_t)(uintptr_t)x->p - 4); } else e_raw(x, i);
            if (raw) n->post = x->p;
            else {
                if (x->inner || x->nback + 1 >= X8_MAXINS) return 0;
                e1(x, 0x64); e1(x, 0xD9); e1(x, 0x3D); e4(x, x->tls + 36);  // fnstcw; cmpb: the usual values of the mode's high byte
                e1(x, 0x64); e1(x, 0x80); e1(x, 0x3D); e4(x, x->tls + 37); e1(x, x->mode == XM_TRUNC ? 0x0C : 0x02);
                x->back[x->nback++] = (X8Fix){ e_jcc(x, 5), (uint32_t)k, 0 };
                int lib = 0, use = i->kind == XK_CALL ? x8_library(x, i->target, &lib) : 0;
                if (n->delta == 1 || use + lib > 0) {                       // it returned a value: pow ... may give more bits than a double has
                    if (n->depth + n->delta > 7 || x->nback + 1 >= X8_MAXINS) return 0;
                    e1(x, 0x64); e1(x, 0xDD); e1(x, 0x15); e4(x, x->tls + 16);  // fstl tmp; fldl tmp; fucomip: unequal = go on with x87
                    e1(x, 0x64); e1(x, 0xDD); e1(x, 0x05); e4(x, x->tls + 16);
                    e1(x, 0xDF); e1(x, 0xE9);
                    x->back[x->nback++] = (X8Fix){ e_jcc(x, 5), (uint32_t)k, 0 };
                }
            }
            e_enter(x);
            if (!raw) for (int s = n->depth + n->delta - 1; s >= 0; s--) t_pop_real(x, s, typed ? x8_type_after(x, n, n->ty) : 0);
            break;
        }
        if (falls) {
            uint32_t next = i->addr + i->len;
            if (k + 1 >= x->nn || x->n[k + 1].i.addr != next) { e1(x, 0xE9); BRANCH(next); }
        }
        if (x->nfix > X8_MAXINS * 2 - 8) return 0;
        #undef BRANCH
    }
    for (int k = 0; k < x->nfix; k++) {
        int m = x->map[x->fix[k].target - x->lo];
        if (!m) return 0;
        uint32_t to = (uint32_t)(uintptr_t)x->n[m - 1].out, v = x->fix[k].table ? to : to - (uint32_t)(uintptr_t)x->fix[k].at - 4;
        memcpy(x->fix[k].at, &v, 4);
    }
    return 1;
}

static void e_here(X8* x, uint8_t* at) { uint32_t v = (uint32_t)(x->p - at) - 4; memcpy(at, &v, 4); }
static void e_test_cw(X8* x, int bits) { e1(x, 0x64); e1(x, 0xF6); e1(x, 0x05); e4(x, x->tls + 37); e1(x, bits); }   // high byte of the control word

// the entry looks at the control word and goes to one of the three copies
static uint8_t* x8_translate(X8* x, uint32_t entry)
{
    if (x->end - x->p < 65536) return 0;
    x->p = (uint8_t*)(((uintptr_t)x->p + 15) & ~(uintptr_t)15);
    uint8_t *start = x->p, *raw[5], *other;
    if (x->keep) e1(x, 0x9C);                                               // pushfl; each copy starts with popfl
    e1(x, 0x64); e1(x, 0xD9); e1(x, 0x3D); e4(x, x->tls + 36);              // fnstcw
    e_test_cw(x, 0x0C); other = e_jcc(x, 5);
    e_test_cw(x, 0x02); raw[0] = e_jcc(x, 4);
    e_test_cw(x, 0x01); raw[4] = e_jcc(x, 5);                               // 64 bits: a double cannot hold that, x87 does it
    x->nback = 0;
    if (x->keep) e1(x, 0x9D);
    x->mode = XM_NEAREST; if (!x8_copy(x, entry)) return 0;
    e_here(x, other);
    e_test_cw(x, 0x04); raw[1] = e_jcc(x, 4);
    e_test_cw(x, 0x08); raw[2] = e_jcc(x, 4);
    e_test_cw(x, 0x03); raw[3] = e_jcc(x, 5);
    e_fs(x, 0, 0xAE, 3, 4);                                                 // stmxcsr
    if (x->keep) e1(x, 0x9D);
    x->mode = XM_TRUNC; e_enter(x); if (!x8_copy(x, entry)) return 0;
    for (int k = 0; k < 5; k++) e_here(x, raw[k]);
    if (x->keep) e1(x, 0x9D);
    x->mode = XM_RAW; if (!x8_copy(x, entry)) return 0;
    for (int k = 0; k < x->nback; k++) {
        uint32_t v = (uint32_t)(x->n[x->back[k].target].post - x->back[k].at) - 4;
        memcpy(x->back[k].at, &v, 4);
    }
    if (x->plan[entry - x->lo] & XP_INNER) {
        x->p = (uint8_t*)(((uintptr_t)x->p + 15) & ~(uintptr_t)15);
        x->map2[entry - x->lo] = (uint32_t)(uintptr_t)x->p;
        x->mode = XM_TRUNC; x->inner = 1;
        int ok = x8_copy(x, entry); x->inner = 0;
        if (!ok) return 0;
    }
    return start;
}

// the test at the entry changes the flags. Fine for a function; the entry may also be the head of a loop: there the code
// must set the flags before it uses them.
static int x8_flags_free(X8* x, uint32_t a)
{
    if (*x8_tag(x, a) & XT_CALLED) return 1;
    for (int k = 0; k < 24; k++) {
        int m = x->map[a - x->lo]; if (!m) return 0;
        const X8Ins* i = &x->n[m - 1].i; int r = (i->modrm >> 3) & 7;
        a += i->len;
        if (i->kind == XK_CALL || i->kind == XK_CALLIND || i->kind == XK_RET) return 1;
        if (i->kind == XK_JMP && x->n[m - 1].unknown != 2) { a = i->target; continue; }
        if (i->kind == XK_FPU) { if ((i->op == 0xDA || i->op == 0xDB) && i->modrm >= 0xC0 && r < 4) return 0; continue; }
        if (i->kind != XK_PLAIN) return 0;
        uint8_t b = i->op;
        if (i->two) { if (b == 0xAF) return 1; if (b == 0xB6 || b == 0xB7 || b == 0xBE || b == 0xBF || b == 0x1F) continue; return 0; }
        if (b < 0x40 && (b & 7) < 6) { if (b >= 0x10 && b < 0x20) return 0; return 1; }              // not adc, sbb
        if (b >= 0x80 && b <= 0x83) return r != 2 && r != 3;
        if (b == 0x84 || b == 0x85 || b == 0xA8 || b == 0xA9 || b == 0x69 || b == 0x6B) return 1;
        if ((b >= 0x40 && b < 0x60) || (b >= 0x88 && b <= 0x8B) || b == 0x8D || b == 0x90 || (b >= 0xA0 && b <= 0xA3)
            || (b >= 0xB0 && b <= 0xBF) || b == 0xC6 || b == 0xC7 || b == 0x68 || b == 0x6A || b == 0x99) continue;
        return 0;
    }
    return 0;
}

// five doubles of thread-local storage: ten neighbouring TLS indexes that stay reserved
static uint32_t x8_tls(void)
{
    static uint32_t off; DWORD got[64]; int n = 0, at = -1;
    if (off) return off;
    while (n < 64 && at < 0) {
        DWORD t = TlsAlloc();
        if (t == TLS_OUT_OF_INDEXES) break;
        if (t >= 64) { TlsFree(t); break; }
        got[n++] = t;
        if (n >= 10 && got[n - 1] == got[n - 10] + 9 && !(got[n - 10] & 1)) at = n - 10;
    }
    if (at >= 0) off = 0xE10u + 4u * got[at];
    for (int k = 0; k < n; k++) if (at < 0 || k < at) TlsFree(got[k]);
    return off;
}

// translates the x87 functions of a loaded DLL; call it before any thread of the DLL runs. Returns their number.
// le truc le plus important du logiciel : on refait pas les presets, on traduit juste le calcul pour que ca aille bcp plus vite. le son est pareil
static int x87_accelerate(HMODULE dll, X87Stats* st)
{
    char v[8];
    memset(st, 0, sizeof *st);
    if (GetEnvironmentVariableA("PONT_X87", v, sizeof v) && v[0] == '0') return 0;
    uint8_t* b = (uint8_t*)dll;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) return 0;
    IMAGE_DATA_DIRECTORY rd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt); IMAGE_SECTION_HEADER* text = 0;
    for (int k = 0; k < nt->FileHeader.NumberOfSections; k++)
        if ((sec[k].Characteristics & IMAGE_SCN_MEM_EXECUTE) && (!text || sec[k].Misc.VirtualSize > text->Misc.VirtualSize)) text = &sec[k];
    if (!text || !rd.Size || text->Misc.VirtualSize < 64 || text->Misc.VirtualSize > 64u << 20) return 0;   // no relocations: not enough known

    X8 z, *x = &z; memset(x, 0, sizeof *x);
    uint32_t size = text->Misc.VirtualSize;
    x->base = b; x->lo = (uint32_t)(uintptr_t)b + text->VirtualAddress; x->hi = x->lo + size;
    x->tls = x8_tls();
    x->tag = (uint8_t*)calloc(size + 32, 1); x->memo = (int8_t*)calloc(size + 32, 1); x->map = (int32_t*)calloc(size + 32, 4);
    x->plan = (uint8_t*)calloc(size + 32, 1); x->map2 = (uint32_t*)calloc(size + 32, 4); x->link = (X8Fix*)malloc(X8_MAXLINK * sizeof *x->link); x->back = (X8Fix*)malloc(X8_MAXINS * sizeof *x->back);
    x->n = (X8Node*)malloc(X8_MAXINS * sizeof *x->n); x->fix = (X8Fix*)malloc(2 * X8_MAXINS * sizeof *x->fix);
    size_t room = (size_t)size * 18 + (4u << 20);
    x->out = (uint8_t*)VirtualAlloc(0, room, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint32_t* done = (uint32_t*)malloc((size / 16 + 2) * 2 * sizeof *done); int nd = 0;
    DWORD old;
    if (!x->tls || !x->tag || !x->memo || !x->map || !x->plan || !x->map2 || !x->link || !x->back || !x->n || !x->fix || !x->out || !done) goto end;
    x->p = x->out; x->end = x->out + room;

    for (uint32_t at = 0; at + 8 <= rd.Size; ) {                            // all addresses in the DLL
        IMAGE_BASE_RELOCATION* r = (IMAGE_BASE_RELOCATION*)(b + rd.VirtualAddress + at);
        if (r->SizeOfBlock < 8) break;
        WORD* e = (WORD*)(r + 1);
        for (uint32_t k = 0; k < (r->SizeOfBlock - 8) / 2; k++) {
            if (e[k] >> 12 != IMAGE_REL_BASED_HIGHLOW) continue;
            uint8_t* w = b + r->VirtualAddress + (e[k] & 0xFFF);
            uint32_t to; memcpy(&to, w, 4);
            if (x8_in(x, (uint32_t)(uintptr_t)w)) *x8_tag(x, (uint32_t)(uintptr_t)w) |= XT_RELOC;
            if (x8_in(x, to)) *x8_tag(x, to) |= XT_TARGET;
        }
        at += r->SizeOfBlock;
    }
    for (uint32_t a = x->lo; a + 16 < x->hi; ) {
        X8Ins i; uint32_t t; x8_decode(a, &i);
        *x8_tag(x, a) |= XT_START;
        if (i.target && x8_in(x, i.target)) *x8_tag(x, i.target) |= i.kind == XK_CALL ? XT_CALLED : XT_TARGET;
        if (i.kind == XK_JMPIND && x8_jump_table(&i, &t) && x8_in(x, t)) *x8_tag(x, t) |= XT_TABLE;
        a += i.len;
    }
    // first which functions can be translated and how they return, then the code
    for (int pass = 0; pass < 2; pass++) {
        if (pass) {                                                         // inner copies call only inner copies
            for (int again = 1; again; ) {
                again = 0;
                for (int k = 0; k < x->nlink; k++) {
                    uint8_t* from = &x->plan[(uint32_t)(uintptr_t)x->link[k].at - x->lo], to = x->plan[x->link[k].target - x->lo];
                    if ((*from & XP_INNER) && (!(to & XP_INNER) || x->link[k].table != !!(to & XP_VALUE))) { *from &= ~XP_INNER; again = 1; }
                }
            }
            x->nlink = 0;
        }
        for (uint32_t a = (x->lo + 15) & ~15u; a + 32 < x->hi; a += 16) {
        uint8_t t = *x8_tag(x, a), *plan = &x->plan[a - x->lo];
        if (pass ? !*plan : !(t & XT_START) || !(t & (XT_CALLED | XT_TARGET))) continue;
        if (!pass) {
            uint8_t before = a > x->lo ? *(uint8_t*)(uintptr_t)(a - 1) : 0xCC;
            if (!(t & XT_CALLED) && before != 0xCC && before != 0x90 && before != 0xC3 && before != 0x00) continue;
            x8_analyse(x, a, 0);
        }
        int ok = x8_prepare(x, a);
        if (!pass && x->fpu >= 3) st->candidates++;
        if (!ok) { if (pass) goto end; continue; }
        x->typed = x8_types(x, a); x->keep = !x8_flags_free(x, a);
        if (!pass) {
            // a result found single here is one, whatever the second pass finds: it then converts, without loss
            int p = XP_OK, value = x->ret == 1, single = value && x->typed, plain = (t & XT_CALLED) && x->ret >= 0;
            for (int k = 0; k < x->nn; k++) {
                const X8Node* n = &x->n[k];
                if (n->unknown == 2 || (n->i.kind == XK_JMPIND && !x8_jump_table(&n->i, &(uint32_t){0}))) plain = 0;
                if (n->i.kind == XK_RET && !(n->ty & 1)) single = 0;
            }
            if (plain) p |= XP_INNER | (value ? XP_VALUE : 0);
            if (single) p |= XP_SINGLE;
            for (int k = 0; k < x->nn && (p & XP_INNER); k++) {
                const X8Node* n = &x->n[k];
                if (n->i.kind == XK_CALLIND || (n->i.kind == XK_CALL && (!x8_in(x, n->i.target) || x->nlink >= X8_MAXLINK))) p &= ~XP_INNER;
                else if (n->i.kind == XK_CALL) x->link[x->nlink++] = (X8Fix){ (uint8_t*)(uintptr_t)a, n->i.target, n->delta };
            }
            *plan = (uint8_t)p;
            continue;
        }
        uint8_t* to = x8_translate(x, a);
        if (!to) goto end;
        done[nd * 2] = a; done[nd * 2 + 1] = (uint32_t)(uintptr_t)to; nd++;
        st->fpu += x->fpu;
        }
    }
    for (int k = 0; k < x->nlink; k++) {
        uint32_t to = x->map2[x->link[k].target - x->lo], v = to - (uint32_t)(uintptr_t)x->link[k].at - 4;
        if (!to) goto end;
        memcpy(x->link[k].at, &v, 4);
    }
    if (nd && VirtualProtect(x->out, room, PAGE_EXECUTE_READ, &old)) {
        FlushInstructionCache(GetCurrentProcess(), x->out, room);
        if (VirtualProtect((void*)(uintptr_t)x->lo, size, PAGE_EXECUTE_READWRITE, &old)) {
            for (int k = 0; k < nd; k++) {
                uint8_t j[5] = { 0xE9 }; uint32_t rel = done[k * 2 + 1] - done[k * 2] - 5;
                memcpy(j + 1, &rel, 4); memcpy((void*)(uintptr_t)done[k * 2], j, 5);
            }
            VirtualProtect((void*)(uintptr_t)x->lo, size, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)(uintptr_t)x->lo, size);
            st->translated = nd;
        }
    }
end:
    if (x->out && !st->translated) VirtualFree(x->out, 0, MEM_RELEASE);
    free(x->tag); free(x->memo); free(x->map); free(x->plan); free(x->map2); free(x->link); free(x->back); free(x->n); free(x->fix); free(done);
    return st->translated;
}
#endif
#endif
