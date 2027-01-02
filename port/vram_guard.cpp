/*
 * Ascension-R -- the game's VRAM manager kept from wrecking what it holds (scripts/ppu_hooks.json)
 *
 * Issue #9: at the Delphi temple, on one PC and in every session, the game printed "invalid size" and then 482
 * "CopyLocalMemory ... offset error" lines, the textures broke, and a session froze. Its VRAM manager keeps a stack of
 * blocks growing down from the top of its pool (func_0039E3F8), which takes the size it is given: a negative one
 * moves the top up instead of down, and the blocks after it overlap others or run past local memory. A texture's size
 * is [texture + 0x20] - [texture + 0x1C], the end of its data less its start (func_0039B93C). The defragmenter
 * (func_0039F06C) moves a block with the size it has, through MoveLocalMemory (func_003A2ADC) and CopyLocalMemory
 * (func_003A2690), 16 MB at a time: with a negative one, over the blocks after it and then, past local memory, over
 * main memory. The game's own checks print "invalid size" and stop on a trap, which on a PS3 would have ended the game
 * and which the lift leaves out.
 *
 * What gives a block such a size: the streaming pass trims the oldest texture's block (func_0039EA58), cutting the
 * mips above the ones it keeps off the block's front, and it takes a texture loaded with only its smaller mips too, for
 * which the cut is larger than the block (issues #7 and #9, found with #7's save in HRTN). gowa_vram_cut makes such a
 * cut nothing. The others stay for any other way: they say it in the log, with what a texture held, and keep the
 * damage from spreading: such a texture or allocation gets an empty block, and a move past local memory does not
 * happen. A size made negative on purpose (one replay of the temple) printed one line and nothing else.
 *
 * With 0.1.0-alpha.7 the same came the other way in: the texture mover (func_003A0000), which grows a streamed texture
 * into a larger block, took a size of -15 MB from a range that ends before it starts, and the bytes the frame had
 * moved went down by as much, past its budget. Its size is checked now too, and the run compactor's said
 * (docs/notes/2026-11-12-temple-textures.md).
 */
#include "ppu_recomp.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const uint32_t GCM_STATE = 0x00A23500;   /* the game's: +0x8 the size of local memory its checks use */

static int is_there(uint32_t addr, uint32_t bytes)
{
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery(vm_base + addr, &mi, sizeof mi) || mi.State != MEM_COMMIT) return 0;
    return (uint8_t*)mi.BaseAddress + mi.RegionSize >= vm_base + (uint64_t)addr + bytes;
}

/* func_0039B93C at its first branch: r31 the texture, r3 its data's size as the function took it. */
extern "C" void gowa_vram_texture(ppu_context* ctx, uint32_t)
{
    const uint32_t size = (uint32_t)ctx->gpr[3];
    if (size < 0x10000000u) return;   /* within local memory's 256 MB; past it, or negative */
    static volatile LONG said;
    const uint32_t tex = (uint32_t)ctx->gpr[31];
    if (InterlockedIncrement(&said) <= 8) {
        fprintf(stderr, "[vram] texture 0x%08X: its data ends before it starts or is past local memory, size 0x%08X, "
                        "from 0x%08X: given an empty block\n", tex, size, (uint32_t)ctx->lr);
        if (is_there(tex, 0x50)) {
            fprintf(stderr, "[vram]   0x%08X:", tex);
            for (uint32_t k = 0; k < 0x50; k += 4) fprintf(stderr, "%s %08X", k && !(k & 0xF) ? " |" : "", vm_read32(tex + k));
            fprintf(stderr, "\n");
        }
        fflush(stderr);
    }
    ctx->gpr[3] = 0;
}

/* The pool's globals: its top ([0x9B1DC0], an offset: all the room below it), the table of block descriptors (0x9AF51C,
 * its count at 0x9B1DBC; a descriptor's +8 the block's offset, +0xC its size, +0x18 its texture), the moves queued
 * (0x9B2834, which the processor runs and empties at each frame's end), the bytes the manager's pass has moved
 * ([0x9AF4BC], zeroed as each pass starts) and its budget for a frame ([0x83CD2C]). */
static const uint32_t POOL_TOP = 0x009B1DC0, BLOCKS = 0x009AF51C, BLOCK_COUNT = 0x009B1DBC, MOVES = 0x009B2834,
                      MOVED = 0x009AF4BC, BUDGET = 0x0083CD2C;
/* The streamed textures' budget and what they use of it, the pool's size, and what the level asked for its own data
 * (the reserve, below gowa_vram_manager_works). */
static const uint32_t TEX_BUDGET = 0x009B1DE0, TEX_IN_USE = 0x009B1DDC, POOL_SIZE = 0x009B1DC4, LEVEL_OWN = 0x009B1DD4;

static uint32_t s_old_age = 240;   /* the textures' age limit at 0x83CD44 as last set (old_age_frame, below) */
static uint32_t s_play_age = 240;  /* the same without the frames of a menu */

static int pool_there()
{
    static const int there = is_there(MOVED, 0x009B2E40 - MOVED) && is_there(BUDGET, 4);   /* once */
    return there;
}

/* The pool as it stands: its top, the live blocks, and the space between their lowest offset and their highest end
 * that they do not cover (holes, which only the defragmenter's moves give back). */
struct PoolState {
    uint32_t top, blocks, count, lo, hi, largest;
    uint64_t live, holes;
};

static void pool_state(PoolState* s)
{
    memset(s, 0, sizeof *s);
    s->top = vm_read32(POOL_TOP);
    s->count = vm_read32(BLOCK_COUNT);
    uint32_t lo = 0xFFFFFFFFu;
    uintptr_t rb = 0, re = 0;   /* the committed region the last descriptor was in: one query for most of them */
    for (uint32_t i = 0; i < s->count && i < 4096; i++) {
        const uint32_t d = vm_read32(BLOCKS + 4 * i);
        if (!d) continue;
        const uintptr_t p = (uintptr_t)(vm_base + d);
        if (p < rb || p + 0x20 > re) {
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery((const void*)p, &mi, sizeof mi) || mi.State != MEM_COMMIT) continue;
            rb = (uintptr_t)mi.BaseAddress;
            re = rb + mi.RegionSize;
            if (p + 0x20 > re) continue;
        }
        const uint32_t off = vm_read32(d + 8), sz = vm_read32(d + 0xC);
        if (sz >= 0x10000000u) continue;
        s->blocks++;
        s->live += sz;
        if (off < lo) lo = off;
        if (off + sz > s->hi) s->hi = off + sz;
        if (sz > s->largest) s->largest = sz;
    }
    s->lo = s->blocks ? lo : 0;
    const uint64_t span = s->hi > s->lo ? s->hi - s->lo : 0;
    s->holes = span > s->live ? span - s->live : 0;
}

/* The VRAM manager (func_003A0780), once a frame: it moves and compacts blocks only when the RSX has released label
 * 0x4E with the frame counter at 0x9B227C, and otherwise leaves the frame alone (docs/notes/2026-11-12-temple-textures.md).
 * Issue #39: with Unlock FPS the pool ran short as a cinematic loaded, with 32-38 MB of holes and no move queued, as if
 * it had left most frames alone. Counted: its calls (gowa_vram_manager, on entry) and the ones that went on to its pass
 * (gowa_vram_manager_works, at 0x003A0888), in windows of 600 calls. On this PC it made its pass in half of them at 60
 * frames a second and in half to all of them unlocked, and at the reporter's next two shortages in 574 and 599 of 600:
 * the guess does not hold. A shortage's line says the last window's; a window with the pass in fewer than a quarter is
 * said, once a minute at most; GOWA_VRAM_MANAGER_LOG=1 says every window. On the game's main thread alone. */
static int s_mgr_calls, s_mgr_works;            /* this window's */
static int s_mgr_last_calls, s_mgr_last_works;  /* the last whole window's */
static int s_mgr_passed;                        /* the last call went on to its pass */

/* Issue #39, test build 2's reports: the pool ran short as a level loaded, once full (191.9 MB live, 0.3 MB of holes)
 * and once with 32.8 MB of holes. Each load is followed now. The archives a level opens (under WAD/, said by the file
 * system from whichever thread opens them) open a window on the game's main thread, which closes 4 s after the last
 * of them (60 s at most) and says the pool before the load, at its lowest (the least room an allocation found, the
 * blocks counted again each 256 KB lower) and after it, with the frames the manager made its pass in and the bytes
 * those passes moved. So a load that went through shows how close it came, and one at an unlocked frame rate can be
 * set beside one at 60. */
static SRWLOCK s_files_lock = SRWLOCK_INIT;
static struct { char last[40], first[40], level[40]; int n; } s_files;   /* since the main thread took them */
static volatile LONG s_files_n;

extern "C" void vram_guard_file_opened(const char* path, int opened)
{
    (void)opened;
    if (!path || !strstr(path, "/WAD/")) return;
    const char* b = strrchr(path, '/');
    b = b ? b + 1 : path;
    size_t n = strlen(b);
    if (n > 6 && !_stricmp(b + n - 6, ".PATCH")) n -= 6;   /* the probe for a mod's patch, which comes first */
    if (n <= 4 || n - 4 >= sizeof s_files.last || _strnicmp(b + n - 4, ".WAD", 4)) return;
    char name[40];
    memcpy(name, b, n - 4);
    name[n - 4] = 0;
    AcquireSRWLockExclusive(&s_files_lock);
    if (strcmp(name, s_files.last)) {   /* the probe and the archive itself: one file */
        snprintf(s_files.last, sizeof s_files.last, "%s", name);
        if (!s_files.n) snprintf(s_files.first, sizeof s_files.first, "%s", name);
        if (!s_files.level[0] && _strnicmp(name, "R_", 2))   /* R_: a resource's archive, not a level's */
            snprintf(s_files.level, sizeof s_files.level, "%s", name);
        InterlockedExchange(&s_files_n, ++s_files.n);
    }
    ReleaseSRWLockExclusive(&s_files_lock);
}

static int files_take(char* first, char* level)
{
    if (!InterlockedCompareExchange(&s_files_n, 0, 0)) return 0;
    AcquireSRWLockExclusive(&s_files_lock);
    const int n = s_files.n;
    snprintf(first, 40, "%s", s_files.first);
    snprintf(level, 40, "%s", s_files.level);
    s_files.n = 0;
    s_files.first[0] = s_files.level[0] = 0;
    InterlockedExchange(&s_files_n, 0);
    ReleaseSRWLockExclusive(&s_files_lock);
    return n;
}

/* Counted all session on the game's main thread: its frames (the manager's calls), the manager's passes and the bytes
 * they moved, the pool's allocations, the streaming pass's trims (func_0039EA58: a texture that counts as old, its
 * stamp [0x83CD44] = 240 frames behind the frame counter at 0x9B9988, loses its top mips off its block's front and
 * leaves a hole there) and the texture mover's grows (func_003A0000: a streamed texture into a larger block, a new
 * block and a move). A frame count is no time: unlocked at 144 frames a second 240 frames is 1.7 s, where the title
 * waited 4 s at 60. A load's line, and GOWA_VRAM_STATS=<seconds>'s, say what they did. */
struct PoolCounts {
    uint64_t frames, passes, moved, allocs, alloc_bytes, trims, trim_bytes, grows, grow_bytes;
};
static PoolCounts s_tot;

static PoolCounts counts_since(const PoolCounts& a)
{
    PoolCounts d;
    d.frames = s_tot.frames - a.frames;
    d.passes = s_tot.passes - a.passes;
    d.moved = s_tot.moved - a.moved;
    d.allocs = s_tot.allocs - a.allocs;
    d.alloc_bytes = s_tot.alloc_bytes - a.alloc_bytes;
    d.trims = s_tot.trims - a.trims;
    d.trim_bytes = s_tot.trim_bytes - a.trim_bytes;
    d.grows = s_tot.grows - a.grows;
    d.grow_bytes = s_tot.grow_bytes - a.grow_bytes;
    return d;
}

static void counts_say(char* out, size_t n, const PoolCounts& d)
{
    snprintf(out, n, "the manager's pass in %llu frames, %.1f MB moved; %llu allocations (%.1f MB), %llu trims "
                     "(%.1f MB), %llu grows (%.1f MB)", (unsigned long long)d.passes, d.moved / 1048576.0,
             (unsigned long long)d.allocs, d.alloc_bytes / 1048576.0, (unsigned long long)d.trims,
             d.trim_bytes / 1048576.0, (unsigned long long)d.grows, d.grow_bytes / 1048576.0);
}

/* 1 while a load's window is open: main.cpp's frame clock holds Unlock FPS to 60 frames a second meanwhile (the
 * Unlock FPS section below says why). */
extern "C" { volatile LONG g_gowa_level_loading = 0; }

/* The pool packed when it runs short (issue #123: at CYN450 80 KB of room, 65.6 MB in 90 holes, a texture of 87 KB,
 * and the game stopped). Three things kept those holes from being closed; docs/notes/2026-12-30-pool-holes.md.
 *
 * The first is the loader's. While it works ([0x9DDEA0] not 0) the manager leaves the pool as it is, so that no block
 * moves under what it reads. Before each texture it makes, func_0039D858 reads [0x9B26A4], "the pool has holes": if
 * set, it asks for the packing ([0x9E02E8] = 1), leaves the texture, and comes back to it each frame until the holes are
 * gone. But only the packer (func_0039F3C4) clears or sets that flag as it goes, and the loader keeps it from running:
 * holes made since are not in it, and the loader goes on.
 *
 * At 0x0039DAB8 r3 is the flag as read. With it 0, room short and PACK_HOLES of holes, it is set, as the packer would
 * have: the loader's own way does the rest, and the packer clears it. Blocks it cannot move leave holes: a request is
 * made again only with PACK_HOLES more than the last packing left. A load the game waits for with no frame made never
 * has the packer run: after PACK_WAIT ms the flag is taken back.
 *
 * In state 3 the loader has put together an item that ran over the end of its ring buffer (func_003F7CA4). It does not
 * come back to one left there, its count of bytes to come being 0 by then, and the load never ends: the game's own
 * mistake, whenever the flag is set at such an item. So there the texture is made with the flag read as 0.
 *
 * The flag also says that the room is free to write in. The moves are the RSX's: queued in the pass, sent at the end of
 * its frame, after label 0x4E. The game's packer never clears the flag in a pass that moved a block, so the loader, which
 * writes a texture with the CPU at once, comes a frame after the copies. With several runs in a pass (gowa_vram_pack) the
 * last move and the clearing come in one pass, and the loader wrote textures over blocks still to be copied: the copies
 * took the new texture's data along, and the HUD or a wall was striped from then on (issue #131, 0.7.5). So while a move
 * whose source lies in the room is not known to be done, the loader is told to come back (moves_in_room).
 *
 * GOWA_VRAM_PACK=0 leaves all of it as the game has it. GOWA_VRAM_PACK_ROOM=<MB> is the room under which it is short
 * (32), larger for a test. */
static const uint32_t HAS_HOLES = 0x009B26A4, LOADER = 0x009DDEA0, LOADER_ASKS = 0x009E02E8;
static const uint32_t LOADER_IN_PARTS = 3;
static const uint32_t PACK_HOLES = 8u << 20, PACK_WAIT = 2000;

static struct {
    int waiting;                /* asked, and the packer has not cleared the flag yet */
    ULONGLONG since;            /* when it was asked */
    uint32_t left;              /* the holes the last packing left */
    uint32_t asked, frames;     /* requests, and the frames they took, all session */
    uint32_t small;             /* small holes packed as large ones (gowa_vram_hole) */
    uint32_t in_parts;          /* textures in state 3 with the flag set */
    uint32_t given_up;          /* requests the packer never came to */
    uint32_t more;              /* runs packed past the first of a frame (gowa_vram_pack) */
    int hold;                   /* the loader was sent back for the copies alone: no packing for it */
    ULONGLONG hold_since;       /* since when, 0 = it is not */
    uint32_t held, held_out;    /* times sent back for them; textures made all the same */
    uint32_t not_grown, grown_over;   /* the same of the textures that grow (gowa_vram_pack) */
} s_pack;

/* What was done to the pool, the last EVENTS of it, for the textures F9 finds wrong (gowa_vram_tell). Offsets in the
 * pool. Written by the thread that runs the manager and by the one that runs the RSX's copies, read by the one that
 * draws: an event half written is at worst one bad line. */
static uint32_t s_passes;
enum { EV_ALLOC, EV_MOVE, EV_GROW, EV_TRIM };
struct PoolEvent { uint32_t kind, pass, ms, from, to, size, who; };   /* who: the texture, or an allocation's caller */
static const uint32_t EVENTS = 16384;
static PoolEvent s_events[EVENTS];
static volatile LONG s_event_n;

static void event(uint32_t kind, uint32_t from, uint32_t to, uint32_t size, uint32_t who)
{
    s_events[(uint32_t)(InterlockedIncrement(&s_event_n) - 1) % EVENTS] =
        { kind, s_passes, (uint32_t)GetTickCount64(), from, to, size, who };
}

/* The moves sent to the RSX, by the manager's pass they came after: the lowest source of each pass's, as an offset in the
 * pool. Pass N+1 waits for the label sent just before pass N's moves, pass N+2 for one sent after them: they are done. */
static struct { uint32_t pass, low; } s_sent[4];   /* low is odd, 0 = none: offsets are of 128 bytes */

static void move_sent(uint32_t src)
{
    const uint32_t off = (src + vm_read32(0x00A23500) - vm_read32(0x0083CD30)) | 1u;
    auto& e = s_sent[s_passes & 3];
    if (e.pass != s_passes || !e.low || off < e.low) e.low = off;
    e.pass = s_passes;
}

/* Whether a move that may not be done yet reads from the pool's room, where the next texture goes. */
static int moves_in_room(void)
{
    static const uint32_t MOVE_LIST = 0x009B2838;
    const uint32_t top = vm_read32(POOL_TOP), n = vm_read32(MOVES);
    for (uint32_t i = 0; i < n && i < 128; i++)
        if (vm_read32(MOVE_LIST + 12 * i) < top) return 1;
    for (const auto& e : s_sent)
        if (e.low && s_passes - e.pass < 2 && e.low < top) return 1;
    return 0;
}

static int pack_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("GOWA_VRAM_PACK");
        on = !(e && *e == '0');
    }
    return on;
}

static uint32_t pack_room(void)
{
    static uint32_t room;
    if (!room) {
        const char* e = getenv("GOWA_VRAM_PACK_ROOM");
        const int mb = e ? atoi(e) : 0;
        room = (uint32_t)(mb > 0 && mb <= 256 ? mb : 32) << 20;
    }
    return room;
}

static uint32_t pool_holes(void)
{
    const uint32_t count = vm_read32(BLOCK_COUNT), used = vm_read32(POOL_SIZE) - vm_read32(POOL_TOP);
    uint32_t live = 0;
    for (uint32_t i = 0; i < count && i < 4096; i++) {
        const uint32_t d = vm_read32(BLOCKS + 4 * i);
        if (d) live += (vm_read32(d + 0xC) + 0x7Fu) & ~0x7Fu;
    }
    return used > live ? used - live : 0;
}

extern "C" void gowa_vram_loader(ppu_context* ctx, uint32_t)
{
    const int moving = pack_on() && pool_there() && moves_in_room();
    if (pack_on() && vm_read32(LOADER) == LOADER_IN_PARTS) {
        if ((uint32_t)ctx->gpr[3]) s_pack.in_parts++;
        if (moving) s_pack.held_out++;
        ctx->gpr[3] = 0;
        return;
    }
    if (s_pack.waiting && (uint32_t)ctx->gpr[3] && GetTickCount64() - s_pack.since > PACK_WAIT) {
        vm_write32(HAS_HOLES, 0);
        ctx->gpr[3] = 0;
        s_pack.waiting = 0;
        s_pack.left = pool_holes();
        s_pack.given_up++;
        return;
    }
    if (!moving) {
        s_pack.hold_since = 0;
    } else if (!(uint32_t)ctx->gpr[3]) {
        const ULONGLONG now = GetTickCount64();
        if (!s_pack.hold_since) s_pack.hold_since = now;
        if (now - s_pack.hold_since > PACK_WAIT) {   /* no frames are made: nothing is moving any more */
            s_pack.held_out++;
            return;
        }
        ctx->gpr[3] = 1;
        s_pack.hold = 1;
        s_pack.held++;
        return;
    }
    if (!pack_on() || (uint32_t)ctx->gpr[3] || !pool_there() || vm_read32(POOL_TOP) >= pack_room()) return;
    const uint32_t holes = pool_holes();
    if (holes < PACK_HOLES || holes < s_pack.left + PACK_HOLES) return;
    vm_write32(HAS_HOLES, 1);
    ctx->gpr[3] = 1;
    s_pack.waiting = 1;
    s_pack.since = GetTickCount64();
    s_pack.asked++;
}

/* The packer, func_0039F3C4 at 0x0039F550: r8 the hole it found, r4 the size of the block below it, r9 1 MB. A hole of
 * 1 MB and up has the run of blocks below it moved up into it. A smaller one has those blocks moved down into the
 * pool's room instead, and is passed over if the first does not fit there; past the last one the packer clears the
 * "has holes" flag. So with no room left and every hole under 1 MB it does nothing, and says there are none. While
 * room is short a hole of SMALL_HOLE and up is taken as a large one. Under that the move, which goes in pieces of the
 * hole's size, would take too many. */
static const uint32_t SMALL_HOLE = 64u << 10;

extern "C" void gowa_vram_hole(ppu_context* ctx, uint32_t)
{
    const uint32_t hole = (uint32_t)ctx->gpr[8], block = (uint32_t)ctx->gpr[4], top = vm_read32(POOL_TOP);
    if (!pack_on() || hole >= (uint32_t)ctx->gpr[9] || hole < SMALL_HOLE) return;
    if (top >= pack_room() && top > block) return;
    ctx->gpr[9] = 0;
    s_pack.small++;
}

/* func_003A0780 at 0x003A0A04, past its call of the packer, which moves one run of blocks a frame: while room is short,
 * more runs in the same pass, until it finds no hole, the frame's budget (16 MB) is used, or the moves queued near the
 * end of their table. They go out in the order they were queued, as the game's own of a frame do. The point is also
 * where the pass comes past the packer when the loader keeps it from running: then nothing. */
static const uint32_t PACKER = 0x0039F3C4, MOVES_MOST = 96;
extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);

static void pack_more(ppu_context* ctx)
{
    if (vm_read32(LOADER) && vm_read32(LOADER_ASKS) != 1) return;
    for (int n = 0; n < 32; n++) {
        if (!vm_read32(HAS_HOLES) || vm_read32(POOL_TOP) >= pack_room()) return;
        if (vm_read32(MOVED) >= vm_read32(BUDGET) || vm_read32(MOVES) >= MOVES_MOST) return;
        ctx->gpr[3] = 0;
        ctx->lr = 0x003A0A04;
        ps3_indirect_call_to(ctx, PACKER);
        s_pack.more++;
    }
}

/* After the packing r29 says whether a texture may grow in this pass, with others trimmed for it. func_0039F7C8 takes its
 * block from the pool's room and has the disc's data read straight into it: into what the run just moved up has left,
 * whose copy is yet to be made. The console's RSX made it before the disc came; here the copies wait for the draws before
 * them, 40 ms and more, and the disc is faster. So r29 is made 0, as the game makes it in a pass that finishes a grown
 * texture, while a move still reads from the room. After PACK_WAIT they may, so that packing without end cannot keep the
 * textures small. */
extern "C" void gowa_vram_pack(ppu_context* ctx, uint32_t)
{
    if (!pack_on() || !pool_there()) return;
    pack_more(ctx);
    static ULONGLONG since;
    if (!(uint32_t)ctx->gpr[29]) return;
    if (!moves_in_room()) {
        since = 0;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (!since) since = now;
    if (now - since > PACK_WAIT) {
        s_pack.grown_over++;
        return;
    }
    ctx->gpr[29] = 0;
    s_pack.not_grown++;
}

/* Once a frame, at the manager's call. */
static void pack_frame(void)
{
    if (s_pack.hold) {
        s_pack.hold = 0;
        if (!vm_read32(HAS_HOLES) && vm_read32(LOADER_ASKS) == 1) vm_write32(LOADER_ASKS, 0);
    }
    if (!s_pack.waiting) {
        if (s_pack.left && vm_read32(POOL_TOP) >= 2 * pack_room()) s_pack.left = 0;
        return;
    }
    s_pack.frames++;
    if (vm_read32(HAS_HOLES)) return;
    s_pack.left = pool_holes();
    s_pack.waiting = 0;
}

static struct {
    int on, has_level, files, at_budget, low_frame;
    char name[40];
    ULONGLONG t0, last_file;
    PoolState before, low, after;
    PoolCounts at0;                  /* s_tot as it opened */
    uint32_t asked0, pack0;          /* and s_pack's requests and frames */
    int64_t low_left, walked_left;   /* the least room an allocation left (below 0: one that did not fit) */
    uint32_t moved_max;
} s_load;

static void load_say(void)
{
    const PoolState* st[3] = { &s_load.before, &s_load.low, &s_load.after };
    char part[3][120];
    for (int i = 0; i < 3; i++)
        snprintf(part[i], sizeof part[i], "%s %.1f MB, %.1f MB in %u blocks, %.1f MB of holes",
                 i == 1 ? "room left" : "room", (i == 1 ? (double)s_load.low_left : (double)st[i]->top) / 1048576.0,
                 st[i]->live / 1048576.0, st[i]->blocks, st[i]->holes / 1048576.0);
    char more[32] = "", counts[256], packed[160] = "", held[160] = "";
    if (s_pack.asked != s_load.asked0)
        snprintf(packed, sizeof packed, "; packed for the loader %u times, %u frames, %u given up and %u kept "
                 "from a wait without end so far",
                 s_pack.asked - s_load.asked0, s_pack.frames - s_load.pack0, s_pack.given_up, s_pack.in_parts);
    if (s_pack.held || s_pack.held_out || s_pack.not_grown)
        snprintf(held, sizeof held, "; so far the copies held the loader %u times (%u not) and textures' growth in %u "
                 "frames (%u not)", s_pack.held, s_pack.held_out, s_pack.not_grown, s_pack.grown_over);
    if (s_load.files > 1) snprintf(more, sizeof more, " and %d more", s_load.files - 1);
    const PoolCounts d = counts_since(s_load.at0);
    counts_say(counts, sizeof counts, d);
    fprintf(stderr, "[vram] load of %s.WAD%s, %.1f s, %llu frames: the pool before it %s; at its lowest (frame %d) %s; "
                    "after it %s; %s; at most %.1f MB moved in a frame, %d at its %.0f MB budget; textures old after %u "
                    "frames; textures %.1f MB of their %.1f MB, the level's own %.1f MB%s%s\n", s_load.name, more,
            (GetTickCount64() - s_load.t0) / 1000.0, (unsigned long long)d.frames, part[0], s_load.low_frame, part[1],
            part[2], counts, s_load.moved_max / 1048576.0, s_load.at_budget, vm_read32(BUDGET) / 1048576.0, s_old_age,
            vm_read32(TEX_IN_USE) / 1048576.0, vm_read32(TEX_BUDGET) / 1048576.0, vm_read32(LEVEL_OWN) / 1048576.0, packed, held);
    fflush(stderr);
}

/* GOWA_VRAM_STATS=<seconds>: every so many seconds, what the counts did and the pool as it stands. */
static void stats_frame(ULONGLONG now)
{
    static int every = -1;
    if (every < 0) {
        const char* e = getenv("GOWA_VRAM_STATS");
        every = e ? atoi(e) : 0;
    }
    if (every <= 0) return;
    static ULONGLONG last;
    static PoolCounts at;
    if (!last) {
        last = now;
        at = s_tot;
        return;
    }
    if (now - last < (ULONGLONG)every * 1000u) return;
    const PoolCounts d = counts_since(at);
    PoolState s;
    pool_state(&s);
    char counts[256];
    counts_say(counts, sizeof counts, d);
    const double secs = (now - last) / 1000.0;
    fprintf(stderr, "[vram] %.1f s: %llu frames (%.0f a second); %s; the pool room %.1f MB, %.1f MB in %u blocks, %.1f MB "
                    "of holes; textures old after %u frames; textures %.1f MB of their %.1f MB, the level's own %.1f MB\n",
            secs, (unsigned long long)d.frames, d.frames / secs, counts, s.top / 1048576.0, s.live / 1048576.0, s.blocks,
            s.holes / 1048576.0, s_old_age, vm_read32(TEX_IN_USE) / 1048576.0, vm_read32(TEX_BUDGET) / 1048576.0,
            vm_read32(LEVEL_OWN) / 1048576.0);
    fflush(stderr);
    last = now;
    at = s_tot;
}

/* At the manager's call, once a frame: the frame and its last pass counted, a load's files, and its end. */
static void load_frame(void)
{
    s_tot.frames++;
    if (s_mgr_passed) {
        const uint32_t moved = vm_read32(MOVED), budget = vm_read32(BUDGET);
        s_tot.passes++;
        s_tot.moved += moved;
        if (s_load.on) {
            if (moved > s_load.moved_max) s_load.moved_max = moved;
            if (budget && moved >= budget) s_load.at_budget++;
        }
    }
    stats_frame(GetTickCount64());
    char first[40], level[40];
    const int n = files_take(first, level);
    const ULONGLONG now = GetTickCount64();
    if (n) {
        if (!s_load.on) {
            memset(&s_load, 0, sizeof s_load);
            s_load.on = 1;
            InterlockedExchange(&g_gowa_level_loading, 1);
            s_load.t0 = now;
            pool_state(&s_load.before);
            s_load.low = s_load.before;
            s_load.low_left = s_load.walked_left = (int32_t)s_load.before.top;
            s_load.at0 = s_tot;
            s_load.asked0 = s_pack.asked;
            s_load.pack0 = s_pack.frames;
        }
        if (level[0] && !s_load.has_level) {
            snprintf(s_load.name, sizeof s_load.name, "%s", level);
            s_load.has_level = 1;
        } else if (!s_load.name[0]) {
            snprintf(s_load.name, sizeof s_load.name, "%s", first);
        }
        s_load.files += n;
        s_load.last_file = now;
    }
    if (!s_load.on) return;
    if (now - s_load.last_file >= 4000 || now - s_load.t0 >= 60000) {
        pool_state(&s_load.after);
        load_say();
        s_load.on = 0;
        InterlockedExchange(&g_gowa_level_loading, 0);
    }
}

/* Unlock FPS and the pool (issue #39). The reporter's game stopped as levels loaded, every time with the frame rate cap
 * Unlocked and never with it off (DLSS or FSR, 720p to 4K): the pool ran short, full at HECA100 (191.4 MB live) or
 * with 33 MB of holes not packed yet at the Megaera cinematic, and the game wrote to address 0. What in the load
 * differs at a high frame rate is not known yet: on this PC the bench's route runs its level at ~52 frames a second
 * either way and never reaches those loads, and neither a loaders' budget three or six times as large (theirs is a
 * fifth of a 60 Hz period of every frame) nor textures counting as old after 73 frames changed its pool. So:
 *
 * - While a level loads (a load's window, below: from its archives opening to 4 s after the last), the frame clock
 *   holds Unlock FPS to 60 frames a second (g_gowa_level_loading, main.cpp's frame clock): the loads run as with the
 *   cap off, which has not stopped.
 * - The streaming pass trims a texture that counts as old, its stamp the limit at 0x83CD44 (240) frames behind the
 *   frame counter at 0x9B9988: 4 s at 60, 1.4 s at 177, 0.24 s in a menu at 1000. With Unlock FPS the limit is set
 *   each frame to the frames of 4 s (the frame's step, 0x9424A4, times the rate, 0x83B45C, smoothed over ~16 frames),
 *   never under 240; the title's 240 again when the guard goes off (online). The title only reads it.
 *   GOWA_TEXTURE_AGE=<frames> sets it whatever the rate, for a test. */
extern "C" int g_gowa_patch_unlock_fps;   /* patches.cpp */
static const uint32_t FRAME_STEP = 0x009424A4, RATE = 0x0083B45C, OLD_AGE = 0x0083CD44, TITLE_OLD_AGE = 240;

static int unlocked(void) { return *(volatile int*)&g_gowa_patch_unlock_fps != 0; }

static const uint32_t FRAMES = 0x009B9988;   /* the frame counter the stamps are taken from */
static const uint32_t PAUSED = 0x0097602C;   /* 1 in the title's pause and items menus */
static const uint32_t PAUSE_MENU = 0x008DD03C;   /* 1 in the pause menu and its pages alone */

/* Issue #120: the items menu's pictures coarse for seconds as it opens, and the world after it closes. The title draws
 * nothing of the world behind that menu, and a texture gets its bigger levels only while the textures are under their
 * budget, which play keeps full. So the menu's got none until the world's counted as old, 4 s later, and then all of
 * the world's went, one a frame: 30 to 45 MB, which streamed back in 5 to 8 s of play. In that menu now:
 *
 * - With less than MENU_ROOM of the budget free, a texture not drawn for a 24th of the limit (10 frames) is old: the
 *   pass takes the one not drawn for longest, one a frame, until the menu's have room.
 * - With that much free, the menu's frames do not count as age: the limit is longer by them, until the menu has been
 *   closed for as long as the limit itself; what has not been drawn by then is old by the frames played alone.
 *
 * A level's load has the limit as it is in play: its data needs the room. So has the pause menu: the world is drawn
 * behind it, and would take all the room made. */
static const uint32_t MENU_ROOM = 8u << 20;

static int in_items_menu(void)
{
    return !g_gowa_level_loading && vm_read32(PAUSED) == 1 && vm_read32(PAUSE_MENU) == 0;
}

static uint32_t menu_frames(uint32_t now)
{
    static uint32_t held, since, last;
    const uint32_t step = now - last;
    last = now;
    if (g_gowa_level_loading || step > 60) {   /* not a frame's step: the first call, or the counter started over */
        held = since = 0;
    } else if (in_items_menu()) {
        held += step;
        since = 0;
    } else if (held && (since += step) > s_play_age) {
        held = since = 0;
    }
    return held;
}

/* The limit set, from the one in play. The title takes it from the frame counter without a sign: one past the counter
 * would make every texture old, not none (Unlock FPS had it so for the first seconds, at up to 3840). */
static void set_old_age(uint32_t play)
{
    s_play_age = play;
    const uint32_t now = vm_read32(FRAMES);
    uint32_t age = play + menu_frames(now);
    if (in_items_menu() && vm_read32(TEX_IN_USE) + (uint64_t)MENU_ROOM > vm_read32(TEX_BUDGET)) age = play / 24;
    if (age > now && age > TITLE_OLD_AGE) age = now > TITLE_OLD_AGE ? now : TITLE_OLD_AGE;
    if (age == s_old_age) return;
    vm_write32(OLD_AGE, age);
    s_old_age = age;
}

static float guest_float(uint32_t addr)
{
    const uint32_t u = vm_read32(addr);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

/* The frame's length in periods of 1/rate: 1 at 59.94 frames a second, 0.34 at 177; 0 when it cannot be read. */
static double frame_periods(void)
{
    const double step = guest_float(FRAME_STEP), rate = guest_float(RATE);
    if (!(step > 0.0 && step < 1.0) || !(rate > 1.0 && rate < 1000.0)) return 0.0;
    return step * rate;
}

static void old_age_frame(void)
{
    static double smooth;
    static int test_age = -1;   /* GOWA_TEXTURE_AGE=<frames>, a test: the limit whatever the rate */
    if (test_age < 0) {
        const char* e = getenv("GOWA_TEXTURE_AGE");
        test_age = e && *e ? atoi(e) : 0;
        if (test_age > 0) {
            fprintf(stderr, "[vram] GOWA_TEXTURE_AGE: a texture counts as old after %d frames, a test\n", test_age);
            fflush(stderr);
        }
    }
    if (test_age > 0) {
        set_old_age((uint32_t)test_age);
        return;
    }
    if (!unlocked()) {
        set_old_age(TITLE_OLD_AGE);
        smooth = 0.0;
        return;
    }
    const double p = frame_periods();
    if (!(p > 0.0)) {
        set_old_age(s_play_age);
        return;
    }
    smooth = smooth > 0.0 ? smooth + (p - smooth) / 16.0 : p;
    const double k = smooth >= 1.0 ? 1.0 : smooth < 1.0 / 16 ? 1.0 / 16 : smooth;
    const uint32_t age = (uint32_t)(TITLE_OLD_AGE / k + 0.5);
    if (age != s_play_age) {
        static int said;
        if (!said++) {
            fprintf(stderr, "[vram] Unlock FPS: a texture counts as old after %u frames, 4 s at %.0f frames a second\n",
                    age, 59.94 / smooth);
            fflush(stderr);
        }
    }
    set_old_age(age);
}

extern "C" void gowa_vram_manager(ppu_context*, uint32_t)
{
    if (pool_there()) {
        old_age_frame();
        pack_frame();
        load_frame();
    }
    s_mgr_passed = 0;
    if (++s_mgr_calls < 600) return;
    s_mgr_last_calls = s_mgr_calls;
    s_mgr_last_works = s_mgr_works;
    s_mgr_calls = s_mgr_works = 0;
    static int all = -1;
    if (all < 0) { const char* e = getenv("GOWA_VRAM_MANAGER_LOG"); all = e && *e == '1'; }
    static ULONGLONG said;
    const ULONGLONG now = GetTickCount64();
    if (all || (s_mgr_last_works * 4 < s_mgr_last_calls && (!said || now - said >= 60000))) {
        said = now;
        fprintf(stderr, "[vram] the manager did its pass in %d of its last %d frames; in the others the RSX had not "
                        "released label 0x4E yet\n", s_mgr_last_works, s_mgr_last_calls);
        fflush(stderr);
    }
}

extern "C" void gowa_vram_manager_works(ppu_context*, uint32_t)
{
    s_mgr_works++;
    s_mgr_passed = 1;
    s_passes++;
}

/* A reserve in the pool for the levels' loads (issues #39 and #42). The streamed textures get a budget ([0x9B1DE0]):
 * the pool's size ([0x9B1DC4]) less what the level asks for its own data ([0x9B1DD4]) or what it measures, the larger
 * (func_0039EE4C, which trims textures down to a smaller budget; or func_0039EF2C as the pool starts, which writes it
 * as size less [0x9B1DD4]). The textures fill their budget, so the pool is as good as full, and at the start of the
 * game the first blade's level (HECA100) came in with no room left: 188-192 MB live in the 192 MB pool, an allocation
 * failed and the game wrote to address 0 and stopped. At 32:9 with the frame rate cap off (#42), and at 16:9 with it
 * Unlocked (#39); at 16:9 at 60 it went through. The budget is made smaller by a reserve, 16 MB
 * (GOWA_VRAM_RESERVE_MB, 0 = none), never under 24 MB, so the textures leave it to the levels' data: a texture may lose
 * its top level of detail a little sooner in a full scene. In use ([0x9B1DDC]) and the budget are in the load lines. */
static const uint32_t BUDGET_FLOOR = 24u << 20;

static uint32_t vram_reserve(void)
{
    static int mb = -1;
    if (mb < 0) {
        const char* e = getenv("GOWA_VRAM_RESERVE_MB");
        mb = e && *e ? atoi(e) : 16;
        if (mb < 0) mb = 0;
        if (mb > 96) mb = 96;
    }
    return (uint32_t)mb << 20;
}

static uint32_t budget_less_reserve(uint32_t budget)
{
    const uint32_t r = vram_reserve();
    if (!r || budget <= BUDGET_FLOOR) return budget;
    return budget - r >= BUDGET_FLOOR && budget > r ? budget - r : BUDGET_FLOOR;
}

static void budget_said(const char* where, uint32_t was, uint32_t is)
{
    static volatile LONG said;
    const LONG n = InterlockedIncrement(&said);
    if (n > 4 && (n & (n - 1))) return;
    fprintf(stderr, "[vram] reserve (%s): the streamed textures' budget %.1f MB less %.0f MB = %.1f MB; the pool %.1f MB, "
                    "the level's own %.1f MB, textures in use %.1f MB (%ld so far)\n", where, was / 1048576.0,
            vram_reserve() / 1048576.0, is / 1048576.0, vm_read32(POOL_SIZE) / 1048576.0,
            vm_read32(LEVEL_OWN) / 1048576.0, vm_read32(TEX_IN_USE) / 1048576.0, (long)n);
    fflush(stderr);
}

/* func_0039EE4C at 0x0039EED4: r29 the new budget, before it is set against the old one and textures are trimmed. */
extern "C" void gowa_vram_budget(ppu_context* ctx, uint32_t)
{
    const uint32_t was = (uint32_t)ctx->gpr[29], is = budget_less_reserve(was);
    if (is == was) return;
    ctx->gpr[29] = is;
    budget_said("a level's", was, is);
}

/* func_0039EF2C at its end (0x0039F05C): the budget it wrote itself, size less [0x9B1DD4], gets the reserve too. The
 * other way out, through func_0039EE4C, has it already. */
extern "C" void gowa_vram_budget_init(ppu_context*, uint32_t)
{
    if (!pool_there() || !is_there(TEX_BUDGET, 4)) return;
    const uint32_t size = vm_read32(POOL_SIZE), own = vm_read32(LEVEL_OWN), budget = vm_read32(TEX_BUDGET);
    if (own > size || budget != size - own) return;
    const uint32_t is = budget_less_reserve(budget);
    if (is == budget) return;
    vm_write32(TEX_BUDGET, is);
    budget_said("the pool's start", budget, is);
}

/* What fills the pool, said at its first shortage: the live blocks by size, those of a texture, and the eight largest
 * with their texture's data range ([texture + 0x1C], [+0x20]). */
static void pool_profile(void)
{
    static const uint32_t floor_of[5] = { 0x400000u, 0x100000u, 0x40000u, 0x10000u, 0u };
    static const char* const label[5] = { "4 MB and up", "1-4 MB", "256 KB-1 MB", "64-256 KB", "under 64 KB" };
    struct Big { uint32_t d, off, size; };
    Big big[8] = {};
    uint32_t n[5] = { 0 }, tex_n = 0;
    uint64_t bytes[5] = { 0 }, tex_bytes = 0;
    const uint32_t count = vm_read32(BLOCK_COUNT);
    for (uint32_t i = 0; i < count && i < 4096; i++) {
        const uint32_t d = vm_read32(BLOCKS + 4 * i);
        if (!d || !is_there(d, 0x20)) continue;
        const uint32_t off = vm_read32(d + 8), sz = vm_read32(d + 0xC);
        if (sz >= 0x10000000u) continue;
        int c = 0;
        while (sz < floor_of[c]) c++;
        n[c]++;
        bytes[c] += sz;
        if (vm_read32(d + 0x18)) {
            tex_n++;
            tex_bytes += sz;
        }
        for (int k = 0; k < 8; k++)
            if (sz > big[k].size) {
                memmove(&big[k + 1], &big[k], (size_t)(7 - k) * sizeof big[0]);
                big[k] = Big{ d, off, sz };
                break;
            }
    }
    fprintf(stderr, "[vram]   the live blocks by size:");
    for (int c = 0; c < 5; c++) fprintf(stderr, "%s %s %u (%.1f MB)", c ? "," : "", label[c], n[c], bytes[c] / 1048576.0);
    fprintf(stderr, "; %u of them a texture's (%.1f MB)\n", tex_n, tex_bytes / 1048576.0);
    for (int k = 0; k < 8 && big[k].size; k++) {
        const uint32_t t = vm_read32(big[k].d + 0x18);
        fprintf(stderr, "[vram]   block 0x%08X: offset 0x%08X, %.2f MB, texture 0x%08X", big[k].d, big[k].off,
                big[k].size / 1048576.0, t);
        if (t && is_there(t, 0x24)) fprintf(stderr, " (its data 0x%X..0x%X)", vm_read32(t + 0x1C), vm_read32(t + 0x20));
        fprintf(stderr, "\n");
    }
}

/* An allocation about to fail, said with the pool as it stands (#30: once in a playthrough a texture got no block, and
 * the game wrote its fields to address 0, which on a PS3 ends the game). The pool is a stack: a block is cut off
 * below its top ([0x9B1DC0], an offset), 128-byte aligned, and an allocation fails when the top is lower than that.
 * Blocks freed above the top leave holes that only the defragmenter's moves, a budget a frame, give back. So the line
 * says whether the pool is full or only not compacted yet: its top (all the room left below it), the live blocks
 * (the table of descriptor pointers at 0x9AF51C, its count at 0x9B1DBC; +8 a block's offset, +0xC its size), the
 * space between their lowest offset and their highest end that they do not cover, and the moves queued (0x9B2834).
 * The allocator may still reuse a block of the same key instead (its first loop): "may" fail. The first shortage also
 * says what fills the pool (pool_profile). During a load, the room each allocation leaves counts toward the load's
 * lowest (taken here, as the allocation starts: after it the top is that much lower). */
static void vram_alloc_short(ppu_context* ctx, uint32_t size)
{
    if (!pool_there()) return;
    const uint32_t top = vm_read32(POOL_TOP), need = (size + 0x7Fu) & ~0x7Fu;
    const int64_t left = (int64_t)(int32_t)top - (int64_t)need;
    s_tot.allocs++;
    s_tot.alloc_bytes += need;
    if (s_load.on && left < s_load.low_left) {
        s_load.low_left = left;
        s_load.low_frame = (int)(s_tot.frames - s_load.at0.frames);
        if (s_load.walked_left - left >= 0x40000 || left < 0) {
            pool_state(&s_load.low);
            s_load.walked_left = left;
        }
    }
    if ((int32_t)top >= (int32_t)need) return;
    static volatile LONG said;
    const LONG n = InterlockedIncrement(&said);
    if (n > 8 && (n & (n - 1))) return;
    PoolState s;
    pool_state(&s);
    fprintf(stderr, "[vram] the pool is short: 0x%X bytes asked for from 0x%08X, its top at 0x%X (all the room below it); "
                    "%u live blocks of %u in the table, %.1f MB, the largest %.1f MB, from 0x%X to 0x%X with %.1f MB of holes "
                    "between them; %u moves queued (%ld so far); the manager's pass in %d of its last %d frames; the "
                    "loader's state %u, packing asked for %u, holes known %u\n", size,
            (uint32_t)ctx->lr, top, s.blocks, s.count, s.live / 1048576.0, s.largest / 1048576.0, s.lo, s.hi,
            s.holes / 1048576.0, vm_read32(MOVES), (long)n, s_mgr_last_works, s_mgr_last_calls,
            vm_read32(LOADER), vm_read32(LOADER_ASKS), vm_read32(HAS_HOLES));
    if (n == 1) pool_profile();
    fflush(stderr);
}

/* The pool's allocator (func_0039E3F8) on entry: r4 the size, from a texture (func_0039B93C), from func_0039F7C8 at
 * [[r30] + 0x20], or from the block the defragmenter moves. Past local memory or negative, it is made 0: a negative
 * one would move the pool's top up. */
extern "C" void gowa_vram_alloc(ppu_context* ctx, uint32_t)
{
    const uint32_t size = (uint32_t)ctx->gpr[4];
    if (size < 0x10000000u) {
        const uint32_t top = pool_there() ? vm_read32(POOL_TOP) : 0, room = (size + 0x7Fu) & ~0x7Fu;
        if (size && top >= room) event(EV_ALLOC, 0, top - room, size, (uint32_t)ctx->lr);
        vram_alloc_short(ctx, size);
        return;
    }
    static volatile LONG said;
    if (InterlockedIncrement(&said) <= 8) {
        fprintf(stderr, "[vram] an allocation of 0x%08X bytes, from 0x%08X: made 0\n", size, (uint32_t)ctx->lr);
        fflush(stderr);
    }
    ctx->gpr[4] = 0;
}

/* func_003A0000 (and func_0039FFFC, the same code a word earlier) moves a streamed texture's data into the larger block
 * it grows into: the texture at the head of [0x9B26AC] (r28), its range [+0x1C, +0x20), out of its block (r30) into
 * [0x9B1DEC] (r31). Here r6 is the range's size, about to be added to the bytes the frame has moved ([0x9AF4BC]) and
 * queued, or moved at once. Nothing checked it: a range that ends before it starts took a negative size into the
 * frame's 16 MB budget, after which the defragmenter moved without a limit (issue #9, 0.1.0-alpha.7: four moves of
 * -15 to -105 MB, then hundreds past local memory). Past local memory or negative, it is made 0, and said with the
 * texture and both blocks. GOWA_VRAM_STREAM_GUARD=0 leaves it as the game has it, to try the guard. */
extern "C" void gowa_vram_stream(ppu_context* ctx, uint32_t)
{
    const uint32_t size = (uint32_t)ctx->gpr[6];
    if (size < 0x10000000u) {
        s_tot.grows++;
        s_tot.grow_bytes += size;
        const uint32_t lead = (uint32_t)ctx->gpr[26];
        event(EV_GROW, vm_read32((uint32_t)ctx->gpr[30] + 8), vm_read32((uint32_t)ctx->gpr[31] + 8), lead + size,
              (uint32_t)ctx->gpr[28]);
        return;
    }
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("GOWA_VRAM_STREAM_GUARD");
        on = !(e && e[0] == '0');
    }
    static volatile LONG said;
    if (InterlockedIncrement(&said) <= 8) {
        const uint32_t tex = (uint32_t)ctx->gpr[28], from = (uint32_t)ctx->gpr[30], into = (uint32_t)ctx->gpr[31];
        fprintf(stderr, "[vram] streamed texture 0x%08X: its range 0x%08X..0x%08X ends before it starts or is past local "
                        "memory, size 0x%08X, from 0x%08X: %s\n", tex, (uint32_t)ctx->gpr[26],
                (uint32_t)ctx->gpr[26] + size, size, (uint32_t)ctx->lr, on ? "moved as 0 bytes" : "left as it is");
        for (int k = 0; k < 2; k++) {
            const uint32_t b = k ? into : from;
            if (is_there(b, 0x20))
                fprintf(stderr, "[vram]   %s block 0x%08X: offset 0x%08X, size 0x%08X\n", k ? "into" : "from", b,
                        vm_read32(b + 0x8), vm_read32(b + 0xC));
        }
        if (is_there(tex, 0x50)) {
            fprintf(stderr, "[vram]   0x%08X:", tex);
            for (uint32_t k = 0; k < 0x50; k += 4) fprintf(stderr, "%s %08X", k && !(k & 0xF) ? " |" : "", vm_read32(tex + k));
            fprintf(stderr, "\n");
        }
        fflush(stderr);
    }
    if (on) ctx->gpr[6] = 0;
}

/* func_0039F3C4 packs a run of blocks up against the one above: r3 the run's size, the sum of its blocks' sizes, r29
 * its first block's index and r30 the one past its last, in the table at 0x9AF51C. A block's size is checked when it
 * is allocated (gowa_vram_alloc), so a bad sum is a block whose size went bad after: said with the run's blocks, and
 * left as it is (the moves that follow are guarded, and the blocks' new places come from it). */
extern "C" void gowa_vram_runs(ppu_context* ctx, uint32_t)
{
    const uint32_t size = (uint32_t)ctx->gpr[3];
    if (size < 0x10000000u) return;
    static volatile LONG said;
    if (InterlockedIncrement(&said) > 4) return;
    const uint32_t first = (uint32_t)ctx->gpr[29], end = (uint32_t)ctx->gpr[30];
    fprintf(stderr, "[vram] a run of blocks %u..%u, size 0x%08X, from 0x%08X: a block's size went bad after it was "
                    "allocated\n", first, end, size, (uint32_t)ctx->lr);
    for (uint32_t i = first; i < end && i < first + 8 && i < 0xA28; i++) {
        const uint32_t b = vm_read32(0x009AF51C + 4 * i);
        if (b && is_there(b, 0x20))
            fprintf(stderr, "[vram]   block %u 0x%08X: offset 0x%08X, size 0x%08X, +0x18 0x%08X, +0x1C 0x%08X\n", i, b,
                    vm_read32(b + 0x8), vm_read32(b + 0xC), vm_read32(b + 0x18), vm_read32(b + 0x1C));
    }
    fflush(stderr);
}

/* func_0039EA58 trims a texture's block: it cuts [texture + 0x1C] bytes, the mips above the ones the texture keeps,
 * off the block's front, and moves its offset and RSX address up by as much. That holds for a block with the whole
 * chain, [0, [texture + 0x20]). The streaming pass (around 0x003A0D88) also takes, once it is the oldest, a texture
 * loaded with only its smaller mips, whose block is [+0x20] - [+0x1C] bytes: the cut is larger than the block, its
 * size goes negative and its offset past its data, and the moves after it wreck local memory (#9; #7: one 1024x1024
 * texture at the Sparta cinematic's level, cut by 640 KB from a 43 KB block every frame).
 * At 0x0039EB1C r29 is the cut, r4 the block's size, r30 the block, r31 the texture. A cut larger than the block is
 * made what the block holds in front of the kept mips: nothing, for such a block. The trim then changes nothing in
 * place, and its other work stays as the game has it. So that the pass takes another texture next, this one's LRU
 * stamp (+8 of its block's state entry, in the table at [0x9B2298]) is moved on by the 240 frames the pass waits
 * before a texture counts as old; a pass that takes it every frame finds nothing to free and stays short of memory. */
extern "C" void gowa_vram_cut(ppu_context* ctx, uint32_t)
{
    const uint32_t cut = (uint32_t)ctx->gpr[29], size = (uint32_t)ctx->gpr[4];
    s_tot.trims++;
    event(EV_TRIM, vm_read32((uint32_t)ctx->gpr[30] + 8), cut <= size ? cut : 0, size, (uint32_t)ctx->gpr[31]);
    if (cut <= size) {
        s_tot.trim_bytes += cut;
        return;
    }
    const uint32_t tex = (uint32_t)ctx->gpr[31], blk = (uint32_t)ctx->gpr[30];
    const uint32_t end = is_there(tex, 0x48) ? vm_read32(tex + 0x20) : 0;
    const uint32_t lead = end >= size ? end - size : 0;   /* where in the chain the block begins */
    const uint32_t fixed = cut >= lead && cut - lead <= size ? cut - lead : 0;
    ctx->gpr[29] = fixed;
    s_tot.trim_bytes += fixed;
    uint32_t stamp = 0;
    if (is_there(0x009B2298, 8)) {
        const int32_t d = (int32_t)(blk - vm_read32(0x009B229C));
        const uint32_t st = vm_read32(0x009B2298) + (uint32_t)((d / 128) * 16);   /* srawi 7 + addze: toward zero */
        if (is_there(st, 16)) {
            stamp = vm_read32(st + 8);
            if (stamp) vm_write32(st + 8, stamp + s_play_age);   /* the pass's limit: 240, more with Unlock FPS */
        }
    }
    static volatile LONG said;
    const LONG n = InterlockedIncrement(&said);
    if (n <= 8 || !(n & (n - 1))) {
        fprintf(stderr, "[vram] texture 0x%08X: a trim of 0x%X bytes from a block of 0x%X that holds only its mips from "
                        "0x%X made 0x%X; its stamp 0x%X put %u frames on (%ld so far)\n", tex, cut, size, lead, fixed,
                stamp, s_play_age, (long)n);
        fflush(stderr);
    }
}

/* MoveLocalMemory (func_003A2ADC) on entry: r3 the destination, r4 the source, r5 the size, as offsets in local
 * memory. A move either side of which runs past local memory is made a move of nothing. */
extern "C" void gowa_vram_move(ppu_context* ctx, uint32_t)
{
    const uint64_t dst = (uint32_t)ctx->gpr[3], src = (uint32_t)ctx->gpr[4], size = (uint32_t)ctx->gpr[5];
    const uint64_t local = vm_read32(GCM_STATE + 0x8);
    if (size < 0x20000000u && src + size <= local && dst + size <= local) {
        if (size && pool_there()) {
            const uint32_t to_pool = vm_read32(0x00A23500) - vm_read32(0x0083CD30);
            move_sent((uint32_t)src);
            event(EV_MOVE, (uint32_t)src + to_pool, (uint32_t)dst + to_pool, (uint32_t)size, 0);
        }
        return;
    }
    static volatile LONG said;
    if (InterlockedIncrement(&said) <= 8) {
        fprintf(stderr, "[vram] a move of 0x%08llX bytes from 0x%08llX to 0x%08llX runs past local memory (0x%llX), "
                        "from 0x%08X: left out\n", (unsigned long long)size, (unsigned long long)src,
                (unsigned long long)dst, (unsigned long long)local, (uint32_t)ctx->lr);
        fflush(stderr);
    }
    ctx->gpr[5] = 0;
}

/* F9 found a texture's bytes wrong in the game's memory, `bytes` of them at addr (rsx_d3d12_backend_tex_check_hook):
 * the block they lie in, and where they came from as the pool's events have it, the newest first. A move into them is
 * followed to the place it read from; an allocation over that place in the passes around the move is said too, as what
 * it is given for is written by the CPU while the copy may still be waiting (issue #131). */
extern "C" void gowa_vram_tell(uint32_t addr, uint32_t bytes)
{
    if (!pool_there()) return;
    const uint32_t base = vm_read32(0x0083CD30), size = vm_read32(POOL_SIZE);
    if (addr < base || addr - base >= size) {
        fprintf(stderr, "[vram]   not in the textures' pool\n");
        return;
    }
    uint32_t at = addr - base;
    for (uint32_t i = 0, n = vm_read32(BLOCK_COUNT); i < n && i < 4096; i++) {
        const uint32_t d = vm_read32(BLOCKS + 4 * i);
        if (!d || !is_there(d, 0x20) || at - vm_read32(d + 8) >= vm_read32(d + 0xC)) continue;
        fprintf(stderr, "[vram]   pool 0x%07X in block %u 0x%08X: offset 0x%07X, size 0x%X; the room ends at 0x%07X, "
                        "pass %u\n", at, i, d, vm_read32(d + 8), vm_read32(d + 0xC), vm_read32(POOL_TOP), s_passes);
    }
    static const char* const kind[] = { "allocated", "moved", "grown", "trimmed" };
    const uint32_t count = (uint32_t)s_event_n, now = (uint32_t)GetTickCount64();
    const uint32_t oldest = count > EVENTS ? count - EVENTS : 0;
    int said = 0;
    for (uint32_t k = count; k-- > oldest && said < 14;) {
        const PoolEvent e = s_events[k % EVENTS];
        if (e.kind == EV_TRIM) {
            if (at - e.from >= e.size) continue;
            fprintf(stderr, "[vram]   %.2f s ago, pass %u: texture 0x%08X trimmed by 0x%X at 0x%07X, size 0x%X\n",
                    (now - e.ms) / 1000.0, e.pass, e.who, e.to, e.from, e.size);
            said++;
            continue;
        }
        if (e.to >= at + bytes || at >= e.to + e.size) continue;
        fprintf(stderr, "[vram]   %.2f s ago, pass %u: %s 0x%07X, size 0x%X", (now - e.ms) / 1000.0, e.pass,
                kind[e.kind], e.to, e.size);
        said++;
        if (e.kind != EV_MOVE) {
            fprintf(stderr, e.kind == EV_GROW ? ", texture 0x%08X\n" : ", for 0x%08X\n", e.who);
            continue;
        }
        fprintf(stderr, " from 0x%07X\n", e.from);
        at = e.from + (at > e.to ? at - e.to : 0);
        for (uint32_t j = k > oldest + 64 ? k - 64 : oldest; j < count && said < 14; j++) {
            const PoolEvent& a = s_events[j % EVENTS];
            if (a.pass > e.pass + 8) break;
            if (a.kind != EV_ALLOC || a.pass + 1 < e.pass || a.to >= at + bytes || at >= a.to + a.size) continue;
            fprintf(stderr, "[vram]     and where it read from was allocated in pass %u: 0x%07X, size 0x%X, for 0x%08X\n",
                    a.pass, a.to, a.size, a.who);
            said++;
        }
    }
    if (!said) fprintf(stderr, "[vram]   nothing was done to that place in the last %u events\n", count - oldest);
}
