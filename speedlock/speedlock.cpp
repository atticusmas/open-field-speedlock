// speedlock: lock in the tape's varispeed on the OP-1 Field (OS 1.7.3), a pack of level 6 with one place.
//
// What the player meets. On TE's tape screen, hold the grey (3rd) encoder down: a popup in TE's look asks
// "lock speed +3 / to 142.7 bpm?". A second grey click locks it; any other key, a turn or six seconds cancel. Then
// every track's audio is played through TE's own resampler at the tape's speed and written back onto the same tape,
// the tempo becomes the old one times the speed (to 0.1 BPM, made an even bar as TE's setter makes it), the speed goes
// back to +0, and the clips and the loop move with the audio. At +0 the tape sounds as it did at the old speed. TE's
// own undo (hold tape, press <<) takes the lock back; redo (tape, >>) gives it again.
//
// How it is safe. TE's tape store is copy-on-write: a tape is 8,192 chunks of 128 KiB; each undo record holds four
// track maps (969 chunks a track) and the clip table; a reference byte a chunk says which records hold it
// (the README, "What it does, and why it is safe"). The lock never writes a chunk any record holds:
//   1. the plan (on the main loop, under TE's tape lock): every condition checked, the new tempo, the clips' new
//      places, the chunks to render; one FREE chunk reserved for each (its reference byte given the live record's bit,
//      so TE's allocator passes it by; on the disk nothing names it);
//   2. the render, one chunk a pass of the main loop: the old audio read with TE's partition read, played through
//      TE's own 16-tap, 64-phase table (read from the firmware's memory, never carried), written into the reserved
//      chunk; cancellable at any pass, which gives the reserved chunks back;
//   3. a journal (user/pf/speedlock/journal.bin: the old and the new maps, clips, tempo, loop, speed), written by the
//      base as a temporary file renamed over the old one;
//   4. the switch, in one pass under TE's tape lock: TE's own snapshot (take_snapshot_ex: TE's undo point), the new
//      blocks through TE's map setter, the clips' places in the live record's table and TE's relink of the tape's
//      document, the map file saved at once by TE's own flush, the cache marked stale, then TE's tempo setter, the
//      speed word with TE's apply, the loop through TE's setters and TE's save of the tape's settings.
// A power cut before 4 leaves the old tape whole (the new chunks are free again at the next start). Between 4 and the
// last of TE's two files (the map, the tape's document) the journal says what the tape must become, and the next start
// finishes it (or, after an undo, takes it back) before anything else touches the tape.
//
// One place of the firmware (profile.json): in the main loop (0x8c0b2d10), the call of TE's tape service, made on every
// pass. Our function makes TE's call, then one step of ours: the same thread on which TE runs its edits and its tape
// service, so none of them runs beside ours.
#include "build_r6e_card.h"
#include "speedlock_core.h"

typedef unsigned int u32;
typedef int i32;
typedef unsigned short u16;
typedef unsigned char u8;

extern "C" const Op1fCard op1f_card_speedlock OP1F_NAMED("op1f_card_speedlock");

// ---------------------------------------------------------------- the firmware (OS 1.7.3+0); each
#define FW(type, addr) ((type)(addr##u))
typedef int (*IntFn)();
typedef int (*IntIntFn)(int);
typedef void (*VoidFn)();
typedef void (*Void1Fn)(u32);
typedef void (*Void2Fn)(i32, i32);
typedef void (*Void3Fn)(i32, i32, i32);
typedef int (*PartFn)(int handle, u32 offset, u32 bytes, void* buffer);
typedef int (*SemTakeFn)(u32 handle, u32 ticks);
typedef void* (*PtrFn)();
typedef void (*PtrArgFn)(void*);
typedef int (*FileSizeFn)(const char* path);
typedef int (*FileOpenFn)(const char* path, const char* mode);
typedef int (*FileReadFn)(void* buffer, int size, int count, int fd);
typedef int (*FileCloseFn)(int fd);

#define TE_TAPE_SERVICE FW(IntIntFn, 0x8f01f6b8)     // (flush only): chunk loads and writes, then the map's idle flush
#define TE_TAPE_INDEX FW(IntFn, 0x8fc219a8)          // the open tape 0..7, -1 none
#define TE_TAPE_HANDLE FW(IntFn, 0x8fc21994)         // its partition's handle, -1 none
#define TE_MAP_SET FW(Void3Fn, 0x8fc22650)           // (track, chunk, block): the live record's map, its bits kept
#define TE_COUNT_FREE FW(IntFn, 0x8fc22804)          // chunks no record holds
#define TE_SNAPSHOT FW(Void2Fn, 0x8fc23128)          // take_snapshot_ex(min free, tag): TE's undo point
#define TE_MAP_DIRTY FW(VoidFn, 0x8fc22064)
#define TE_MAP_FLUSH FW(VoidFn, 0x8fc230f4)          // the map file saved now if dirty (a temporary renamed)
#define TE_INVALIDATE FW(Void2Fn, 0x8fc218f8)        // (start, end frames): cache slots over them loaded again
#define TE_CLIPS FW(PtrFn, 0x8d4ed944)               // the live clip table
#define TE_RELINK FW(PtrArgFn, 0x8d4ee6f8)           // the tape document's "clips" made again from the table
typedef void (*ClipSetFn)(void* store, i32 id, const i32* record, i32 to_document);
#define TE_CLIP_SET FW(ClipSetFn, 0x8d4ee98c)          // a record into the store at an id, its bit and the count (8 tracks' loader's call)
#define TE_EDIT_BUSY FW(IntFn, 0x8f00bfbc)           // TE's edit queue: 0 idle
#define TE_PART_READ FW(PartFn, 0x8d500688)
#define TE_PART_WRITE FW(PartFn, 0x8d500b88)
#define TE_PART_SYNC FW(VoidFn, 0x8d500f94)
#define TE_SEM_TAKE FW(SemTakeFn, 0x8c04fdc4)        // (semaphore, ticks): not 0 when taken
#define TE_SEM_GIVE FW(Void1Fn, 0x8fca8272)          // (the semaphore's word's address)
#define TE_TEMPO_SET FW(Void2Fn, 0x8fc9f07c)         // (bpm float bits, round): asserts 40..220
#define TE_SPEED_STEP FW(Void2Fn, 0x8d50ff34)        // (0, 0) applies the speed word
#define TE_LOOP_IN FW(IntIntFn, 0x8f020144)
#define TE_LOOP_OUT FW(IntIntFn, 0x8f0201a8)
#define TE_TAPE_MODEL FW(PtrFn, 0x8c0c1dd0)          // the tape's settings object
#define TE_MODEL_CHANGED FW(PtrArgFn, 0x8fca1ed2)    // its settings written into the tape's document soon
#define TE_FILE_SIZE FW(FileSizeFn, 0x8c051f9c)
#define TE_FILE_OPEN FW(FileOpenFn, 0x8fc8a9d8)
#define TE_FILE_READ FW(FileReadFn, 0x8fc8a9a8)
#define TE_FILE_CLOSE FW(FileCloseFn, 0x8fc8a994)

enum : u32 {
    A_MODE = 0x11905a04u,          // the transport: 0 stopped, 1 record, 2 play (a byte)
    A_REC_STATE = 0x848ce528u,     // 2 / 5 waiting (REC held / armed), 3 4 6 recording
    A_RECORDING = 0x848ce538u,     // a byte: recording
    A_SPEED = 0x84c62228u,         // the varispeed word: semitones x 1024, 512 at rest (16 bits)
    A_SPEEDS = 0x848cdcf8u,        // 37 words: the speed of each step -24 .. +12, Q27
    A_EXT_SPEED = 0x84c6221cu,     // a byte: an outside clock drives the speed (sync 2 and 4)
    A_TEMPO = 0x8490c8fcu,         // the tempo, a float
    A_SYNC = 0x8490c8f4u,          // 0 FREE, 1 BEAT MATCH, ...
    A_TAPE_VERSION = 0x848ce52cu,  // the tape's version: the setter rounds when it is not 0
    A_LOOP_IN = 0x84c62220u, A_LOOP_OUT = 0x84c62224u,
    A_LOOP_SET = 0x11905a4du, A_LOOP_ENGAGED = 0x11905a4eu,
    A_SNAP = 0x848cff90u, A_SNAPS = 0x848cff94u, A_MAP_DIRTY = 0x848cff9cu,
    A_RECORDS = 0x84c68d88u,       // 8 records of 22,160 bytes: 4 x 969 map words, the clip table at +0x1e48, a tag at +22156
    A_REFS = 0x84c94208u,          // 8,192 reference bytes: bit n, record n holds the chunk
    A_CLIP_STATE = 0x8401ebe0u,    // TE's clip table's edit state: 0 idle
    A_CLIP_PTR = 0x8401ebe4u,      // the live clip table
    A_SLOTS = 0x84c68ae8u,         // 24 cache slot records of 28 bytes
    A_TAPE_LOCK = 0x84c62214u,     // the tape service's semaphore
    A_FIR = 0x11904af4u,           // the resampler's phase-0 word: tap k of phase f at -4f + 0x100k
    A_PARTS = 0x84020c4cu,         // the raw partitions, 20 bytes each, +0x10 open
    A_MODE_RB = 0x848daec0u        // the text "rb"
};
enum { REC_BYTES = 22160, REC_CLIPS = 0x1e48, REC_TAG = 22156, MAP_WORDS = 4 * VL_CHUNKS, ALL_WORDS = 8 * VL_CHUNKS, CLIP_MAX = 512,
       CLIP_SIZE = 28, CLIP_HAS = 0x3800, CHUNK_BYTES = 0x20000, POOL = 8192, MARGIN = 64 };
// Our undo records' tags: negative, so TE's undo reloads the changed range (a tag of 0 or more is a place to go to);
// one a lock of this session, so a lock's record is told apart from another's.
enum : u32 { TAG_BASE = 0x8d10c400u, TAG_MASK = 0xffffff00u };
static inline int is_ours(i32 tag) { return ((u32)tag & TAG_MASK) == TAG_BASE; }

#define R8(a) (*(volatile u8*)(a))
#define R16(a) (*(volatile short*)(a))
#define R32(a) (*(volatile u32*)(a))
#define RI(a) (*(volatile i32*)(a))

// 8 tracks' API for another pack (our 8 tracks 13 offers it; Faust's 11 does not, and then tracks 5-8 are refused
// when they hold a clip, as speedlock 3 does): the maps of tracks 5-8 by undo record, a check that nothing of tracks
// 5-8 is in flight, and the live record's entry set as TE's map setter sets TE's. Weak: an unbound name is 0.
extern "C" const u32 op1f_ext_api asm("op1f_ext_api") __attribute__((weak));
extern "C" const u16* op1f_ext_map(i32 record, i32 track) asm("op1f_ext_map") __attribute__((weak));
extern "C" int op1f_ext_quiet() asm("op1f_ext_quiet") __attribute__((weak));
extern "C" int op1f_ext_put(i32 track, i32 logical, u32 physical) asm("op1f_ext_put") __attribute__((weak));
// On since speedlock 5: a power cut between 8 tracks' file and TE's map file can leave 8 tracks' new map beside the
// old clips, and 8 tracks' loader then takes out a clip of tracks 5-8 with nothing under it before this pack's
// recovery runs; the journal carries every clip's whole record and the recovery puts such a clip back.
static int ext_api() { return &op1f_ext_api && &op1f_ext_map && &op1f_ext_quiet && &op1f_ext_put && op1f_ext_api == 1u; }


// ---------------------------------------------------------------- working memory
// The maps are eight tracks wide: TE's four, then tracks 5-8 (8 tracks' maps through its API, speedlock 4; none
// without it). A job: one output chunk, track << 29 | chunk << 16 | block.
enum : u32 { M_WIN = 0, M_OUT = 3u * CHUNK_BYTES, M_JRN = 4u * CHUNK_BYTES, JRN_ROOM = 128u * 1024u,
             M_JOBS = M_JRN + JRN_ROOM, JOBS_ROOM = 32u * 1024u, M_DOC = M_JOBS + JOBS_ROOM, DOC_ROOM = 16u * 1024u,
             M_SUMS = M_DOC + DOC_ROOM, M_OLDMAP = M_SUMS + 32u * 1024u, M_NEWMAP = M_OLDMAP + 16u * 1024u,
             M_CLIPS = M_NEWMAP + 16u * 1024u, M_BITS_F = M_CLIPS + 12u * 1024u, M_BITS_S = M_BITS_F + 1024u,
             M_EXTRA = M_BITS_S + 1024u, EXTRA_MAX = 512, M_CLIPREC = M_EXTRA + 2u * EXTRA_MAX,
             CLIPREC_WORDS = 7, M_BYTES = M_CLIPREC + 512u * 4u * CLIPREC_WORDS };
static_assert(M_BYTES == 799744u, "the memory ask in recipe.json");

// ---------------------------------------------------------------- what the threads share (single words)
enum { ST_IDLE, ST_RENDER, ST_RENDERED, ST_DONE, ST_REFUSED, ST_CANCELLED, ST_FAILED };
enum { RQ_NONE, RQ_PLAN, RQ_SWITCH, RQ_RECOVER };
enum { R_OK, R_PLAYING, R_DISK, R_NO_TAPE, R_BUSY, R_SPEED0, R_SYNC, R_BPM_HIGH, R_BPM_LOW, R_TOO_LONG, R_FULL,
       R_EXT, R_SHORT, R_MEMORY, R_UNKNOWN, R_CHANGED, R_IO, R_JOURNAL, R_EXT_SOUND, R_COUNT };

static volatile i32 g_state, g_req, g_code, g_cancel, g_disk, g_popup;   // g_state: the service's; g_req: the frame's
static volatile u32 g_done, g_total;                                      // render progress (chunks)
static volatile u32 g_passes, g_busy_passes, g_lock_misses, g_edges, g_recovered, g_follows;
static volatile i32 g_switch_cur;                                         // the undo record the lock made, -1 none
static volatile u32 g_ext_put_fails;                                      // entries of tracks 5-8 8 tracks refused at the switch

// The plan: made by the service, read by the frame once the state says so.
struct Plan {
    i32 tape, handle, cur, count, step_word, step;                        // step: semitones
    u32 speed_q27, played_4096;
    u32 old_bits, new_req_bits, new_set_bits, old_tenths, new_tenths, round;
    VlFix s, delay;
    i32 loop_in, loop_out, new_in, new_out;
    i32 nclips; i32 last_end, new_end;
    u32 jobs, free_before;
    i32 gain;
    u32 nextra;                                                           // chunks outside every map, read silent
    i32 ext;                                                              // 1: tracks 5-8 locked too (8 tracks' API)
    u32 ext_jobs;                                                         // of the jobs, those of tracks 5-8
};
static Plan g_plan;
// The old and new maps and the clips' moves live in the working memory (the pack's room stays small).
struct ClipMove { u16 id, track; i32 start, stop, nstart, nstop; };
static u8* mem();
#define g_old_map ((u16*)(mem() + M_OLDMAP))
#define g_new_map ((u16*)(mem() + M_NEWMAP))
#define g_clips ((ClipMove*)(mem() + M_CLIPS))
enum { MAP_BYTES = 2 * MAP_WORDS, ALL_BYTES = 2 * ALL_WORDS };
static u32 g_job_next;                                                    // the next job to render
static volatile i32 g_tag;                                                // the tag the next switch gives its record

// What a lock changed besides the audio and the clips (TE's undo brings those back itself): kept for every lock of
// this tape that TE's undo history may still hold, so TE's undo and redo of any of them is followed (speedlock 2: on
// the main loop, at every pass, by vl_look: the tape's own state and TE's undo record of each lock's tag).
// Everything here is the main loop's alone; the frame only reads the counters.
enum { LOCKS = 16 };
struct LockRec { i32 tag, tape, old_word, in, out, nin, nout; u32 old_bits, req_bits, round, old_tenths, new_tenths; };
static LockRec g_lockrec[LOCKS];                       // by slot (a VlLockSide's id)
static VlLockSide g_sides[LOCKS];                      // the living locks of the tape, in the order they were made
static int g_nlocks, g_applied_p, g_follow_tape = -1;
static volatile u32 g_follow_seq, g_follow_info;       // the main loop's: a follow done (lock slot << 1 | which)
static u32 g_fp_before;                                // the plan's: the tape's state before the lock
static volatile i32 g_plan_slot = -1;                  // the slot of the lock g_plan (and the journal's maps) describes
static void lock_from_plan(LockRec& L, i32 tag);

// ---------------------------------------------------------------- small helpers
static u8* mem() { return (u8*)op1f_memory(&op1f_card_speedlock, 0); }
static u32* jobs() { return (u32*)(mem() + M_JOBS); }                     // job: track << 29 | chunk << 16 | block
static inline int job_track(u32 j) { return (int)(j >> 29); }
static inline int job_chunk(u32 j) { return (int)((j >> 16) & 0x3ffu); }
static u32* sums() { return (u32*)(mem() + M_SUMS); }
static u16* live_map(i32 cur) { return (u16*)(A_RECORDS + (u32)cur * REC_BYTES); }
static u8* live_clips(i32 cur) { return (u8*)(A_RECORDS + (u32)cur * REC_BYTES + REC_CLIPS); }
static inline int has_clip(const u8* t, int r) { return (((const u16*)(t + CLIP_HAS))[r >> 4] >> (r & 15)) & 1; }
static inline i32 clip_word(const u8* t, int r, int off) { return *(const i32*)(t + r * CLIP_SIZE + off); }
static u32 chunk_sum(const u32* w) { u32 s = 0; for (u32 i = 0; i < CHUNK_BYTES / 4; ++i) s = ((s << 1) | (s >> 31)) + w[i]; return s; }
static void words_copy(void* d, const void* s, u32 bytes) { u32* a = (u32*)d; const u32* b = (const u32*)s; for (u32 i = 0; i < bytes / 4; ++i) a[i] = b[i]; }
static void words_zero(void* d, u32 bytes) { u32* a = (u32*)d; for (u32 i = 0; i < bytes / 4; ++i) a[i] = 0; }

static int lock_take() { return TE_SEM_TAKE(R32(A_TAPE_LOCK), 50u) != 0; }
static void lock_give() { TE_SEM_GIVE(A_TAPE_LOCK); }

static int slots_quiet() {                                                // no cache slot waits to be written
    for (int i = 0; i < 24; ++i) {
        const u8* s = (const u8*)(A_SLOTS + 28u * (u32)i);
        if (s[2] || *(const u16*)(s + 4)) return 0;
    }
    return 1;
}
// The chunks of the live record that none of TE's four maps names. 8 tracks keeps the maps of tracks 5-8 in its own
// memory and offers them to no other pack (speedlock 1 asked for them by name, weakly, and was never given them: the
// loader's "1 optional names nobody offers"). It takes their chunks from TE's allocator, so TE's reference bytes stay
// the one record of what is held: such a chunk is a chunk of tracks 5-8 (or of something this pack does not know).
// Whether tracks 5-8 are in use is a matter of their clips, which stand in TE's clip table with the others (tracks
// 4..7; 8 tracks' "op1f_clips" is the tape document's copy): a clip there, and the lock is refused. A chunk no clip
// covers is a leftover; 8 tracks still plays it where its map puts it, so it must be silence to be left as it is:
// the render's first steps read each one (speedlock 3; a tape of the author's has one, silent: 8 tracks' "ext play"
// counted no block with signal while the tape played over it). bits: POOL bits of work space, the caller's own; list:
// EXTRA_MAX chunk numbers, or 0. Answers the count (more than EXTRA_MAX: only the first EXTRA_MAX listed).
static volatile u32 g_ext_extra;
static u32 ext_count(i32 cur, u32* bits, u16* list) {
    for (int i = 0; i < POOL / 32; ++i) bits[i] = 0;
    const u16* m = live_map(cur);
    for (int i = 0; i < MAP_WORDS; ++i) { const u32 b = m[i]; if (b < (u32)POOL) bits[b >> 5] |= 1u << (b & 31u); }
    if (ext_api()) for (int t = 0; t < 4; ++t) {                          // 8 tracks' own maps: not outside
        const u16* e = op1f_ext_map(cur, t);
        if (e) for (int c = 0; c < VL_CHUNKS; ++c) { const u32 b = e[c]; if (b < (u32)POOL) bits[b >> 5] |= 1u << (b & 31u); }
    }
    const u8 bit = (u8)(1u << (u32)cur);
    u32 extra = 0;
    for (u32 c = 0; c < (u32)POOL; ++c) if ((R8(A_REFS + c) & bit) && !((bits[c >> 5] >> (c & 31u)) & 1u)) {
        if (list && extra < (u32)EXTRA_MAX) list[extra] = (u16)c;
        ++extra;
    }
    g_ext_extra = extra;
    return extra;
}
static int clips_5_8(i32 cur) {                                         // clips of tracks 5-8 in the live record
    const u8* t = live_clips(cur); int n = 0;
    for (int r = 0; r < CLIP_MAX; ++r) if (has_clip(t, r) && clip_word(t, r, 0) >= 4) ++n;
    return n;
}

// The quick conditions, from any of our threads: 0 or a refusal.
static int quick_conditions() {
    if (g_disk) return R_DISK;
    if (TE_TAPE_INDEX() < 0 || TE_TAPE_HANDLE() < 0) return R_NO_TAPE;
    if (R8(A_MODE) != 0 || RI(A_REC_STATE) != 0 || R8(A_RECORDING) != 0) return R_PLAYING;
    const i32 word = R16(A_SPEED);
    if ((word >> 10) == 0) return R_SPEED0;
    if (R8(A_EXT_SPEED) != 0 && R32(A_SYNC) != 0) return R_SYNC;
    return R_OK;
}

static int recover_step();
static void settings(const LockRec& p, int locked);

// The live record's state: its four maps and every clip of its table (track, start, stop).
static u32 fingerprint(i32 cur) {
    const u32* m = (const u32*)live_map(cur);
    u32 h = 0x811c9dc5u;
    for (int i = 0; i < MAP_WORDS / 2; ++i) h = vl_fp_mix(h, m[i]);
    if (ext_api()) for (int t = 0; t < 4; ++t) {                          // tracks 5-8, when 8 tracks shows them
        const u16* e = op1f_ext_map(cur, t);
        if (e) for (int c = 0; c < VL_CHUNKS; ++c) h = vl_fp_mix(h, e[c]);
    }
    const u8* t = live_clips(cur);
    for (int r = 0; r < CLIP_MAX; ++r) if (has_clip(t, r)) {
        h = vl_fp_mix(h, (u32)r | ((u32)clip_word(t, r, 0) << 16));
        h = vl_fp_mix(h, (u32)clip_word(t, r, 0x14)); h = vl_fp_mix(h, (u32)clip_word(t, r, 0x18));
    }
    return h ? h : 1u;                                                    // 0 is lock_add's "no fingerprint"
}

// One look of the follow (vl_look): the tape's state now, each lock's undo record; the settings put when the position
// moved. put = 0: only the memory brought up to date (right after a switch).
static void follow_look(int put) {
    const i32 tape = TE_TAPE_INDEX(), cur = RI(A_SNAP), count = RI(A_SNAPS);
    if (tape != g_follow_tape) { g_nlocks = 0; g_applied_p = 0; g_follow_tape = tape; }   // a load empties TE's history
    if (!g_nlocks || tape < 0 || (u32)cur > 7u || count < 1 || count > 8 || cur >= count) return;
    // while a take records or the disk mode is open, nothing is put: the look waits (it reads the state, so it loses
    // nothing by waiting). Playing is fine: an undo may come while the tape plays
    if (put && (g_disk || R8(A_MODE) == 1 || RI(A_REC_STATE) != 0 || R8(A_RECORDING) != 0)) return;
    i32 rec[LOCKS];
    for (int k = 0; k < g_nlocks; ++k) {                                  // the first record with the tag: the lock's own
        rec[k] = -1;
        const i32 tag = g_lockrec[g_sides[k].id].tag;
        for (i32 r = 0; r < count; ++r) if (*(const i32*)(A_RECORDS + (u32)r * REC_BYTES + REC_TAG) == tag) { rec[k] = r; break; }
    }
    int which = 0, n = g_nlocks;
    const vi32 pick = vl_look(g_sides, &n, fingerprint(cur), rec, cur, count, &g_applied_p, &which);
    g_nlocks = n;
    if (!put || pick < 0) return;
    settings(g_lockrec[pick], which);
    ++g_follows; g_follow_info = ((u32)pick << 1) | (u32)which; g_follow_seq = g_follow_seq + 1;
}

// A lock just switched in: into the store (the oldest that is past for good gives way when it is full).
static void lock_add(i32 cur) {
    if (g_nlocks == LOCKS) {
        for (int k = 1; k < LOCKS; ++k) g_sides[k - 1] = g_sides[k];
        g_nlocks = LOCKS - 1; if (g_applied_p > 0) --g_applied_p;
    }
    int slot = 0;
    for (; slot < LOCKS; ++slot) { int used = 0; for (int k = 0; k < g_nlocks; ++k) if (g_sides[k].id == slot) used = 1; if (!used) break; }
    lock_from_plan(g_lockrec[slot], g_tag);
    g_plan_slot = slot;
    VlLockSide& s = g_sides[g_nlocks];
    s.fp_before = g_fp_before; s.fp_after = fingerprint(cur); s.side = 1; s.dead = 0; s.rec_last = cur; s.count_last = RI(A_SNAPS); s.id = slot;
    if (s.fp_after == s.fp_before) s.fp_before = s.fp_after = 0;      // nothing to tell the sides apart: TE's index decides
                                                                      // (a fingerprint is never 0: see fingerprint())
    g_nlocks = g_nlocks + 1;
    g_follow_tape = g_plan.tape;
    follow_look(0);                                                       // every lock's record and count as they are now
    int p = 0; for (int k = 0; k < g_nlocks; ++k) p += g_sides[k].side ? 1 : 0;
    g_applied_p = p;
}

// ---------------------------------------------------------------- the service: one step a pass of the main loop
static void give_back() {                                                 // the reserved chunks, free again
    if (TE_TAPE_INDEX() != g_plan.tape || TE_TAPE_HANDLE() != g_plan.handle) return;   // another tape's bytes now: leave them
    u32* j = jobs();
    for (u32 i = 0; i < g_plan.jobs; ++i) R8(A_REFS + (j[i] & 0xffffu)) = 0;
}

static int plan() {
    Plan& p = g_plan;
    if (!mem()) return R_MEMORY;
    int code = quick_conditions(); if (code) return code;
    if (TE_EDIT_BUSY() || R32(A_CLIP_STATE) != 0 || !slots_quiet()) return R_BUSY;
    p.tape = TE_TAPE_INDEX(); p.handle = TE_TAPE_HANDLE();
    if ((u32)p.tape > 7u || !R8(A_PARTS + 20u * (u32)p.tape + 0x10u)) return R_UNKNOWN;
    p.cur = RI(A_SNAP); p.count = RI(A_SNAPS);
    if ((u32)p.cur > 7u || p.count < p.cur + 1 || p.count > 8) return R_UNKNOWN;
    if ((u32)TE_CLIPS() != (u32)live_clips(p.cur) || R32(A_CLIP_PTR) != (u32)live_clips(p.cur)) return R_UNKNOWN;
    p.ext = ext_api();
    if (!p.ext && clips_5_8(p.cur)) return R_EXT;
    if (p.ext && !op1f_ext_quiet()) return R_BUSY;
    p.nextra = ext_count(p.cur, (u32*)(mem() + M_BITS_S), (u16*)(mem() + M_EXTRA));
    if (p.nextra > (u32)EXTRA_MAX) return R_EXT_SOUND;                  // more than it can read through: not left
    // the speed and the tempo
    p.step_word = R16(A_SPEED); p.step = p.step_word >> 10;
    if (p.step < -24 || p.step > 12) return R_UNKNOWN;
    if (RI(A_SPEEDS + 4u * 24u) != (1 << 27)) return R_UNKNOWN;          // the table as this pack knows it
    p.speed_q27 = R32(A_SPEEDS + 4u * (u32)(p.step + 24));
    p.played_4096 = vl_played_4096((i32)p.speed_q27);
    p.old_bits = R32(A_TEMPO);
    const VlFloat ob = vl_float(p.old_bits);
    if (!ob.m || p.played_4096 < 1024u || p.played_4096 > 8192u) return R_UNKNOWN;
    p.old_tenths = vl_tenths_at(p.old_bits, 4096u);
    p.new_tenths = vl_tenths_at(p.old_bits, p.played_4096);
    if (p.new_tenths > 2200u) return R_BPM_HIGH;
    if (p.new_tenths < 400u) return R_BPM_LOW;
    p.new_req_bits = vl_tenths(p.new_tenths);
    p.round = (R32(A_SYNC) != 0 && RI(A_TAPE_VERSION) > 0) ? 1u : 0u;
    p.new_set_bits = p.round ? vl_te_round(p.new_req_bits) : p.new_req_bits;
    if (!p.new_set_bits) return R_UNKNOWN;
    p.s = vl_ratio(p.new_set_bits, p.old_bits);                          // the source frames an output frame moves on
    if (p.s.i < 0 || (p.s.i == 0 && p.s.f < 0x40000000u) || p.s.i > 2 || (p.s.i == 2 && p.s.f)) return R_UNKNOWN;
    p.delay = vl_fir_delay(p.s);
    p.gain = vl_gain_q28((const i32*)A_FIR);
    if (!p.gain) return R_UNKNOWN;
    // the clips, and the loop: their new places
    const u8* t = live_clips(p.cur);
    p.nclips = 0; p.last_end = 0; p.new_end = 0;
    for (int r = 0; r < CLIP_MAX; ++r) {
        if (!has_clip(t, r)) continue;
        const i32 tr = clip_word(t, r, 0), st = clip_word(t, r, 0x14), sp = clip_word(t, r, 0x18);
        if (tr >= 4 && !p.ext) return R_EXT;
        if (tr > 7) return R_UNKNOWN;
        if (tr < 0 || st < 0 || sp <= st || sp > VL_TAPE_END) return R_UNKNOWN;
        { const i32* rec = (const i32*)(t + r * CLIP_SIZE); i32* keep = (i32*)(mem() + M_CLIPREC) + p.nclips * CLIPREC_WORDS;
          for (u32 w = 0; w < CLIPREC_WORDS; ++w) keep[w] = rec[w]; }               // the whole record, paddings too
        ClipMove& m = g_clips[p.nclips++];
        m.id = (u16)r; m.track = (u16)tr; m.start = st; m.stop = sp;
        m.nstart = vl_scale(st, p.old_bits, p.new_set_bits); m.nstop = vl_scale(sp, p.old_bits, p.new_set_bits);
        if (m.nstart < 0 || m.nstop < 0 || m.nstop > VL_TAPE_END) return R_TOO_LONG;
        if (m.nstop <= m.nstart) return R_SHORT;
        if (sp > p.last_end) p.last_end = sp;
        if (m.nstop > p.new_end) p.new_end = m.nstop;
    }
    p.loop_in = RI(A_LOOP_IN); p.loop_out = RI(A_LOOP_OUT);
    p.new_in = vl_scale(p.loop_in < 0 ? 0 : p.loop_in, p.old_bits, p.new_set_bits);
    p.new_out = vl_scale(p.loop_out < 0 ? 0 : p.loop_out, p.old_bits, p.new_set_bits);
    if (p.new_in < 0 || p.new_out < 0) return R_UNKNOWN;
    if (p.new_in > VL_TAPE_END) p.new_in = VL_TAPE_END;
    if (p.new_out > VL_TAPE_END) p.new_out = VL_TAPE_END;
    // the jobs: every output chunk whose source holds a block of the track
    const u16* map = live_map(p.cur);
    for (int i = 0; i < MAP_WORDS; ++i) g_old_map[i] = map[i];
    for (int t = 0; t < 4; ++t) {                                          // tracks 5-8: 8 tracks' maps, or none
        const u16* e = p.ext ? op1f_ext_map(p.cur, t) : 0;
        if (p.ext && !e) return R_UNKNOWN;
        for (int c = 0; c < VL_CHUNKS; ++c) g_old_map[MAP_WORDS + t * VL_CHUNKS + c] = e ? e[c] : (u16)VL_NONE;
    }
    for (int i = 0; i < ALL_WORDS; ++i) g_new_map[i] = VL_NONE;
    u32* j = jobs(); u32 n = 0; p.ext_jobs = 0;
    for (int tr = 0; tr < (p.ext ? 8 : 4); ++tr) {
        const u16* m = g_old_map + tr * VL_CHUNKS;
        for (int c = 0; c < VL_CHUNKS; ++c) {
            int first, last;
            if (!vl_sources(c, p.s, p.delay, &first, &last)) continue;
            int any = 0; for (int k = first; k <= last && !any; ++k) any = m[k] != VL_NONE;
            if (!any) continue;
            if (n >= JOBS_ROOM / 4u) return R_UNKNOWN;
            j[n++] = ((u32)tr << 29) | ((u32)c << 16);
            if (tr >= 4) ++p.ext_jobs;
        }
    }
    p.jobs = n;
    p.free_before = (u32)TE_COUNT_FREE();
    if (p.free_before < n + (u32)MARGIN) return R_FULL;
    // reserve: the lowest free chunks, given the live record's bit (TE's allocator passes them by)
    u32 b = 0;
    for (u32 i = 0; i < n; ++i) {
        while (b < (u32)POOL && R8(A_REFS + b) != 0) ++b;
        if (b >= (u32)POOL) { for (u32 k = 0; k < i; ++k) R8(A_REFS + (j[k] & 0xffffu)) = 0; return R_FULL; }
        R8(A_REFS + b) = (u8)(1u << p.cur);
        j[i] |= b; ++b;
    }
    for (u32 i = 0; i < n; ++i) g_new_map[job_track(j[i]) * VL_CHUNKS + job_chunk(j[i])] = (u16)(j[i] & 0xffffu);
    return R_OK;
}

// The window: source chunks [g_wfirst, g_wfirst + 3) of track g_wtrack, read whole (silence where the map has none),
// at most one chunk a pass (a read of 128 KiB), so the main loop and the display thread under it are never held long.
// Answers 1 when the window holds them all, 0 when one more was read, -1 when a read failed.
static i32 g_wtrack = -1, g_wfirst = -1, g_wvalid = 0;
static int window_step(int tr, int first, int last) {
    u8* win = mem() + M_WIN;
    if (last - first > 2) return -1;
    if (tr != g_wtrack || first < g_wfirst || first > g_wfirst + 2) g_wvalid = 0;
    else if (first > g_wfirst) {                                          // slide left by whole chunks
        const int sh = first - g_wfirst;
        words_copy(win, win + (u32)sh * CHUNK_BYTES, (u32)(3 - sh) * CHUNK_BYTES);
        g_wvalid = g_wvalid > sh ? g_wvalid - sh : 0;
    }
    g_wtrack = tr; g_wfirst = first;
    if (g_wvalid >= 3) return 1;
    const u16* m = g_old_map + tr * VL_CHUNKS;
    u8* at = win + (u32)g_wvalid * CHUNK_BYTES; const int c = first + g_wvalid;
    if (c >= VL_CHUNKS || m[c] == VL_NONE) words_zero(at, CHUNK_BYTES);
    else if (TE_PART_READ(g_plan.handle, (u32)m[c] << 17, CHUNK_BYTES, at) < 0) { g_wvalid = 0; return -1; }
    g_wvalid = g_wvalid + 1;
    return g_wvalid >= 3 ? 1 : 0;
}

// One step of the job g_job_next: a read of the window, or half the chunk worked out and written (64 KiB).
// Answers 1 when the job is done, 0 when there is more of it, -1 when a read or a write failed.
enum { HALF = VL_CHUNK / 2 };
static i32 g_half; static u32 g_sum;
static int render_step() {
    const u32 jb = jobs()[g_job_next];
    const int tr = job_track(jb), c = job_chunk(jb); const u32 block = jb & 0xffffu;
    int first, last;
    if (!vl_sources(c, g_plan.s, g_plan.delay, &first, &last)) return -1;
    if (g_half == 0) { const int w = window_step(tr, first, last); if (w <= 0) return w; }
    i32* out = (i32*)(mem() + M_OUT);
    const VlFix x0 = vl_source_at(c * VL_CHUNK + g_half * HALF, g_plan.s, g_plan.delay);
    g_edges += (u32)vl_render(out, HALF, (const i32*)(mem() + M_WIN), first * VL_CHUNK, 3 * VL_CHUNK, x0, g_plan.s,
                              (const i32*)A_FIR, g_plan.gain);
    if (R8(A_REFS + block) != (u8)(1u << (u32)g_plan.cur)) return -1;    // still ours alone, right before the write (stretch's review)
    if (TE_PART_WRITE(g_plan.handle, (block << 17) + (u32)g_half * (CHUNK_BYTES / 2u), CHUNK_BYTES / 2u, out) < 0) return -1;
    if (g_half == 0) g_sum = 0;
    for (u32 i = 0; i < CHUNK_BYTES / 8u; ++i) g_sum = ((g_sum << 1) | (g_sum >> 31)) + (u32)out[i];
    if (g_half == 0) { g_half = 1; return 0; }
    g_half = 0; sums()[g_job_next] = g_sum;
    return 1;
}

// A chunk outside TE's maps (the plan's list, k): read whole; 0 when every sample is 0, 1 when one is not (the chunk
// holds sound 8 tracks would play), -1 when the read failed.
static u32 g_extra_next, g_extra_loud;
static int extra_step(u32 k) {
    const u32 c = ((const u16*)(mem() + M_EXTRA))[k];
    u32* buf = (u32*)(mem() + M_OUT);
    if (TE_PART_READ(g_plan.handle, c << 17, CHUNK_BYTES, buf) < 0) return -1;
    u32 o = 0; for (u32 i = 0; i < CHUNK_BYTES / 4u; ++i) o |= buf[i];
    if (o) { g_extra_loud = c; return 1; }
    return 0;
}

// Still the tape the plan was made for, with nothing changed: 0 or a refusal.
static int unchanged() {
    const int q = quick_conditions(); if (q) return q;
    if (TE_TAPE_INDEX() != g_plan.tape || TE_TAPE_HANDLE() != g_plan.handle) return R_CHANGED;
    if (RI(A_SNAP) != g_plan.cur || RI(A_SNAPS) != g_plan.count) return R_CHANGED;
    if (R16(A_SPEED) != (short)g_plan.step_word || R32(A_TEMPO) != g_plan.old_bits) return R_CHANGED;
    if (TE_EDIT_BUSY() || R32(A_CLIP_STATE) != 0) return R_BUSY;
    return R_OK;
}

static int switch_now() {
    Plan& p = g_plan;
    int code = unchanged(); if (code) return code;
    if (!slots_quiet()) return R_BUSY;
    const u16* map = live_map(p.cur);
    for (int i = 0; i < MAP_WORDS; ++i) if (map[i] != g_old_map[i]) return R_CHANGED;
    if (p.ext) {                                                          // tracks 5-8: quiet, and as the plan read them
        if (!ext_api() || !op1f_ext_quiet()) return R_BUSY;
        for (int tr = 0; tr < 4; ++tr) {
            const u16* e = op1f_ext_map(p.cur, tr);
            if (!e) return R_UNKNOWN;
            for (int c = 0; c < VL_CHUNKS; ++c) if (e[c] != g_old_map[MAP_WORDS + tr * VL_CHUNKS + c]) return R_CHANGED;
        }
    } else if (clips_5_8(p.cur)) return R_EXT;
    const u8* t = live_clips(p.cur);
    int n = 0;
    for (int r = 0; r < CLIP_MAX; ++r) if (has_clip(t, r)) {
        if (n >= p.nclips || g_clips[n].id != r || clip_word(t, r, 0x14) != g_clips[n].start || clip_word(t, r, 0x18) != g_clips[n].stop) return R_CHANGED;
        ++n;
    }
    if (n != p.nclips) return R_CHANGED;
    u32* j = jobs();
    for (u32 i = 0; i < p.jobs; ++i) if (R8(A_REFS + (j[i] & 0xffffu)) != (u8)(1u << p.cur)) return R_CHANGED;
    // the chunks outside every map: the ones read silent, no other (the reserved ones are now outside too)
    {
        u32* bits = (u32*)(mem() + M_BITS_S);
        for (int i = 0; i < POOL / 32; ++i) bits[i] = 0;
        const u16* m2 = g_old_map;                                        // all eight tracks, as checked just above
        for (int i = 0; i < (p.ext ? ALL_WORDS : MAP_WORDS); ++i) { const u32 b = m2[i]; if (b < (u32)POOL) bits[b >> 5] |= 1u << (b & 31u); }
        for (u32 i = 0; i < p.jobs; ++i) { const u32 b = j[i] & 0xffffu; bits[b >> 5] |= 1u << (b & 31u); }
        const u16* ex = (const u16*)(mem() + M_EXTRA);
        for (u32 i = 0; i < p.nextra; ++i) { const u32 b = ex[i]; bits[b >> 5] |= 1u << (b & 31u); }
        const u8 bit = (u8)(1u << (u32)p.cur);
        for (u32 c = 0; c < (u32)POOL; ++c) if ((R8(A_REFS + c) & bit) && !((bits[c >> 5] >> (c & 31u)) & 1u)) return R_CHANGED;
    }
    // 1. TE's undo point: the live record copied to the next and made live (the oldest dropped when all 8 are held)
    TE_PART_SYNC();                                                       // the journal on the flash before TE's map file (stretch's review)
    TE_SNAPSHOT(0, g_tag);
    const i32 cur = RI(A_SNAP);
    if ((u32)cur > 7u || *(const i32*)(A_RECORDS + (u32)cur * REC_BYTES + REC_TAG) != g_tag) return R_UNKNOWN;
    // 2. the reserved chunks held by the new live record alone (the copy gave them its bit too)
    for (u32 i = 0; i < p.jobs; ++i) R8(A_REFS + (j[i] & 0xffffu)) = (u8)(1u << cur);
    // 3. the new blocks through TE's setter: the old block keeps the undo record's bit
    const u16* m = live_map(cur);
    for (int tr = 0; tr < 4; ++tr)
        for (int c = 0; c < VL_CHUNKS; ++c) {
            const int i = tr * VL_CHUNKS + c;
            if (m[i] != g_new_map[i]) TE_MAP_SET(tr, c, g_new_map[i]);
        }
    // 3b. tracks 5-8 through 8 tracks' own setter (its snapshot hook gave the new record the old maps)
    g_ext_put_fails = 0;
    if (p.ext) for (int tr = 0; tr < 4; ++tr) {
        const u16* e = op1f_ext_map(cur, tr);
        for (int c = 0; c < VL_CHUNKS; ++c) {
            const u16 want = g_new_map[MAP_WORDS + tr * VL_CHUNKS + c];
            if (!e || e[c] != want) if (op1f_ext_put(tr, c, want) != 0) ++g_ext_put_fails;
        }
    }
    // 4. the clips' new places in the live table, then TE's relink of the tape document's list
    u8* tl = live_clips(cur);
    for (int k = 0; k < p.nclips; ++k) {
        *(i32*)(tl + g_clips[k].id * CLIP_SIZE + 0x14) = g_clips[k].nstart;
        *(i32*)(tl + g_clips[k].id * CLIP_SIZE + 0x18) = g_clips[k].nstop;
    }
    TE_RELINK(TE_CLIPS());
    // 5. the map file now, by TE's own flush
    TE_MAP_DIRTY();
    TE_MAP_FLUSH();
    g_switch_cur = cur;
    return R_OK;
}

static void lock_from_plan(LockRec& L, i32 tag) {
    const Plan& p = g_plan;
    L.tag = tag; L.tape = p.tape; L.old_word = p.step_word; L.in = p.loop_in; L.out = p.loop_out; L.nin = p.new_in;
    L.nout = p.new_out; L.old_bits = p.old_bits; L.req_bits = p.new_req_bits; L.round = p.round; L.old_tenths = p.old_tenths;
    L.new_tenths = p.new_tenths;
}
// The tape's settings for a state of a lock: 1 the lock's, 0 as before it. Outside TE's tape lock, on the main loop.
static void settings(const LockRec& p, int locked) {
    if (locked) TE_TEMPO_SET((i32)p.req_bits, (i32)p.round);               // rounded as the plan had it
    else TE_TEMPO_SET((i32)p.old_bits, 0);                                // the old float as it was
    R16(A_SPEED) = (short)(locked ? 512 : p.old_word);
    TE_SPEED_STEP(0, 0);
    const i32 in = locked ? p.nin : p.in, out = locked ? p.nout : p.out;
    const u8 eng = R8(A_LOOP_ENGAGED);
    R8(A_LOOP_ENGAGED) = 0;
    if (in < RI(A_LOOP_IN)) { TE_LOOP_IN(in); TE_LOOP_OUT(out); } else { TE_LOOP_OUT(out); TE_LOOP_IN(in); }
    R8(A_LOOP_ENGAGED) = eng;
    TE_MODEL_CHANGED(TE_TAPE_MODEL());
}

static void service_step() {
    ++g_passes;
    const i32 rq = g_req;
    if (rq == RQ_PLAN && g_state == ST_IDLE) {
        follow_look(1);                                                   // the settings as the tape's state has them, first
        if (!lock_take()) { ++g_lock_misses; return; }
        g_plan_slot = -1;                                                 // g_plan is no longer a lock's
        const int code = plan();
        g_fp_before = code ? 0 : fingerprint(g_plan.cur);
        lock_give();
        if (code) { g_code = code; g_state = ST_REFUSED; g_req = RQ_NONE; return; }
        g_done = 0; g_total = g_plan.jobs; g_job_next = 0; g_wtrack = -1; g_half = 0; g_edges = 0; g_extra_next = 0;
        g_state = ST_RENDER; g_req = RQ_NONE;
        return;
    }
    if (g_state == ST_RENDER) {
        int code = g_cancel ? R_CHANGED : unchanged();
        if (g_popup) code = R_CHANGED;
        if (code) {
            if (!lock_take()) { ++g_lock_misses; return; }
            give_back(); lock_give();
            g_code = code; g_state = g_cancel ? ST_CANCELLED : ST_REFUSED;
            return;
        }
        if (g_extra_next < g_plan.nextra) {                              // first: each chunk outside TE's maps silent
            const int r = extra_step(g_extra_next);
            if (r != 0) {
                if (!lock_take()) { ++g_lock_misses; return; }
                give_back(); lock_give();
                g_code = r > 0 ? R_EXT_SOUND : R_IO; g_state = r > 0 ? ST_REFUSED : ST_FAILED; return;
            }
            g_extra_next = g_extra_next + 1;
            return;
        }
        if (g_job_next < g_plan.jobs) {
            const int r = render_step();
            if (r < 0) {
                if (!lock_take()) { ++g_lock_misses; return; }
                give_back(); lock_give();
                g_code = R_IO; g_state = ST_FAILED; return;
            }
            if (r > 0) { ++g_job_next; g_done = g_job_next; }
        }
        if (g_job_next >= g_plan.jobs) { TE_PART_SYNC(); g_state = ST_RENDERED; }
        return;
    }
    if (g_state == ST_RENDERED && (g_cancel || g_popup)) {
        if (!lock_take()) { ++g_lock_misses; return; }
        give_back(); lock_give(); g_code = R_CHANGED; g_state = ST_CANCELLED; g_req = RQ_NONE; return;
    }
    // a request for a state that has moved on (the frame read the state, then the main loop ran first): dropped, so
    // it can never stand for the session (QA's S1, 2026-11-26 night)
    if (rq == RQ_SWITCH && g_state != ST_RENDERED) { g_req = RQ_NONE; return; }
    if (rq == RQ_SWITCH && g_state == ST_RENDERED) {
        // speedlock 1 cleared the request before the switch: a frame that came while the switch ran saw the state
        // still rendered and no request, wrote the journal again and asked again; that request stayed for good and
        // held the follow of TE's undo off (on a unit, 2026-11-26). The request now stays until the state moves.
        if (!lock_take()) { ++g_lock_misses; return; }
        const int code = switch_now();
        if (code) { give_back(); lock_give(); g_code = code; g_state = ST_REFUSED; g_req = RQ_NONE; return; }
        const i32 cur = RI(A_SNAP);
        lock_give();
        TE_INVALIDATE(0, VL_TAPE_END);
        LockRec L; lock_from_plan(L, g_tag);
        settings(L, 1);
        lock_add(cur);
        g_state = ST_DONE; g_req = RQ_NONE;
        return;
    }
    if (rq == RQ_NONE && g_state != ST_RENDER && g_state != ST_RENDERED && g_nlocks) follow_look(1);
    if (rq == RQ_RECOVER) { if (recover_step()) g_req = RQ_NONE; return; }   // kept until done (Fable's review)
}

extern "C" int speedlock_service(int flush_only) OP1F_NAMED("speedlock_service");
extern "C" int speedlock_service(int flush_only) {
    const int r = TE_TAPE_SERVICE(flush_only);
    if (!flush_only) service_step();
    return r;
}

// ---------------------------------------------------------------- the journal: what the tape must become
// Words: magic, bytes, target (1 the lock, 0 the old), tape, old tempo bits, new set bits, old tenths, new tenths,
// old speed word, new speed word, old loop in, out, new loop in, out, clips, jobs, the sum of what follows, tracks
// 5-8 too (1: by 8 tracks' API); then the old maps, the new maps (eight tracks, u16 each), the clips (ClipMove), the
// jobs' blocks and their chunks' sums (pairs of words).
enum : u32 { J_MAGIC = 0x334a4c53u };       // "SLJ3" (speedlock 5: eight tracks and the clips' whole records; an older journal is not taken)
enum { J_HEAD = 18 };
static u32 jr_sum(const u32* w, u32 words) { u32 s = 0x5317u; for (u32 i = 0; i < words; ++i) s = ((s << 5) | (s >> 27)) ^ w[i]; return s; }
static u32 journal_make(int target) {
    u32* w = (u32*)(mem() + M_JRN); const Plan& p = g_plan;
    w[0] = J_MAGIC; w[2] = (u32)target; w[3] = (u32)p.tape; w[4] = p.old_bits; w[5] = p.new_set_bits; w[6] = p.old_tenths;
    w[7] = p.new_tenths; w[8] = (u32)p.step_word; w[9] = 512u; w[10] = (u32)p.loop_in; w[11] = (u32)p.loop_out;
    w[12] = (u32)p.new_in; w[13] = (u32)p.new_out; w[14] = (u32)p.nclips; w[15] = p.jobs; w[17] = (u32)p.ext;
    u8* b = (u8*)(w + J_HEAD);
    words_copy(b, g_old_map, ALL_BYTES); b += ALL_BYTES;
    words_copy(b, g_new_map, ALL_BYTES); b += ALL_BYTES;
    words_copy(b, g_clips, (u32)p.nclips * sizeof(ClipMove)); b += (u32)p.nclips * sizeof(ClipMove);
    words_copy(b, mem() + M_CLIPREC, (u32)p.nclips * 4u * CLIPREC_WORDS); b += (u32)p.nclips * 4u * CLIPREC_WORDS;
    u32* q = (u32*)b;
    for (u32 i = 0; i < p.jobs; ++i) { q[2 * i] = jobs()[i] & 0xffffu; q[2 * i + 1] = sums()[i]; }
    b += 8u * p.jobs;
    const u32 bytes = (u32)(b - (u8*)w);
    w[1] = bytes; w[16] = jr_sum(w + J_HEAD, (bytes / 4u) - J_HEAD);
    return bytes;
}
static_assert(sizeof(ClipMove) == 20, "a clip's move is five words");
static_assert(J_HEAD * 4 + 2 * sizeof(u16) * ALL_WORDS + CLIP_MAX * (sizeof(ClipMove) + 4 * CLIPREC_WORDS) + 8 * (JOBS_ROOM / 4) <= JRN_ROOM, "the journal's room");

// Recovery at a start: the journal read back into the plan's words; the tape made what the journal's target says.
static volatile i32 g_rec_result;           // 0 none, 1 nothing to do, 2 mended, -1 left as it is (changed since)
static volatile i32 g_rec_items;
static volatile u32 g_rec_restored;           // clips of tracks 5-8 put back from the journal at a start
static i32 g_rec_target;
static int journal_take(const u32* w, u32 bytes) {
    if (bytes < J_HEAD * 4u || w[0] != J_MAGIC || w[1] != bytes || w[16] != jr_sum(w + J_HEAD, bytes / 4u - J_HEAD)) return 0;
    Plan& p = g_plan;
    g_rec_target = (i32)w[2]; p.tape = (i32)w[3]; p.old_bits = w[4]; p.new_set_bits = w[5]; p.old_tenths = w[6];
    p.new_tenths = w[7]; p.step_word = (i32)w[8]; p.loop_in = (i32)w[10]; p.loop_out = (i32)w[11]; p.new_in = (i32)w[12];
    p.new_out = (i32)w[13]; p.nclips = (i32)w[14]; p.jobs = w[15]; p.ext = (i32)w[17];
    if (p.nclips < 0 || p.nclips > CLIP_MAX || p.jobs > JOBS_ROOM / 4u || (u32)p.ext > 1u) return 0;
    const u8* b = (const u8*)(w + J_HEAD);
    words_copy(g_old_map, b, ALL_BYTES); b += ALL_BYTES;
    words_copy(g_new_map, b, ALL_BYTES); b += ALL_BYTES;
    words_copy(g_clips, b, (u32)p.nclips * sizeof(ClipMove)); b += (u32)p.nclips * sizeof(ClipMove);
    words_copy(mem() + M_CLIPREC, b, (u32)p.nclips * 4u * CLIPREC_WORDS); b += (u32)p.nclips * 4u * CLIPREC_WORDS;
    const u32* q = (const u32*)b;
    for (u32 i = 0; i < p.jobs; ++i) { jobs()[i] = q[2 * i]; sums()[i] = q[2 * i + 1]; }
    p.new_req_bits = vl_tenths(p.new_tenths);
    p.round = (R32(A_SYNC) != 0 && RI(A_TAPE_VERSION) > 0) ? 1u : 0u;
    p.step = p.step_word >> 10;
    return 1;
}

// Answers 0 when it must run again (the tape lock was busy), 1 when g_rec_result says what came of it.
static int recover_step() {
    Plan& p = g_plan;
    g_rec_items = 0;
    // the tape playing is fine (TE's own undo changes the maps while it plays); a take, never (Fable's review, 5)
    if (TE_TAPE_INDEX() != p.tape || R8(A_MODE) == 1 || RI(A_REC_STATE) != 0 || R8(A_RECORDING) != 0) { g_rec_result = -2; return 1; }
    if (!lock_take()) { ++g_lock_misses; return 0; }
    const i32 cur = RI(A_SNAP);
    const u16* map = live_map(cur);
    // tracks 1-4 and tracks 5-8 each the old or the new: 8 tracks writes its file before TE's, and a cut between the
    // two leaves one part of each
    int is_old = 1, is_new = 1, x_old = 1, x_new = 1, x_empty = 1, j_ext_any = 0;
    for (int i = 0; i < MAP_WORDS; ++i) { if (map[i] != g_old_map[i]) is_old = 0; if (map[i] != g_new_map[i]) is_new = 0; }
    const u16* xm[4] = {0, 0, 0, 0};
    if (p.ext) {
        if (!ext_api()) { lock_give(); g_rec_result = -3; return 1; }   // the journal's tracks 5-8 and no API
        if (!op1f_ext_quiet()) { lock_give(); g_rec_result = -2; return 1; }   // 8 tracks busy: later
        for (int tr = 0; tr < 4; ++tr) {
            xm[tr] = op1f_ext_map(cur, tr);
            if (!xm[tr]) { lock_give(); g_rec_result = -3; return 1; }
            for (int c = 0; c < VL_CHUNKS; ++c) {
                const int i = MAP_WORDS + tr * VL_CHUNKS + c;
                if (xm[tr][c] != g_old_map[i]) x_old = 0;
                if (xm[tr][c] != VL_NONE) x_empty = 0;
                if (g_old_map[i] != VL_NONE || g_new_map[i] != VL_NONE) j_ext_any = 1;
                if (xm[tr][c] != g_new_map[i]) x_new = 0;
            }
        }
    }
    const u8* t = live_clips(cur);
    // each clip the old or the new; a clip of tracks 5-8 may be missing: 8 tracks' loader takes out a clip with nothing
    // under it, and a cut between 8 tracks' file and TE's map leaves its new map beside the old clips. Such a clip is
    // put back from the journal's whole record (speedlock 5). Any other difference: the tape is left as it is.
    int c_old = 1, c_new = 1, c_bad = 0, missing = 0;
    for (int k = 0; k < p.nclips; ++k) {
        const int r = g_clips[k].id;
        if (!has_clip(t, r)) { if (g_clips[k].track >= 4) ++missing; else c_bad = 1; continue; }
        if (clip_word(t, r, 0) != (i32)g_clips[k].track) { c_bad = 1; continue; }
        const i32 st = clip_word(t, r, 0x14), sp = clip_word(t, r, 0x18);
        const int o = st == g_clips[k].start && sp == g_clips[k].stop, n = st == g_clips[k].nstart && sp == g_clips[k].nstop;
        if (!o) c_old = 0;
        if (!n) c_new = 0;
        if (!o && !n) c_bad = 1;
    }
    if (missing && (u32)TE_CLIPS() != (u32)t) c_bad = 1;                   // the store this pack writes must be the live one
    const int want = g_rec_target;
    const int x_lost = p.ext && !x_old && !x_new && x_empty && j_ext_any;  // 8 tracks' file lost: its maps load empty
    if ((!is_old && !is_new) || (!x_old && !x_new && !x_lost) || c_bad) { lock_give(); g_rec_result = -1; return 1; }
    // never began: every map and every clip still there the old one (a clip of tracks 5-8 missing then is 8 tracks'
    // own leaving out of a clip with nothing under it, which it does at every load; not this pack's to put back).
    // Whatever the tempo says (speedlock 6, vl_never_began): the tempo tells only a lock that moved no map and no clip.
    if (vl_never_began(want, is_old, is_new, x_old, x_new, c_old, c_new, missing, vl_tenths_at(R32(A_TEMPO), 4096u) == p.old_tenths)) { lock_give(); g_rec_result = 3; return 1; }
    if (missing) { c_old = 0; c_new = 0; }                                // a clip to put back: the clips are mended below
    // (a journal for a lock whose files are all still the old ones: the switch never began, a cut before it or a
    // cancel whose removal of the journal the cut beat; a journal finishes a switch, it never starts one: above)
    int mended = 0;
    const u16* to = want ? g_new_map : g_old_map;
    const int fix_te = want ? !is_new : !is_old, fix_x = p.ext && (x_lost || (want ? !x_new : !x_old));
    if (fix_te || fix_x) {
        // the target's blocks must be free now (nothing names them since the start) and, for the lock's, the audio ours
        for (int i = 0; i < MAP_WORDS && fix_te; ++i) if (to[i] != VL_NONE && map[i] != to[i] && R8(A_REFS + to[i]) != 0) { lock_give(); g_rec_result = -1; return 1; }
        for (int tr = 0; tr < 4 && fix_x; ++tr) for (int c = 0; c < VL_CHUNKS; ++c) {
            const u16 v = to[MAP_WORDS + tr * VL_CHUNKS + c];
            if (v != VL_NONE && xm[tr][c] != v && R8(A_REFS + v) != 0) { lock_give(); g_rec_result = -1; return 1; }
        }
        if (want) {
            u8* buf = mem() + M_OUT;
            for (u32 i = 0; i < p.jobs; i += (p.jobs > 16u ? p.jobs / 16u : 1u)) {
                if (TE_PART_READ(TE_TAPE_HANDLE(), (jobs()[i] & 0xffffu) << 17, CHUNK_BYTES, buf) < 0 || chunk_sum((const u32*)buf) != sums()[i]) { lock_give(); g_rec_result = -1; return 1; }
            }
        }
        if (fix_te) for (int tr = 0; tr < 4; ++tr) for (int c = 0; c < VL_CHUNKS; ++c) {
            const int i = tr * VL_CHUNKS + c;
            if (map[i] != to[i]) TE_MAP_SET(tr, c, to[i]);
        }
        if (fix_x) for (int tr = 0; tr < 4; ++tr) for (int c = 0; c < VL_CHUNKS; ++c) {
            const u16 v = to[MAP_WORDS + tr * VL_CHUNKS + c];
            if (xm[tr][c] != v && op1f_ext_put(tr, c, v) != 0) ++g_ext_put_fails;
        }
        TE_MAP_DIRTY(); TE_MAP_FLUSH(); ++mended;
    }
    if (want ? !c_new : !c_old) {                                         // the clips are the other ones, or one is missing
        u8* tl = live_clips(cur);
        const i32* recs = (const i32*)(mem() + M_CLIPREC);
        for (int k = 0; k < p.nclips; ++k) {
            const i32 st = want ? g_clips[k].nstart : g_clips[k].start, sp = want ? g_clips[k].nstop : g_clips[k].stop;
            if (!has_clip(tl, g_clips[k].id)) {                             // taken out by 8 tracks' loader: put back whole
                i32 rec[CLIPREC_WORDS];
                for (u32 w = 0; w < CLIPREC_WORDS; ++w) rec[w] = recs[(u32)k * CLIPREC_WORDS + w];
                rec[5] = st; rec[6] = sp;
                TE_CLIP_SET(TE_CLIPS(), g_clips[k].id, rec, 0);
                ++g_rec_restored;
                continue;
            }
            *(i32*)(tl + g_clips[k].id * CLIP_SIZE + 0x14) = st;
            *(i32*)(tl + g_clips[k].id * CLIP_SIZE + 0x18) = sp;
        }
        TE_RELINK(TE_CLIPS()); ++mended;
    }
    lock_give();
    if (mended) TE_INVALIDATE(0, VL_TAPE_END);
    const u32 tempo_tenths = vl_tenths_at(R32(A_TEMPO), 4096u);
    if (tempo_tenths != (want ? p.new_tenths : p.old_tenths) || mended) { LockRec L; lock_from_plan(L, 0); settings(L, want); ++mended; }
    g_rec_items = mended;
    g_rec_result = mended ? 2 : 1;
    return 1;
}

// ---------------------------------------------------------------- the frame: the popup, the journal, the log
enum { UI_NONE, UI_CONFIRM, UI_WORK, UI_MESSAGE };
enum : u32 { HOLD_MS = 700u, CONFIRM_MS = 6000u, MESSAGE_MS = 1800u, KEY_GREY_PRESS = 63u, KEY_GREY_CLICK = 56u,
             KEY_UNDO = 36u, KNOB_GREY = 2u, MODE_TAPE = 2u, SCREEN_TAPE = 27u };

static volatile u32 g_hold_at, g_hold_on;            // the input's: when the grey press came, 1 while it may be a hold
static volatile u32 g_confirm, g_dismiss;            // the input's: a confirm click, any other key (counts)
static volatile u32 g_swallow_until;                 // ms: the click TE makes of the hold's release is ours
static volatile u32 g_ui;                            // the frame's: what the page shows
static volatile u32 g_grey_down_in_ui;
static void* g_doc;
static u32 g_ui_since, g_confirm_seen, g_dismiss_seen, g_last_log_pct;
static i32 g_logged_state = -1;
static int g_journal_on_disk, g_journal_pending, g_watch_target, g_journal_checks;
static u32 g_watch_ms, g_start_frames, g_journal_looked, g_rec_again_at;

static const char* why(int code) {
    static const char* const w[R_COUNT] = {"", "stop the tape", "disk mode on", "no tape", "tape is busy", "speed is +0",
        "sync is on", "over 220 bpm", "under 40 bpm", "tape too long", "tape is full", "5-8 in use", "clip too short",
        "no memory", "not now", "tape changed", "write failed", "not saved", "sound on 5-8"};
    return code > 0 && code < R_COUNT ? w[code] : "not now";
}

static int put_num(char* o, i32 v) {                 // a whole number, by subtraction: no division
    static const u32 tens[10] = {1000000000u, 100000000u, 10000000u, 1000000u, 100000u, 10000u, 1000u, 100u, 10u, 1u};
    int k = 0; u32 u = v < 0 ? (u32)-v : (u32)v, started = 0;
    if (v < 0) o[k++] = '-';
    for (int i = 0; i < 10; ++i) {
        char d = '0'; while (u >= tens[i]) { u -= tens[i]; ++d; }
        if (d != '0' || started || i == 9) { o[k++] = d; started = 1; }
    }
    o[k] = 0; return k;
}
static int put_str(char* o, const char* s) { int k = 0; while (s[k]) { o[k] = s[k]; ++k; } o[k] = 0; return k; }
static int put_tenths(char* o, u32 t) { const u32 w = vl_div(t, 10u); int k = put_num(o, (i32)w); o[k++] = '.'; o[k++] = (char)('0' + (t - w * 10u)); o[k] = 0; return k; }

// The work's progress as TE shows a long tape operation's (speedlock 6): the red line of the tape list's erase, moved
// into row 2 by the picture's instructions (sl_bar, x 187.5 .. 357.6), scaled here from its left end; -1 hides it.
static void* g_bar;
static void bar(i32 q1024) {
    if (!g_bar) return;
    op1f_show(g_bar, q1024 >= 0);
    if (q1024 < 0) return;
    const i32 a = q1024 > 1024 ? 1024 : q1024;
    const int m[9] = {a, 0, 0, 0, 1024, 0, (375 * (1024 - a)) >> 1, 0, 1024};   // x' = a x + 187.5 (1 - a), in 1024ths
    op1f_move(g_bar, m);
}
static void show(const char* r1, const char* r2) {
    if (!g_doc) return;
    op1f_text_set(g_doc, "sl_r1", r1, 0, OP1F_CENTRE);
    op1f_text_set(g_doc, "sl_r2", r2, 0, OP1F_CENTRE);
}
// the work's two rows: the word, and TE's progress line (the percentage in TE's letters only without the line)
static void progress(u32 done, u32 total) {
    const u32 q = total ? vl_div(done * 1024u, total) : 0u;
    if (g_bar) { show("locking", ""); bar((i32)q); return; }
    char t[8]; int k = put_num(t, (i32)vl_div(q * 100u + 512u, 1024u)); t[k++] = '%'; t[k] = 0;
    show("locking", t);
}
static void page_open(u32 ms) {
    if (!g_doc) { g_doc = op1f_picture(&op1f_card_speedlock, "speedlock-page.svg"); if (g_doc) g_bar = op1f_node(g_doc, "sl_bar"); }
    bar(-1);
    if (g_doc) op1f_page_show(&op1f_card_speedlock, g_doc, 0);
    g_ui_since = ms;
}
static void message(const char* r1, const char* r2, u32 ms) { bar(-1); show(r1, r2); g_ui = UI_MESSAGE; g_ui_since = ms; }

// The step and the new tempo as the confirm shows them, from what TE shows now (the frame's own quick sums).
static void confirm_texts() {
    const i32 step = R16(A_SPEED) >> 10;
    char a[32], b[32]; int k = put_str(a, "lock speed "); if (step > 0) a[k++] = '+'; put_num(a + k, step);
    const u32 q = R32(A_SPEEDS + 4u * (u32)(step + 24));
    const u32 tenths = vl_tenths_at(R32(A_TEMPO), vl_played_4096((i32)q));
    k = put_str(b, "to "); k += put_tenths(b + k, tenths); put_str(b + k, " bpm?");
    show(a, b);
}

// At the hold, what the plan is sure to refuse (the plan checks it all again, under TE's tape lock): the new tempo's
// range, the tape's length after the lock, tracks 5-8 in use.
static int early_refusal() {
    const i32 step = R16(A_SPEED) >> 10;
    if (step < -24 || step > 12) return R_UNKNOWN;
    const u32 old_bits = R32(A_TEMPO);
    const u32 tenths = vl_tenths_at(old_bits, vl_played_4096((i32)R32(A_SPEEDS + 4u * (u32)(step + 24))));
    if (tenths > 2200u) return R_BPM_HIGH;
    if (tenths < 400u) return R_BPM_LOW;
    const i32 cur = RI(A_SNAP);
    if ((u32)cur > 7u) return R_UNKNOWN;
    if (!ext_api() && clips_5_8(cur)) return R_EXT;
    if (mem()) ext_count(cur, (u32*)(mem() + M_BITS_F), 0);              // counted for the log; read in the render
    const u8* t = (const u8*)R32(A_CLIP_PTR);
    if (!t) return R_UNKNOWN;
    const u32 set = (R32(A_SYNC) != 0 && RI(A_TAPE_VERSION) > 0) ? vl_te_round(vl_tenths(tenths)) : vl_tenths(tenths);
    for (int r = 0; r < CLIP_MAX; ++r) {
        if (!has_clip(t, r)) continue;
        if (clip_word(t, r, 0) >= 4 && !ext_api()) return R_EXT;
        const i32 e = vl_scale(clip_word(t, r, 0x18), old_bits, set);
        if (e < 0 || e > VL_TAPE_END) return R_TOO_LONG;
    }
    return R_OK;
}

static void log_plan() {
    const Plan& p = g_plan;
    const VlFloat sb = vl_float(p.new_set_bits);
    op1f_log(3, "op1f/speedlock.cpp", 1, "speedlock: plan: tape %d, speed %+d (word %d, Q27 %u, played %u/4096), tempo %u -> %u tenths "
             "(set float %08x, rounded %u), step %d + %u/2^32, delay %d + %u/2^32, %d clip(s), last end %d -> %d, loop %d..%d -> %d..%d, "
             "%u chunk(s) to render of %u free, undo record %d of %d; tracks 5-8 %s, %u of the chunks theirs; %u chunk(s) outside every map to read first", p.tape + 1, p.step, p.step_word, p.speed_q27, p.played_4096,
             p.old_tenths, p.new_tenths, p.new_set_bits, p.round, p.s.i, p.s.f, p.delay.i, p.delay.f, p.nclips, p.last_end, p.new_end,
             p.loop_in, p.loop_out, p.new_in, p.new_out, p.jobs, p.free_before, p.cur, p.count,
             p.ext ? "locked too (8 tracks' API)" : "left (no API: refused if a clip is there)", p.ext_jobs, p.nextra);
    (void)sb;
}

// A file's text read whole with TE's own file functions (the tape's document): bytes, or -1.
static int read_text(const char* path, char* buf, int room) {
    const int size = TE_FILE_SIZE(path);
    if (size < 0 || size >= room) return -1;
    const int fd = TE_FILE_OPEN(path, (const char*)A_MODE_RB);
    if (fd < 0) return -1;
    const int got = TE_FILE_READ(buf, 1, size, fd);
    TE_FILE_CLOSE(fd);
    if (got != size) return -1;
    buf[got] = 0;
    return got;
}
static int has_text(const char* s, const char* w) {
    for (; *s; ++s) { int k = 0; while (w[k] && s[k] == w[k]) ++k; if (!w[k]) return 1; }
    return 0;
}
// The journal's tape's document read into M_DOC: its bytes, or -1.
static int doc_read() {
    char path[24]; int k = put_str(path, "user/tape0"); path[k++] = (char)('1' + g_plan.tape);
    put_str(path + k, ".json");
    return read_text(path, (char*)(mem() + M_DOC), (int)DOC_ROOM - 1);
}
static u32 doc_sum(int bytes) {
    const u8* b = mem() + M_DOC; u32 s = 0x5317u;
    for (int i = 0; i < bytes; ++i) s = ((s << 5) | (s >> 27)) ^ b[i];
    return s ^ (u32)bytes;
}
static u32 g_doc_before, g_moved_ms;        // the document as it was when the journal was written, and whether it was read
static int g_doc_before_ok, g_doc_wait;
static void doc_before() { const int n = doc_read(); g_doc_before_ok = n >= 0; g_doc_before = n >= 0 ? doc_sum(n) : 0u; }
// The tape moved on since the journal (another edit, a new tempo by hand, another tape): the journal has nothing left
// to finish once TE has written the tape's document again since it (that write holds the clips as they are now, the
// lock's among them). Until then a cut would leave the new maps beside the document of before the lock (and 8 tracks
// would take out a clip of tracks 5-8 over nothing): the journal stays (speedlock 6; speedlock 5 removed it at once).
static int moved_on() {
    g_doc_wait = 1;
    if (!g_doc_before_ok) return -1;                                      // nothing to compare with: as speedlock 5
    if (TE_TAPE_INDEX() == g_plan.tape && R8(A_MAP_DIRTY)) return 0;
    const int n = doc_read();
    return n >= 0 && doc_sum(n) != g_doc_before ? -1 : 0;
}
// The tape's files hold the target: the map saved since it changed, the live map the target's, the document's tempo.
static int files_hold(int target) {
    g_doc_wait = 0;
    // the tape moved on since (another edit, a new tempo, another tape): nothing for a journal to finish any more
    if (TE_TAPE_INDEX() != g_plan.tape) return moved_on();
    if (vl_tenths_at(R32(A_TEMPO), 4096u) != (target ? g_plan.new_tenths : g_plan.old_tenths)) return moved_on();
    const i32 cur = RI(A_SNAP);
    const u16* map = live_map(cur); const u16* want = target ? g_new_map : g_old_map;
    for (int i = 0; i < MAP_WORDS; ++i) if (map[i] != want[i]) return moved_on();
    if (g_plan.ext) {                                                     // 8 tracks saves its file with TE's, under one dirty byte
        if (!ext_api()) return -1;
        for (int tr = 0; tr < 4; ++tr) {
            const u16* e = op1f_ext_map(cur, tr);
            if (!e) return -1;
            for (int c = 0; c < VL_CHUNKS; ++c) if (e[c] != want[MAP_WORDS + tr * VL_CHUNKS + c]) return moved_on();
        }
    }
    if (R8(A_MAP_DIRTY)) return 0;
    char* doc = (char*)(mem() + M_DOC);
    if (doc_read() < 0) return 0;
    char key[40]; int k = put_str(key, "\"tempobpmdecimal\":"); k += put_num(key + k, (i32)(target ? g_plan.new_tenths : g_plan.old_tenths));
    if (!has_text(doc, key)) return 0;
    key[k++] = '0'; key[k] = 0;                                           // 1427 must not be the start of 14270
    return has_text(doc, key) ? 0 : 1;
}
static int map_holds(int target) {                                       // the live maps the target's, and saved
    if (TE_TAPE_INDEX() != g_plan.tape || R8(A_MAP_DIRTY)) return 0;
    const u16* map = live_map(RI(A_SNAP)); const u16* want = target ? g_new_map : g_old_map;
    for (int i = 0; i < MAP_WORDS; ++i) if (map[i] != want[i]) return 0;
    return 1;
}
static int journal_write(int target, u32 ms) {
    if (g_disk) return OP1F_NOT_NOW;
    const u32 bytes = journal_make(target);
    doc_before();                                                         // the document before TE writes the change
    const int got = op1f_write(&op1f_card_speedlock, 0, "journal.bin", mem() + M_JRN, bytes);
    if (got == (int)bytes) { g_journal_on_disk = 1; g_watch_target = target; g_watch_ms = ms; g_journal_checks = 0; g_moved_ms = 0; }
    op1f_log(got == (int)bytes ? 3 : 2, "op1f/speedlock.cpp", 2, "speedlock: journal (%s) for tape %d, %u bytes: %d",
             target ? "the lock" : "as before it", g_plan.tape + 1, bytes, got);
    return got;
}

static i32 g_tags_made;
static u32 g_follow_said, g_note_extra, g_work_since, g_jr_bytes, g_map_held_ms;

extern "C" void speedlock_frame(const Op1fFrame* now) OP1F_NAMED("speedlock_frame");
extern "C" void speedlock_frame(const Op1fFrame* now) {
    const u32 ms = now->ms;
    g_disk = now->bytes >= 36u ? (i32)now->disk : 0;
    g_popup = (i32)now->popup;
    ++g_start_frames;
    if (g_rec_again_at && g_start_frames >= g_rec_again_at && g_req == RQ_NONE) { g_rec_again_at = 0; g_req = RQ_RECOVER; }
    // a start: a journal left by a lock the tape's files did not wholly take
    if (!g_journal_looked && g_start_frames >= 2u && mem()) {             // once, as soon as the working memory is there
        g_journal_looked = 1;
        u32* w = (u32*)(mem() + M_JRN);
        const int got = op1f_read(&op1f_card_speedlock, 0, "journal.bin", w, JRN_ROOM);
        if (got > 0) {
            g_jr_bytes = (u32)got;
            if (journal_take(w, (u32)got)) {
                op1f_log(3, "op1f/speedlock.cpp", 3, "speedlock: a journal for tape %d (%s): looking at the tape", g_plan.tape + 1, g_rec_target ? "the lock" : "as before it");
                g_req = RQ_RECOVER;
            } else {
                op1f_log(2, "op1f/speedlock.cpp", 4, "speedlock: journal.bin is not one this pack wrote whole (%d bytes): kept aside as journal.old", got);
                op1f_write(&op1f_card_speedlock, 0, "journal.old", w, (u32)got);
                op1f_remove(&op1f_card_speedlock, 0, "journal.bin");
            }
        }
    }
    if (g_rec_result) {
        const i32 r = g_rec_result; g_rec_result = 0;
        if (r == -2) g_rec_again_at = g_start_frames + 256u;                // another tape, or playing: later
        else {
            op1f_log(r < 0 ? 2 : 3, "op1f/speedlock.cpp", 5, "speedlock: the journal's tape %d %s (%d item(s), %u clip(s) of tracks 5-8 put back)", g_plan.tape + 1,
                     r == 2 ? "was finished from the journal" : r == 1 ? "already held it whole" :
                     r == 3 ? "never began the switch: the tape as it was" :
                     r == -3 ? "names tracks 5-8 and 8 tracks' API is not there: left as it is" : "has changed since: left as it is", g_rec_items, g_rec_restored);
            if (r == 2) { doc_before(); g_journal_on_disk = 1; g_watch_target = g_rec_target; g_watch_ms = ms; g_moved_ms = 0; ++g_recovered; }
            else {
                if (r < 0 && g_jr_bytes) op1f_write(&op1f_card_speedlock, 0, "journal.old", mem() + M_JRN, g_jr_bytes);   // kept aside
                op1f_remove(&op1f_card_speedlock, 0, "journal.bin");
            }
        }
    }
    // the hold: the grey encoder down, not turned, on TE's tape screen
    if (g_ui == UI_NONE && g_hold_on && ms - g_hold_at >= HOLD_MS) {
        g_hold_on = 0;
        if (now->mode == MODE_TAPE && !now->shift && g_state != ST_RENDER && g_state != ST_RENDERED && mem()) {
            g_swallow_until = ms + 100000u;               // the release's click, whenever it comes (see the input)
            int q = quick_conditions();
            if (!q && ((g_journal_on_disk && ms - g_watch_ms < 20000u) || g_req != RQ_NONE)) q = R_BUSY;   // the last lock's files not yet seen whole
            if (!q && (!g_journal_looked || g_rec_again_at)) q = R_BUSY;   // a start's journal not yet resolved (Fable's review)
            if (!q && TE_FILE_SIZE("user/pf/stretch/journal.bin") >= 0) {  // stretch's write not yet resolved: one writer at a time
                q = R_BUSY;
                op1f_log(3, "op1f/speedlock.cpp", 17, "speedlock: the hold: stretch's journal is on the disk: busy");
            }
            if (!q) q = early_refusal();                                    // what the plan would refuse, said at once
            page_open(ms);
            g_confirm_seen = g_confirm; g_dismiss_seen = g_dismiss;
            if (q) message("can't lock", why(q), ms);
            else { confirm_texts(); g_ui = UI_CONFIRM; }
            op1f_log(3, "op1f/speedlock.cpp", 6, "speedlock: the hold: %s; %u chunk(s) of the live record outside TE's four maps", q ? why(q) : "asked to confirm", g_ext_extra);
        }
    }
    if (g_ui == UI_CONFIRM) {
        if (g_dismiss != g_dismiss_seen || ms - g_ui_since > CONFIRM_MS || now->mode != MODE_TAPE) {
            g_ui = UI_NONE; op1f_page_close(&op1f_card_speedlock);
            op1f_log(3, "op1f/speedlock.cpp", 7, "speedlock: not confirmed");
        } else if (g_confirm != g_confirm_seen) {
            g_confirm_seen = g_confirm; g_dismiss_seen = g_dismiss;
            g_cancel = 0; g_journal_pending = 0; g_state = ST_IDLE; g_req = RQ_PLAN;
            g_ui = UI_WORK; g_ui_since = ms; g_work_since = ms; g_last_log_pct = 1000; progress(0u, 1u);
        }
    }
    if (g_ui == UI_WORK || g_ui == UI_CONFIRM) {                         // our page lost under another: shown again
        if (now->bytes >= 32u && now->page != &op1f_card_speedlock && ms - g_ui_since > 1000u && g_doc) {
            op1f_page_show(&op1f_card_speedlock, g_doc, 0); g_ui_since = ms - 500u;
        }
    }
    if (g_ui == UI_WORK) {
        if (g_dismiss != g_dismiss_seen && (g_state == ST_RENDER || g_state == ST_RENDERED || g_req == RQ_PLAN)) { g_dismiss_seen = g_dismiss; g_cancel = 1; }
        // no work and no request two seconds after the confirm: the request was lost; say so rather than hold the keys
        if (g_state == ST_IDLE && g_req == RQ_NONE && ms - g_work_since > 2000u) {
            message("can't lock", why(R_UNKNOWN), ms);
            op1f_log(2, "op1f/speedlock.cpp", 16, "speedlock: the request to plan was lost: nothing done");
        }
        if (g_state != g_logged_state) {
            if (g_state == ST_RENDER) log_plan();
            g_logged_state = g_state;
        }
        if (g_state == ST_RENDER) {
            const u32 pct = g_total ? vl_div(g_done * 100u, g_total) : 0u;
            progress(g_done, g_total);
            if (vl_div(pct, 10u) != vl_div(g_last_log_pct, 10u)) { g_last_log_pct = pct; op1f_log(3, "op1f/speedlock.cpp", 8, "speedlock: %u of %u chunk(s) written", g_done, g_total); }
        } else if (g_state == ST_RENDERED && !g_journal_pending && !g_cancel && !g_popup) {   // once a lock: the switch is asked once
            progress(1u, 1u);
            const int got = journal_write(1, ms);
            if (got == OP1F_NOT_NOW) { /* disk mode: wait */ }
            else if (got < 0) { g_cancel = 2; g_journal_pending = 1; }  // no journal, no switch
            else { g_tag = (i32)(TAG_BASE | (u32)((++g_tags_made) & 0xffu)); g_journal_pending = 1; g_req = RQ_SWITCH; }
        } else if (g_state == ST_DONE) {
            char b[24]; int k = put_tenths(b, g_plan.new_tenths); put_str(b + k, " bpm");
            message("locked", b, ms);
            g_note_extra = g_plan.nextra;                                   // said after "locked": what was left as it was
            op1f_log(3, "op1f/speedlock.cpp", 9, "speedlock: locked: undo record %d, tempo %08x (planned %08x), speed %d, loop %d..%d, %u frames at an edge; tracks 5-8 %s (%u chunk(s)); %u silent chunk(s) outside every map left as they were",
                     g_switch_cur, R32(A_TEMPO), g_plan.new_set_bits, (i32)R16(A_SPEED), RI(A_LOOP_IN), RI(A_LOOP_OUT), g_edges,
                     g_plan.ext ? "locked too" : "not touched", g_plan.ext_jobs, g_plan.nextra);
            if (g_ext_put_fails)
                op1f_log(1, "op1f/speedlock.cpp", 15, "speedlock: 8 tracks did not take %u entr(ies) of tracks 5-8 at the switch: TE's undo (tape + <<) takes the whole lock back", g_ext_put_fails);
            g_state = ST_IDLE; g_logged_state = -1;
        } else if (g_state == ST_REFUSED || g_state == ST_CANCELLED || g_state == ST_FAILED) {
            const i32 c = g_code;
            if (g_state == ST_CANCELLED && g_cancel == 2) message("can't lock", why(R_JOURNAL), ms);
            else if (g_state == ST_CANCELLED) message("cancelled", "tape as it was", ms); else message("can't lock", why(c), ms);
            op1f_log(2, "op1f/speedlock.cpp", 10, "speedlock: %s (%d: %s) after %u of %u chunk(s); the reserved chunks given back",
                     g_state == ST_CANCELLED ? "cancelled" : g_state == ST_FAILED ? "failed" : "refused",
                     g_state == ST_CANCELLED ? -(i32)g_cancel : c,
                     g_state == ST_CANCELLED ? (g_cancel == 2 ? "the journal not written" : g_popup ? "the power popup" : "a key") : why(c), g_done, g_total);
            if (c == R_EXT_SOUND)
                op1f_log(2, "op1f/speedlock.cpp", 14, "speedlock: tracks 5-8: %u chunk(s) with no clip over them; chunk %u holds sound (8 tracks plays it where its map puts it): not left behind a lock",
                         g_plan.nextra, g_extra_loud);
            if (g_journal_on_disk && g_watch_target == 1 && g_state != ST_DONE) { op1f_remove(&op1f_card_speedlock, 0, "journal.bin"); g_journal_on_disk = 0; }
            g_state = ST_IDLE; g_logged_state = -1;
        }
    }
    if (g_ui == UI_MESSAGE && (ms - g_ui_since > MESSAGE_MS || g_dismiss != g_dismiss_seen)) {
        if (g_note_extra && g_dismiss == g_dismiss_seen) {               // after "locked": the leftovers of 5-8, briefly
            char b[24]; const u32 n = g_note_extra; g_note_extra = 0;
            int k = put_num(b, (i32)n); put_str(b + k, n == 1u ? " chunk left" : n < 10u ? " chunks left" : " left");
            message("5-8 unused:", b, ms);
        } else { g_note_extra = 0; g_ui = UI_NONE; op1f_page_close(&op1f_card_speedlock); }
    }
    if (g_ui != UI_NONE && g_ui != UI_WORK && now->mode != MODE_TAPE) { g_ui = UI_NONE; op1f_page_close(&op1f_card_speedlock); }
    // TE's undo and redo, followed on the main loop (follow_look): said here, and the journal follows the newest lock
    if (g_follow_seq != g_follow_said) {
        g_follow_said = g_follow_seq;
        const u32 info = g_follow_info; const i32 slot = (i32)(info >> 1), to = (i32)(info & 1u);
        op1f_log(3, "op1f/speedlock.cpp", 11, "speedlock: TE's undo or redo crossed a lock (slot %d): its tempo, speed and loop %s; tempo now %08x, speed %d, loop %d..%d",
                 slot, to ? "of the lock" : "as before it", R32(A_TEMPO), (i32)R16(A_SPEED), RI(A_LOOP_IN), RI(A_LOOP_OUT));
        if (slot == g_plan_slot) journal_write(to, ms);
    }
    {
        if (g_journal_on_disk && ms - g_watch_ms > 1500u && !g_disk && ((++g_journal_checks) & 31u) == 0u) {
            int h = files_hold(g_watch_target);
            if (h == 0 && g_doc_wait) { if (!g_moved_ms) g_moved_ms = ms; else if (ms - g_moved_ms > 20000u) h = -1; }   // TE writes it well before
            else if (h == 0 && map_holds(g_watch_target)) { if (!g_map_held_ms) g_map_held_ms = ms; else if (ms - g_map_held_ms > 20000u) h = 2; }
            else if (h == 0) g_map_held_ms = 0;
            if (h != 0) {
                g_map_held_ms = 0; g_moved_ms = 0;
                op1f_remove(&op1f_card_speedlock, 0, "journal.bin"); g_journal_on_disk = 0;
                op1f_log(3, "op1f/speedlock.cpp", 12, "speedlock: tape %d's files hold %s: journal removed%s", g_plan.tape + 1,
                         g_watch_target ? "the lock" : "the tape as before it", h < 0 ? (g_doc_before_ok ? " (the tape has changed since, and TE has written its document again)" : " (the tape has changed since)") : h == 2 ? " (the map 20 s saved; the document not seen with the tempo)" : "");
            }
        }
    }
    if ((now->frame & 4095u) == 0u && g_passes)
        op1f_log(3, "op1f/speedlock.cpp", 13, "speedlock: version 6 runs: %u main-loop passes, %u lock miss(es), %u follow(s), %u recovery(ies)",
                 g_passes, g_lock_misses, g_follows, g_recovered);
}

// ---------------------------------------------------------------- keys: the hold, the confirm, everything while up
extern "C" int speedlock_input(const Op1fInput* e) OP1F_NAMED("speedlock_input");
extern "C" int speedlock_input(const Op1fInput* e) {
    const u32 ms = op1f_ms();
    if (g_ui == UI_MESSAGE && e->key != KEY_GREY_PRESS && e->key != KEY_GREY_CLICK) {
        // a result shows: a key or a turn closes it and goes on to TE as well (stretch's first build lost an undo
        // pressed right after its message)
        if (e->what == (u32)OP1F_DOWN || e->what == (u32)OP1F_DOWN_SHIFT || e->what == (u32)OP1F_TURN) g_dismiss = g_dismiss + 1;
        return 0;
    }
    if (g_ui != UI_NONE) {                                                // our popup is up: every key and knob is ours
        if (e->what == (u32)OP1F_TURN) { g_dismiss = g_dismiss + 1; return 1; }
        if (e->key == KEY_GREY_PRESS) {
            if (e->what == (u32)OP1F_DOWN) g_grey_down_in_ui = 1;
            if (e->what == (u32)OP1F_UP) {
                if (g_grey_down_in_ui && g_ui == UI_CONFIRM) g_confirm = g_confirm + 1;   // the second click: press and let go
                g_grey_down_in_ui = 0;
                g_swallow_until = ms + 400u;                              // the click TE makes of this release
            }
            return 1;
        }
        if (e->key == KEY_GREY_CLICK) {
            if (e->what == (u32)OP1F_DOWN) {
                if ((i32)(g_swallow_until - ms) > 0) { g_swallow_until = 0; return 1; }   // TE's click of a release: no news
                if (g_ui == UI_CONFIRM) g_confirm = g_confirm + 1;        // a click alone (a click with no press seen)
                else g_dismiss = g_dismiss + 1;
            }
            return 1;
        }
        if (e->what == (u32)OP1F_DOWN || e->what == (u32)OP1F_DOWN_SHIFT) { g_dismiss = g_dismiss + 1; return 1; }
        return 0;                                                         // a release: TE's (QA's S4: no hanging note)
    }
    if (e->what == (u32)OP1F_TURN) { if (e->key == KNOB_GREY) g_hold_on = 0; return 0; }
    if (e->key == KEY_GREY_PRESS && e->mode == MODE_TAPE && e->screen == SCREEN_TAPE && !e->shift) {
        if (e->what == (u32)OP1F_DOWN) { g_hold_at = ms; g_hold_on = 1; g_grey_down_in_ui = 0; return OP1F_SEEN; }
        if (e->what == (u32)OP1F_UP) { g_hold_on = 0; g_grey_down_in_ui = 0; return 0; }
    }
    if (e->key == KEY_GREY_PRESS && e->what == (u32)OP1F_UP) { g_hold_on = 0; g_grey_down_in_ui = 0; }
    return 0;
}
