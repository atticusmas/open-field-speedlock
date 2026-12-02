// A computer's check of speedlock_core.h: the arithmetic against the computer's own 64-bit integers and floats, the resampler
// against an exact sum, the rescale's order, the follow of TE's undo (vl_look) against a model of TE's undo history,
// and a render command for the analysis against TE's playback.
//
//   c++ -O2 -std=c++17 -I speedlock speedlock/tests/speedlock_test.cpp -o <work>/speedlock_test
//   <work>/speedlock_test check TABLE.bin            every check; TABLE.bin: TE's resampler table, 4096 bytes from
//                                                       0x119049f8 of your own unit's firmware (kept outside every
//                                                       repository; without it the resampler checks use a stand-in)
//   <work>/speedlock_test render TABLE.bin IN OUT NUM DEN
//                                                       IN: frames of two int32 (left, right); OUT: the same, the
//                                                       source played at NUM / DEN as the pack renders it (NUM and
//                                                       DEN floats, or a float's bits as 0x...)
//   <work>/speedlock_test mutate TABLE.bin N         the checks with mistake N put in (each must fail): 2, 3, 4, 6
//                                                       the arithmetic; 9 dead locks kept, 10 the tape's state
//                                                       misread, 12 a tape load not seen, 13 the last tagged record
//                                                       taken for the lock's own
//
// No byte of the firmware is in this file.
#include "speedlock_core.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>

static int g_mut = 0;            // a mistake put in on purpose, to show the checks can fail
static long g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { ++g_checks; if (!(c)) { if (g_fail < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } ++g_fail; } } while (0)

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static uint32_t fbits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static float bitsf(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }

// TE's table: 1024 words from 0x119049f8; phase 0's word (0x11904af4) is word 63.
static std::vector<int32_t> g_table(1024);
static const int32_t* t0() { return g_table.data() + 63; }
static bool load_table(const char* path) {
    FILE* f = path ? fopen(path, "rb") : nullptr;
    if (f && fread(g_table.data(), 4, 1024, f) == 1024) { fclose(f); return true; }
    if (f) fclose(f);
    // A stand-in of our own: a windowed sinc at 64 phases, laid out as TE's (tap k of phase f at 64k - f + 63).
    for (int f = 0; f < 64; ++f)
        for (int k = 0; k < 16; ++k) {
            const double x = k - 7.0 - (f + 1) / 64.0, w = 0.5 + 0.5 * cos(M_PI * x / 8.5);
            const double v = (x == 0 ? 1.0 : sin(M_PI * 0.8 * x) / (M_PI * 0.8 * x)) * 0.8 * w * 0.7;
            g_table[64 * k - f + 63] = (int32_t)lrint(v * 2147483648.0);
        }
    return false;
}

static void check_mul_div() {
    for (int n = 0; n < 200000; ++n) {
        const uint32_t a = rnd() ^ (rnd() << 16), b = rnd() ^ (rnd() << 16);
        uint32_t hi, lo; vl_mul(a, b, &hi, &lo);
        const uint64_t p = (uint64_t)a * b;
        CHECK(((uint64_t)hi << 32 | lo) == p, "mul %u %u", a, b);
        uint32_t d = (rnd() ^ (rnd() << 16)) | 1u; if (n % 3 == 0) d &= 0xffffffu;
        if (g_mut == 1) d += 0;
        uint32_t qh, ql; const uint32_t r = vl_udiv((uint32_t)(p >> 32), (uint32_t)p, d, &qh, &ql);
        CHECK(((uint64_t)qh << 32 | ql) == p / d && r == p % d, "div");
        const int32_t sa = (int32_t)a, sb = (int32_t)b;
        const int64_t ex = ((int64_t)sa * sb) >> 32; const int32_t got = vl_mulhi(sa, sb);
        CHECK(got - ex >= -2 && got - ex <= 1, "mulhi %d %d: %d vs %lld", sa, sb, got, (long long)ex);
    }
}

static void check_floats() {
    for (uint32_t n = 1; n <= 400000; n += (n < 5000 ? 1 : 7)) {
        const float want = (float)n / 10.0f;
        uint32_t got = vl_tenths(n); if (g_mut == 2) got += (n == 1427);
        CHECK(got == fbits(want), "tenths %u: %08x vs %08x", n, got, fbits(want));
    }
    for (int n = 0; n < 300000; ++n) {
        const float a = bitsf(0x3f800000u + (rnd() % 0x02000000u) - 0x01000000u) * (1 + rnd() % 300);
        const float b = bitsf(0x3f800000u + (rnd() % 0x02000000u) - 0x01000000u) * (1 + rnd() % 300);
        uint32_t got = vl_fdiv(fbits(a), fbits(b));
        CHECK(got == fbits(a / b), "fdiv %g / %g: %08x vs %08x", a, b, got, fbits(a / b));
    }
    for (uint32_t n = 400; n <= 2200; ++n) {                  // TE's rounding, in the computer's own floats as the setter has it
        const float bpm = (float)n / 10.0f;
        float x = 10584000.0f / bpm; x = x / 2.0f; x = x + 0.5f; const int m = (int)x;
        const float want = 10584000.0f / (float)(m << 1);
        uint32_t got = vl_te_round(fbits(bpm)); if (g_mut == 3) got ^= (n == 1427);
        CHECK(got == fbits(want), "te_round %u: %08x vs %08x", n, got, fbits(want));
        CHECK(fabs(want - bpm) < 0.01f, "te_round far %u", n);
    }
    for (uint32_t v = 1; v < 1u << 24; v = v * 3 + 1) CHECK(fbits((float)v) == vl_float_of(v), "float_of %u", v);
}

static void check_ratio_scale() {
    for (int n = 0; n < 100000; ++n) {
        const float a = 40.0f + (rnd() % 1801) / 10.0f, b = 40.0f + (rnd() % 1801) / 10.0f;
        const VlFix s = vl_ratio(fbits(a), fbits(b));
        const VlFloat fa = vl_float(fbits(a)), fb = vl_float(fbits(b));   // exactly: floor(a.m x 2^(32 + a.e - b.e) / b.m)
        const unsigned __int128 ex = ((unsigned __int128)fa.m << (32 + fa.e - fb.e)) / fb.m;
        const unsigned __int128 got = ((unsigned __int128)(uint32_t)s.i << 32) | s.f;
        CHECK(got == ex + (g_mut == 4 ? 1 : 0), "ratio %g %g", a, b);
        CHECK(fabsl((long double)got / 4294967296.0L - (long double)a / b) < 1e-9L, "ratio value %g %g", a, b);
        const int32_t t = (int32_t)(rnd() % 15876001u);
        const int32_t y = vl_scale(t, fbits(b), fbits(a));     // t x b / a: a tape position after a lock
        const long double ey = (long double)t * b / a;
        CHECK(y >= 0 && fabsl((long double)y - ey) <= 0.5L + 1e-9L, "scale %d x %g / %g: %d vs %.3Lf", t, b, a, y, ey);
    }
    // Order: positions in order stay in order; touching clips keep touching; a gap of at least one stays a gap or shuts
    const float olds[] = {120.0f, 173.7f, 76.1f, 100.0f, 149.0f};
    const int steps[] = {-12, -5, -1, 1, 3, 7, 12};
    for (float old : olds)
        for (int st : steps) {
            const uint32_t played = (uint32_t)lrint(pow(2.0, st / 12.0) * 134217728.0) >> 15;
            const uint32_t tenths = vl_tenths_at(fbits(old), played);
            const double exact = old * played / 4096.0 * 10.0;
            CHECK(fabs(tenths - exact) <= 0.5 + 1e-6, "tenths_at %g %d: %u vs %.3f", old, st, tenths, exact);
            if (tenths < 400 || tenths > 2200) continue;
            const uint32_t nb = vl_te_round(vl_tenths(tenths));
            int32_t prev = -1;
            for (int32_t t = 0; t < 15876000; t += 1 + (int32_t)(rnd() % 40000)) {
                const int32_t y = vl_scale(t, fbits(old), nb);
                CHECK(y >= prev, "order %d", t);
                prev = y;
            }
        }
}

// The resampler against an exact sum: out = round-ish(sum c x / sum0), within a few steps of 2^-31.
static void check_render() {
    const int n = 4096, wlen = n * 2 + 64;
    std::vector<int32_t> win(2 * wlen), out(2 * n);
    for (int i = 0; i < wlen; ++i) {
        const double v = 0.6 * sin(i * 0.031) + 0.3 * sin(i * 1.7 + 0.3) + 0.05 * ((int)(rnd() % 2001) - 1000) / 1000.0;
        win[2 * i] = (int32_t)(v * 2147483647.0); win[2 * i + 1] = (int32_t)(-v * 1e9);
    }
    if (g_mut == 5) win[0] = 0x7fffffff;   // no effect expected: the window's first frame is never read with this x0
    const vi32 gain = vl_gain_q28(t0());
    CHECK(gain > 0, "gain");
    int64_t sum0 = 0; for (int k = 0; k < 16; ++k) sum0 += vl_coef(t0(), 0, k);
    const float rates[] = {0.5f, 0.8909f, 1.0f, 1.0595f, 1.4983f, 1.9999f};
    for (float r : rates) {
        const VlFix step = vl_ratio(fbits(r), 0x3f800000u);
        VlFix x0 = { 3, 0x12345678u };
        vl_render(out.data(), n, win.data(), 0, wlen, x0, step, t0(), gain);
        VlFix x = x0; double worst = 0;
        for (int j = 0; j < n; ++j) {
            int f = (int)(x.f >> 26); if (g_mut == 6) f = (f + 1) & 63;
            __int128 aL = 0, aR = 0;
            for (int k = 0; k < 16; ++k) { aL += (__int128)vl_coef(t0(), f, k) * win[2 * (x.i + k)]; aR += (__int128)vl_coef(t0(), f, k) * win[2 * (x.i + k) + 1]; }
            const double eL = (double)aL / (double)sum0, eR = (double)aR / (double)sum0;
            const double cl = eL > 2147483647.0 ? 2147483647.0 : eL < -2147483648.0 ? -2147483648.0 : eL;
            const double cr = eR > 2147483647.0 ? 2147483647.0 : eR < -2147483648.0 ? -2147483648.0 : eR;
            const double d = fmax(fabs(out[2 * j] - cl), fabs(out[2 * j + 1] - cr));
            if (d > worst) worst = d;
            x = vl_add(x, step);
        }
        CHECK(worst <= 160.0, "render at %g: worst %.0f steps of 2^-31", r, worst);
    }
    // vl_source_at agrees with y x step - delay done in long double
    for (int n2 = 0; n2 < 20000; ++n2) {
        const float r = 0.25f + (rnd() % 17500) / 10000.0f;
        const VlFix s = vl_ratio(fbits(r), 0x3f800000u), d = vl_fir_delay(s);
        const int32_t y = (int32_t)(rnd() % 15876000u);
        const VlFix x = vl_source_at(y, s, d);
        const long double sv = (long double)s.i + s.f / 4294967296.0L;
        const long double dv = (long double)d.i + d.f / 4294967296.0L;
        const long double ex = y * sv - dv, got = (long double)x.i + x.f / 4294967296.0L;
        CHECK(fabsl(got - ex) < 1e-6L, "source_at %d", y);
        CHECK(fabsl(dv - sv * 449.0L / 64.0L) < 1e-8L, "delay");
    }
}


// The follow of TE's undo and redo, against a model of TE's history: records with a fingerprint, a tag and the tempo
// the tape should have there; take_snapshot (the oldest dropped when 8 are held, the redo tail killed), undo, redo,
// several steps between two looks, locks stacked, edits between. After every look the tempo must be the record's.
// The follow: TE's history as the firmware read gives it (8 records; a snapshot drops the oldest when full and kills
// the redo tail; undo and redo move the live index; a tape load leaves one record), a lock a snapshot with our tag,
// TE's edits snapshots of their own (tagged -1, or keeping the tag they copied: both met). Between two looks of the
// pack's main loop: undos and redos, at most one edit, or a load alone. After each look the tempo must be the one the
// live record's state was made with.
static void check_follow() {
    for (int trial = 0; trial < 20000; ++trial) {
        // two of TE's possible ways, both met: an edit's record tagged -1 (as read), or keeping the tag it copied
        const int copy_tags = trial & 1;
        struct Rec { uint32_t fp; int32_t tag; int tempo; } recs[8]; int count = 1, cur = 0;
        uint32_t next_fp = 1000 + trial * 7919u; int tempo_now = 1000;
        recs[0] = { next_fp++, -1, tempo_now };
        struct Lock { VlLockSide s; int32_t tag; int oldt, newt; } locks[16]; int nl = 0, applied_p = 0; int32_t next_tag = 0x10;
        auto drop_oldest = [&]() { for (int i = 0; i < count - 1; ++i) recs[i] = recs[i + 1]; --count; --cur; };
        auto snap = [&](int32_t tag, int tempo, int drops) {
            while (drops-- > 0 && cur > 0) drop_oldest();          // an edit that asks for free chunks drops oldest records
            if (cur + 1 >= 8) drop_oldest();
            recs[cur + 1] = recs[cur]; ++cur; count = cur + 1;
            recs[cur].fp = next_fp++; recs[cur].tempo = tempo;
            if (tag != -1 || !copy_tags) recs[cur].tag = tag;            // copy_tags: an edit keeps the tag it copied
        };
        const int steps = 4 + (int)(rnd() % 40);
        for (int st = 0; st < steps; ++st) {
            // between two looks, one thing of TE's: an undo, a redo, an edit (which may drop several oldest records when
            // it asks for free chunks), or a load of the tape (a look every pass of the main loop gives that)
            {
                const int r = (int)(rnd() % 12);
                if (r == 0 && g_mut != 11) { recs[0] = recs[cur]; recs[0].tag = -1; cur = 0; count = 1; }
                else if (r < 5) snap(-1, recs[cur].tempo, rnd() % 4 == 0 ? (int)(rnd() % 4) : 0);
                else if (r < 9) { if (cur > 0) --cur; }
                else { if (cur < count - 1) ++cur; }
            }
            // the look
            int32_t rec[16];
            for (int k = 0; k < nl; ++k) { rec[k] = -1; for (int i = count - 1; i >= 0; --i) if (recs[i].tag == locks[k].tag) rec[k] = g_mut == 13 && rec[k] >= 0 ? rec[k] : i; }
            VlLockSide sides[16]; for (int k = 0; k < nl; ++k) { sides[k] = locks[k].s; sides[k].id = k; }
            int which = 0, n2 = nl;
            const int pick = vl_look(sides, &n2, g_mut == 10 ? 0 : recs[cur].fp, rec, g_mut == 10 ? cur - 1 : cur, g_mut == 12 && count == 1 ? 2 : count, &applied_p, &which);
            if (pick >= 0) tempo_now = which ? locks[pick].newt : locks[pick].oldt;
            Lock kept[16]; for (int k = 0; k < n2; ++k) { kept[k] = locks[g_mut == 9 ? k : sides[k].id]; kept[k].s = sides[k]; }
            for (int k = 0; k < n2; ++k) locks[k] = kept[k];
            nl = n2;
            const int p = applied_p;
            if (getenv("SL_DEBUG") && trial == atoi(getenv("SL_DEBUG"))) {
                printf("step %d: cur %d count %d recs:", st, cur, count); for (int i = 0; i < count; ++i) printf(" [%u t%d %d]", recs[i].fp % 1000, recs[i].tag, recs[i].tempo);
                printf("\n   locks:"); for (int k = 0; k < nl; ++k) printf(" {b%u a%u s%d tag%d %d->%d}", locks[k].s.fp_before % 1000, locks[k].s.fp_after % 1000, locks[k].s.side, locks[k].tag, locks[k].oldt, locks[k].newt);
                printf("\n   p %d tempo %d want %d\n", p, tempo_now, recs[cur].tempo);
            }
            CHECK(tempo_now == recs[cur].tempo, "follow trial %d step %d: tempo %d, the record's %d (p %d of %d)", trial, st, tempo_now, recs[cur].tempo, p, nl);
            if (tempo_now != recs[cur].tempo) tempo_now = recs[cur].tempo;  // one failure a trial is enough to count
            if (rnd() % 5 == 0 && nl < 16) {                                  // a lock, right after a look
                const uint32_t before = recs[cur].fp; const int oldt = tempo_now; const int newt = 400 + (int)(rnd() % 1800);
                snap(next_tag, newt, 0); tempo_now = newt;
                locks[nl].s = { before, recs[cur].fp, 1, 0, cur, count, 0 }; locks[nl].tag = next_tag++; locks[nl].oldt = oldt; locks[nl].newt = newt; ++nl;
                // a look right after the lock (the pack's switch makes one): every lock's last record and count
                for (int k = 0; k < nl; ++k) for (int i = count - 1; i >= 0; --i) if (recs[i].tag == locks[k].tag) { locks[k].s.rec_last = i; locks[k].s.count_last = count; }
                applied_p = 0; for (int k = 0; k < nl; ++k) applied_p += locks[k].s.side && !locks[k].s.dead;
            }
        }
    }
}

static int run_checks() {
    check_mul_div(); check_floats(); check_ratio_scale(); check_render(); check_follow();
    printf("speedlock_test: %ld checks, %ld failed%s\n", g_checks, g_fail, g_mut ? " (a mistake was put in)" : "");
    return g_fail ? 1 : 0;
}

// render: the source file played at num / den by the pack's own arithmetic (the whole file, chunk by chunk as the pack
// does, the window three chunks wide).
static int render(const char* in, const char* outp, float num, float den) {
    FILE* f = fopen(in, "rb"); if (!f) { perror(in); return 2; }
    std::vector<int32_t> src; int32_t buf[4096]; size_t got;
    while ((got = fread(buf, 4, 4096, f)) > 0) src.insert(src.end(), buf, buf + got);
    fclose(f);
    const vi32 frames = (vi32)(src.size() / 2);
    const VlFix step = vl_ratio(fbits(num), fbits(den)), delay = vl_fir_delay(step);
    const vi32 gain = vl_gain_q28(t0());
    // how long the result is: the source's frames / step
    const vi32 outn = vl_scale(frames, fbits(den), fbits(num));
    std::vector<int32_t> out(2 * (size_t)outn + 2 * VL_CHUNK), win(2 * 3 * VL_CHUNK);
    for (int c = 0; c * VL_CHUNK < outn; ++c) {
        int first, last;
        if (!vl_sources(c, step, delay, &first, &last)) continue;
        for (int k = 0; k < 3; ++k)
            for (int i = 0; i < VL_CHUNK; ++i) {
                const long at = (long)(first + k) * VL_CHUNK + i;
                win[2 * (k * VL_CHUNK + i)] = at < frames && k <= last - first ? src[2 * at] : 0;
                win[2 * (k * VL_CHUNK + i) + 1] = at < frames && k <= last - first ? src[2 * at + 1] : 0;
            }
        const VlFix x0 = vl_source_at(c * VL_CHUNK, step, delay);
        vl_render(&out[2 * (size_t)c * VL_CHUNK], VL_CHUNK, win.data(), first * VL_CHUNK, 3 * VL_CHUNK, x0, step, t0(), gain);
    }
    FILE* o = fopen(outp, "wb"); if (!o) { perror(outp); return 2; }
    fwrite(out.data(), 4, 2 * (size_t)outn, o); fclose(o);
    printf("render: %d frames in, %d out, step %d + %u / 2^32, delay %d + %u / 2^32, gain %d\n", frames, outn, step.i, step.f,
           delay.i, delay.f, gain);
    return 0;
}

// The start's rule against its spec, every combination: a journal for the lock never rolls a tape forward from its
// old maps and clips (they differ from the new ones) whatever the tempo; the tempo decides only when old and new are
// the same on the disk. `v5` checks speedlock 5's rule instead (it must fail: the test can fail).
static int check_never_began(bool v5) {
    int bad = 0, cases = 0;
    for (int m = 0; m < 512; ++m) {
        const int want = m & 1, is_old = (m >> 1) & 1, is_new = (m >> 2) & 1, x_old = (m >> 3) & 1, x_new = (m >> 4) & 1,
                  c_old = (m >> 5) & 1, c_new = (m >> 6) & 1, missing = (m >> 7) & 1, tempo_old = (m >> 8) & 1;
        const int got = v5 ? (want && is_old && x_old && c_old && tempo_old)
                           : vl_never_began(want, is_old, is_new, x_old, x_new, c_old, c_new, missing, tempo_old);
        const int old_files = want && is_old && x_old && c_old;
        const int same = is_old && is_new && x_old && x_new && c_old && c_new && !missing;
        const int spec = old_files && (!same || tempo_old);
        ++cases;
        if (got != spec) {
            if (bad < 4) printf("  never_began%s: want %d old %d new %d x_old %d x_new %d c_old %d c_new %d missing %d tempo_old %d: %d, spec %d\n",
                                v5 ? " (v5)" : "", want, is_old, is_new, x_old, x_new, c_old, c_new, missing, tempo_old, got, spec);
            ++bad;
        }
    }
    printf("never began%s: %d cases, %d against the spec\n", v5 ? " (speedlock 5's rule)" : "", cases, bad);
    return bad;
}

int main(int argc, char** argv) {
    if (argc >= 2 && !strcmp(argv[1], "recover")) return check_never_began(argc >= 3 && !strcmp(argv[2], "v5")) ? 1 : 0;
    if (argc >= 2 && !strcmp(argv[1], "check")) {
        const bool real = load_table(argc >= 3 ? argv[2] : nullptr);
        printf("speedlock_test: %s table\n", real ? "TE's" : "a stand-in");
        return run_checks();
    }
    if (argc >= 4 && !strcmp(argv[1], "mutate")) {
        load_table(argv[2]); g_mut = atoi(argv[3]);
        return run_checks() ? 0 : 1;                           // a mutation must fail the checks
    }
    if (argc >= 7 && !strcmp(argv[1], "render")) {
        load_table(argv[2]);
        auto arg = [](const char* a) { return !strncmp(a, "0x", 2) ? bitsf((uint32_t)strtoul(a, nullptr, 16)) : (float)atof(a); };
        return render(argv[3], argv[4], arg(argv[5]), arg(argv[6]));
    }
    printf("usage: check [TABLE] | mutate TABLE N | render TABLE IN OUT NUM DEN | recover [v5]\n");
    return 2;
}
