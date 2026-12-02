// speedlock_core.h: the arithmetic of the speed lock, with no address of the firmware in it.
//
// Fixed-point tape positions, the ratio of two tempos, a tape position rescaled, a BPM from the tape speed, the float
// of a tempo as TE stores it, TE's rounding of a tempo to an even bar, and the resampler (TE's 16-tap, 64-phase table
// is handed in, never carried). Compiled into the pack and into the computer's checks (tests/speedlock_test.cpp), the same text.
//
// Rules of code on the unit: no library, no division by a variable (vl_udiv divides by shifts), no 64-bit multiply
// (vl_mul and vl_mulhi multiply by 16-bit halves), no floating point (a float is taken apart into its bits).
#pragma once

typedef unsigned int vu32;
typedef int vi32;
typedef unsigned short vu16;

enum {
    VL_CHUNK = 16384,             // frames a chunk of a track (TE's tape store)
    VL_CHUNKS = 969,              // chunks a track: 6 minutes
    VL_TAPE_END = 15876000,       // TE's kMaxTapePos: the tape's last frame
    VL_TAPS = 16, VL_PHASES = 64, // TE's resampler
    VL_NONE = 0xffff              // a chunk with no block
};

// A position or a step on the tape: i + f / 2^32 frames.
struct VlFix { vi32 i; vu32 f; };

static inline VlFix vl_add(VlFix a, VlFix b) { VlFix r; r.f = a.f + b.f; r.i = a.i + b.i + (r.f < a.f ? 1 : 0); return r; }
static inline VlFix vl_sub(VlFix a, VlFix b) { VlFix r; r.f = a.f - b.f; r.i = a.i - b.i - (a.f < b.f ? 1 : 0); return r; }

// a x b, 64 bits, unsigned: hi and lo.
static inline void vl_mul(vu32 a, vu32 b, vu32* hi, vu32* lo) {
    const vu32 al = a & 0xffffu, ah = a >> 16, bl = b & 0xffffu, bh = b >> 16;
    const vu32 ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    const vu32 mid = (ll >> 16) + (lh & 0xffffu) + (hl & 0xffffu);
    *lo = (ll & 0xffffu) | (mid << 16);
    *hi = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
}

// (nhi, nlo) / d, d not 0: the 64-bit quotient (qhi, qlo); answers the remainder. Shifts and subtractions only.
static inline vu32 vl_udiv(vu32 nhi, vu32 nlo, vu32 d, vu32* qhi, vu32* qlo) {
    vu32 r = 0, qh = 0, ql = 0;
    for (int b = 63; b >= 0; --b) {
        const vu32 bit = b >= 32 ? (nhi >> (b - 32)) & 1u : (nlo >> b) & 1u;
        const vu32 top = r >> 31;
        r = (r << 1) | bit;
        if (top || r >= d) { r -= d; if (b >= 32) qh |= 1u << (b - 32); else ql |= 1u << b; }
    }
    *qhi = qh; *qlo = ql;
    return r;
}

// (hi, lo) shifted left by n (0..63).
static inline void vl_shl(vu32* hi, vu32* lo, int n) {
    if (n <= 0) return;
    if (n >= 32) { *hi = *lo << (n - 32); *lo = 0; return; }
    *hi = (*hi << n) | (*lo >> (32 - n)); *lo <<= n;
}

// The high word of a x b, signed: (a x b) >> 32, within -2 .. +1 of the exact floor.
static inline vi32 vl_mulhi(vi32 a, vi32 b) {
    const vi32 ah = a >> 16, bh = b >> 16;
    const vi32 al = (vi32)((vu32)a & 0xffffu), bl = (vi32)((vu32)b & 0xffffu);
    return ah * bh + ((ah * bl) >> 16) + ((al * bh) >> 16);
}

// A positive normal float taken apart: value = m x 2^e, m in [2^23, 2^24). m = 0: not such a float.
struct VlFloat { vu32 m; vi32 e; };
static inline VlFloat vl_float(vu32 bits) {
    VlFloat r; const vu32 ex = (bits >> 23) & 0xffu;
    if ((bits >> 31) || ex == 0 || ex == 0xffu) { r.m = 0; r.e = 0; return r; }
    r.m = (bits & 0x7fffffu) | 0x800000u; r.e = (vi32)ex - 150;
    return r;
}
static inline vu32 vl_bits(vu32 m, vi32 e) { return ((vu32)(e + 150) << 23) | (m & 0x7fffffu); }   // m in [2^23, 2^24)

// The float nearest to a whole number n (0 < n < 2^24): exact.
static inline vu32 vl_float_of(vu32 n) {
    if (!n) return 0;
    vi32 e = 0; vu32 m = n;
    while (m < 0x800000u) { m <<= 1; --e; }
    return vl_bits(m, e);
}

// a / b for two positive normal floats, rounded to the nearest float as IEEE does (ties to even). 0 when either is
// not a positive normal float.
static inline vu32 vl_fdiv(vu32 abits, vu32 bbits) {
    const VlFloat a = vl_float(abits), b = vl_float(bbits);
    if (!a.m || !b.m) return 0;
    vu32 nh = 0, nl = a.m; vl_shl(&nh, &nl, 26);
    vu32 qh, ql; const vu32 rem = vl_udiv(nh, nl, b.m, &qh, &ql);   // q in (2^25, 2^27)
    const vu32 q = ql;
    const int sh = q >= (1u << 26) ? 3 : 2;
    vu32 m = q >> sh; const vu32 low = q & ((1u << sh) - 1u), half = 1u << (sh - 1);
    const int sticky = (low & (half - 1u)) != 0 || rem != 0;
    if ((low & half) && (sticky || (m & 1u))) ++m;
    vi32 e = a.e - b.e - 26 + sh;
    if (m >= 0x1000000u) { m >>= 1; ++e; }
    return vl_bits(m, e);
}

// The float of n / 10 (n a whole number of tenths, 1 .. 400000), rounded as IEEE: what a float division of n by 10
// gives (TE keeps a tape's tempo as tenths, `tempobpmdecimal`).
static inline vu32 vl_tenths(vu32 n) {
    if (!n || n > 400000u) return 0;
    int k = 0; while ((n << k) < 0x5000000u && k < 31) ++k;   // n x 2^k / 10 >= 2^23
    vu32 qh, q; vu32 r = vl_udiv(0, n << k, 10u, &qh, &q);
    if (q >= 0x1000000u) { --k; r = vl_udiv(0, n << k, 10u, &qh, &q); }
    if (r > 5u || (r == 5u && (q & 1u))) ++q;
    if (q >= 0x1000000u) { q >>= 1; --k; }
    return vl_bits(q, -k);
}

// TE's tempo setter, when the sync is not FREE and the tape asks it to: the tempo made one whose 4/4 bar is an even
// whole number of frames, 10584000 / (2 x floor(10584000 / bpm / 2 + 0.5)), in float steps as the setter takes them.
static inline vu32 vl_te_round(vu32 bpm_bits) {
    const vu32 k = 0x4b217fc0u;                                // the float 10584000.0
    const VlFloat x = vl_float(vl_fdiv(k, bpm_bits));          // 10584000 / bpm
    if (!x.m || x.e >= 0 || x.e < -30) return 0;
    const int sh = 1 - x.e;                                    // x / 2 + 0.5, then its whole part
    const vu32 m = (x.m + (1u << (sh - 1))) >> sh;
    if (!m) return 0;
    return vl_fdiv(k, vl_float_of(2u * m));
}

// a / b as a step: floor(a / b x 2^32) / 2^32. 0 when either is not a positive normal float or the step would not fit.
static inline VlFix vl_ratio(vu32 abits, vu32 bbits) {
    VlFix s = { 0, 0 };
    const VlFloat a = vl_float(abits), b = vl_float(bbits);
    if (!a.m || !b.m) return s;
    const int k = 32 + a.e - b.e;
    if (k < 0 || k > 38) return s;
    vu32 nh = 0, nl = a.m; vl_shl(&nh, &nl, k);
    vu32 qh, ql; vl_udiv(nh, nl, b.m, &qh, &ql);
    s.i = (vi32)qh; s.f = ql;
    return s;
}

// A tape position t (0 .. 2^24) times num / den (two positive normal floats), rounded half up. -1 when it would not
// fit or a float is not usable. Monotone in t: positions in order stay in order, and equal ones equal.
static inline vi32 vl_scale(vi32 t, vu32 numbits, vu32 denbits) {
    const VlFloat n = vl_float(numbits), d = vl_float(denbits);
    if (!n.m || !d.m || t < 0 || t > (1 << 24)) return -1;
    vu32 hi, lo; vl_mul((vu32)t, n.m, &hi, &lo);
    int k = n.e - d.e;                                         // t x n.m x 2^k / d.m
    vu32 dm = d.m;
    if (k >= 0) vl_shl(&hi, &lo, k + 1);
    else { if (-k > 7) return -1; dm <<= -k; vl_shl(&hi, &lo, 1); }
    vu32 qh, ql; vl_udiv(hi, lo, dm, &qh, &ql);
    if (qh || ql >= 0xfffffffeu) return -1;
    return (vi32)((ql + 1u) >> 1);
}

// The tape speed as TE plays it: the step of the speed table (Q27, 1.0 = 2^27) reaches the position, a block of 64
// frames at a time, in whole 64ths of a frame: speed >> 15 of them a block, so the speed heard is that / 4096.
static inline vu32 vl_played_4096(vi32 table_q27) { return table_q27 > 0 ? (vu32)table_q27 >> 15 : 0; }

// The tempo the tape would have at that speed, in tenths of a BPM (rounded half up): old x played / 4096 x 10.
// 0 when the old tempo is not a usable float.
static inline vu32 vl_tenths_at(vu32 old_bits, vu32 played_4096) {
    const VlFloat b = vl_float(old_bits);
    if (!b.m || !played_4096) return 0;
    vu32 hi, lo; vl_mul(b.m, played_4096 * 10u, &hi, &lo);      // x 2^(b.e - 12)
    const int sh = 12 - b.e;                                   // a right shift of 1 .. 63
    if (sh <= 0 || sh > 62) return 0;
    // add half, then shift right
    vu32 hh = 0, hl = 1u; vl_shl(&hh, &hl, sh - 1);
    const vu32 nlo = lo + hl; const vu32 nhi = hi + hh + (nlo < lo ? 1u : 0u);
    vu32 rlo, rhi;
    if (sh >= 32) { rlo = nhi >> (sh - 32); rhi = 0; } else { rlo = (nlo >> sh) | (nhi << (32 - sh)); rhi = nhi >> sh; }
    return rhi ? 0 : rlo;
}

// step x m (m a whole number, 0 .. 65535).
static inline VlFix vl_times(VlFix s, vu32 m) {
    vu32 hi, lo; vl_mul(s.f, m, &hi, &lo);
    VlFix r; r.i = s.i * (vi32)m + (vi32)hi; r.f = lo;
    return r;
}
// step x 16384.
static inline VlFix vl_chunk_step(VlFix s) { VlFix r; r.i = s.i * VL_CHUNK + (vi32)(s.f >> 18); r.f = s.f << 14; return r; }
// The FIR's delay put back: 7 + 1/64 frames of TE's own playback, at the source's rate (step x 449 / 64).
static inline VlFix vl_fir_delay(VlFix s) {
    const VlFix t = vl_times(s, 449u);
    VlFix r; r.f = (t.f >> 6) | ((vu32)t.i << 26); r.i = t.i >> 6;
    return r;
}

// Where output frame y reads the source: y x step - delay.
static inline VlFix vl_source_at(vi32 y, VlFix step, VlFix delay) {
    const VlFix cs = vl_chunk_step(step);
    const vi32 c = y / VL_CHUNK, j = y % VL_CHUNK;                // constants: shifts and masks
    VlFix a = vl_times(cs, (vu32)c);
    a = vl_add(a, vl_times(step, (vu32)j));
    return vl_sub(a, delay);
}

// TE's resampler's coefficient: tap k (0..15) of phase f (0..63), with t0 TE's phase-0 word: t0[64k - f].
static inline vi32 vl_coef(const vi32* t0, int f, int k) { return t0[64 * k - f]; }

// The gain that undoes the table's own: 2^60 / (the sum of phase 0's taps), as Q28. 0 when the table looks wrong.
static inline vi32 vl_gain_q28(const vi32* t0) {
    vi32 sum = 0;
    for (int k = 0; k < VL_TAPS; ++k) sum += vl_coef(t0, 0, k);
    if (sum < (1 << 29) || sum > 0x7f000000) return 0;        // a sane table sums to some 0.64 x 2^31
    vu32 qh, ql; vl_udiv(1u << 28, 0, (vu32)sum, &qh, &ql);
    if (qh || ql > 0x7fffffffu) return 0;
    return (vi32)ql;
}

static inline vi32 vl_sat_out(vi32 t) {                         // mulhi(acc, gain) << 4, held at full scale
    if (t > 0x07ffffff) return 0x7fffffff;
    if (t < -0x08000000) return (vi32)0x80000000u;
    return t << 4;
}

// One chunk of one track: out[2j], out[2j+1] (left, right) for j = 0 .. n-1, the source read at x0 + j x step
// through TE's table, the window win holding source frames wbase .. wbase + wlen - 1 (two words each, left then
// right; silence outside it). Answers the frames that met the window's edge (read as silence).
static inline vi32 vl_render(vi32* out, vi32 n, const vi32* win, vi32 wbase, vi32 wlen, VlFix x0, VlFix step,
                             const vi32* t0, vi32 gain) {
    VlFix x = x0; vi32 edges = 0;
    for (vi32 j = 0; j < n; ++j) {
        const vi32 i = x.i - wbase;
        const int f = (int)(x.f >> 26);
        vi32 al = 0, ar = 0;
        if (i >= 0 && i + VL_TAPS <= wlen) {
            const vi32* w = win + 2 * i;
            const vi32* c = t0 - f;
            for (int k = 0; k < VL_TAPS; ++k) {
                const vi32 ck = c[64 * k];
                al += vl_mulhi(ck, w[2 * k]);
                ar += vl_mulhi(ck, w[2 * k + 1]);
            }
        } else {
            for (int k = 0; k < VL_TAPS; ++k) {
                const vi32 at = i + k;
                if (at < 0 || at >= wlen) { ++edges; continue; }
                const vi32 ck = vl_coef(t0, f, k);
                al += vl_mulhi(ck, win[2 * at]);
                ar += vl_mulhi(ck, win[2 * at + 1]);
            }
        }
        out[2 * j] = vl_sat_out(vl_mulhi(al, gain));
        out[2 * j + 1] = vl_sat_out(vl_mulhi(ar, gain));
        x = vl_add(x, step);
    }
    return edges;
}

// The source chunks output chunk c of a track reads: first and last (the window's taps included), clamped to the tape.
// Answers 0 when the range lies wholly outside the tape.
static inline int vl_sources(int c, VlFix step, VlFix delay, int* first, int* last) {
    const VlFix a = vl_source_at(c * VL_CHUNK, step, delay);
    const VlFix b = vl_source_at(c * VL_CHUNK + VL_CHUNK - 1, step, delay);
    vi32 lo = a.i, hi = b.i + VL_TAPS;
    if (hi < 0 || lo >= VL_CHUNKS * VL_CHUNK) return 0;
    if (lo < 0) lo = 0;
    if (hi >= VL_CHUNKS * VL_CHUNK) hi = VL_CHUNKS * VL_CHUNK - 1;
    *first = lo >> 14; *last = hi >> 14;
    return 1;
}

// a / b for whole numbers (b not 0), by shifts: what a frame needs for a percentage.
static inline vu32 vl_div(vu32 a, vu32 b) { vu32 qh, ql; vl_udiv(0, a, b, &qh, &ql); return ql; }

// ---------------------------------------------------------------- following TE's undo and redo (speedlock 2)
// TE's undo and redo bring back the maps and the clips of a lock's before- or after-state; the tempo, the speed and
// the loop are speedlock's to put back. Each lock knows its two states by a fingerprint (the live record's maps and
// clip table) and TE's undo record that carries its tag. Its side (1: the tape is at or past its after-state; 0: before
// it) comes from the tape's state itself when that is one of its two, else from TE's undo index against its record,
// else stays as it was. The settings follow the position, how many of the locks are on their after-side: p < n, the
// settings lock p replaced (its "old"); p == n, the newest lock's "new". Applied only when the position changes, so a
// tempo or a loop set afterwards is never undone by the follow.
struct VlLockSide { vu32 fp_before, fp_after; vi32 side, dead, rec_last, count_last, id; };

static inline vu32 vl_fp_mix(vu32 h, vu32 w) { h ^= w; h *= 0x01000193u; h ^= h >> 15; return h; }   // FNV-like

// Each lock's side for the tape now: fp the live state's fingerprint, rec[k] the undo record holding lock k's tag (-1:
// TE's history no longer holds it), cur TE's live record, count its records. While TE's history holds the lock's
// record: its after-state's fingerprint says after, its before-state's says before, else TE's index against the
// record. When the record has gone while the tape was past it, TE dropped it as an oldest record (one or several at
// once, when an edit asks for free chunks: Fable's review, 2026-11-26 night): past for good. Gone while the tape was
// before it, it went with TE's redo tail (an edit after an undo): it can never come back, it is marked dead and the
// caller drops it before it counts the position. This holds when TE does at most one thing between two looks, which
// a look every pass of the main loop gives (an undo, a redo and an edit each take a key press and a pass). Answers the position: how many of the living
// locks are on their after-side. The caller looks at every pass of the main loop, and once more just before a lock.
static inline int vl_position(VlLockSide* l, int n, vu32 fp, const vi32* rec, vi32 cur, vi32 count) {
    int p = 0;
    for (int k = 0; k < n; ++k) {
        if (rec[k] >= 0) {
            l[k].side = fp == l[k].fp_after ? 1 : fp == l[k].fp_before ? 0 : (cur >= rec[k] ? 1 : 0);
            l[k].rec_last = rec[k]; l[k].count_last = count; l[k].dead = 0;
        } else if (!l[k].dead && !l[k].side) {
            l[k].dead = 1;                // gone while the tape was before it: an edit after an undo killed TE's redo tail
        }                                 // gone while the tape was past it: dropped as TE's oldest (one or several at
                                          // once, when an edit asks for free chunks): past for good, side stays 1
        p += l[k].side && !l[k].dead ? 1 : 0;
    }
    return p;
}

// One look of the follow. l[0 .. *n) in the order the locks were made; *applied_p the position whose settings were put
// last (the caller's memory; a new lock sets it to the count of living locks on their after-side). Drops the dead
// locks. Answers -1 when nothing is to be put, else the id of the lock whose settings to put, *which 0 the settings it
// replaced, 1 its own: when the position moved, the first lock past the after-side ones (a lock dying at this look
// counts there: the tape went below it and an edit followed before a look), else the last of them.
static inline vi32 vl_look(VlLockSide* l, int* n, vu32 fp, const vi32* rec, vi32 cur, vi32 count, int* applied_p, int* which) {
    // one record: TE's history was emptied (a load of the tape, a start); no edit of TE's leaves it so after a lock,
    // whose own record is the second. The locks are past for good, and nothing is put
    if (count <= 1) { *n = 0; *applied_p = 0; return -1; }
    vl_position(l, *n, fp, rec, cur, count);
    int last_after = -1, first_before = -1;
    for (int k = 0; k < *n; ++k) if (!l[k].dead && l[k].side) last_after = k;
    for (int k = last_after + 1; k < *n; ++k) if (l[k].dead || !l[k].side) { first_before = k; break; }
    const vi32 id_before = first_before >= 0 ? l[first_before].id : -1, id_after = last_after >= 0 ? l[last_after].id : -1;
    int m = 0, p = 0;
    for (int k = 0; k < *n; ++k) if (!l[k].dead) { if (m != k) l[m] = l[k]; p += l[m].side ? 1 : 0; ++m; }
    *n = m;
    if (p == *applied_p) return -1;
    *applied_p = p;
    if (id_before >= 0) { *which = 0; return id_before; }
    if (id_after >= 0) { *which = 1; return id_after; }
    return -1;
}

// ---------------------------------------------------------------- a start's journal: did the switch begin?
// What the tape's files gave at a start against a lock's journal (want 1: the journal is for the lock): TE's four maps
// the old / the new (is_old, is_new), 8 tracks' four (x_old, x_new; both 1 without tracks 5-8), every clip there the
// old / the new (c_old, c_new), clips of tracks 5-8 that 8 tracks' loader left out (missing), the live tempo the old
// one (tempo_old). 1 when the switch never began: the tape stays as it was and its free chunks are never adopted. A
// journal finishes a switch; it never starts one (speedlock 4), and the tempo is asked only when the old and the new
// are the same on the disk (a lock that moved no map and no clip): speedlock 5 asked it always, so an old tape whose
// tempo had moved was rolled forward onto the chunks (speedlock 6; stretch's second opinion, 2026-11-26).
static inline int vl_never_began(int want, int is_old, int is_new, int x_old, int x_new, int c_old, int c_new, int missing,
                                 int tempo_old) {
    const int same = is_old && is_new && x_old && x_new && c_old && c_new && !missing;
    return want && is_old && x_old && c_old && (!same || tempo_old);
}
