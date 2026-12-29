/* Standalone host check for core/pbz.c (PBZ-FG frame pipeline & RHI pin lifecycle).
 * All objects are synthetic. We only access this process's anonymous buffer.
 * Compile with the project's root directory on the include path. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "core/pbz.c"

uint32_t mix_base;
static struct ng_shared state;
struct ng_shared *g = &state;
static struct ng_apply capture;
static unsigned char *arena;
static int advance_frame;
enum { ARENA_BYTES = 65536, TEXTURES = 40 };

static uint64_t rdg(int i) { return (uintptr_t)(arena + 1024 * i); }
static uint32_t *rhi(int i) { return (uint32_t *)(arena + 1024 * i + 512); }

static void make_texture_dims(int i, unsigned width, unsigned height, unsigned fmt)
{
    *(uint64_t *)(uintptr_t)(rdg(i) + 16) = (uintptr_t)rhi(i);
    rhi(i)[2] = 3; /* synthetic initial reference count */
    uint32_t *d = rhi(i) + 16;
    d[0] = 0x10000000u + (unsigned)i * 0x10000u; /* ID only, never dereferenced */
    d[1] = (fmt << 20) | ((width - 1) << 30);
    d[2] = ((width - 1) >> 2) | ((height - 1) << 14);
    d[3] = 9u << 28;
}

static void make_texture(int i)
{
    make_texture_dims(i, 1920, i % 2 ? 1082 : 1080, i % 2 ? 36u : 29u);
}

/* Single producer. The query callback can force a complete second
 * publication during extraction without depending on thread timing. */
static void publish_view(int d_idx, int m_idx, uint32_t view_rect)
{
    ng_pbz_begin(&capture);
    capture.pbz_view = view_rect;
    capture.object[NG_APPLY_DEPTH] = rdg(d_idx);
    capture.pbz_hits[0]++;
    capture.object[NG_APPLY_MOTION] = rdg(m_idx);
    capture.pbz_hits[1]++;
    ng_pbz_end(&capture);
}

static void publish(int i)
{
    publish_view(i, i + 1, (1600u << 16) | 900u);
}

static int32_t query(const void *p, int32_t flag, void *out, uint64_t len)
{
    assert(flag == 0 && len == sizeof(struct ng_fx_vq));
    if (p == rhi(0) && advance_frame) {
        advance_frame = 0;
        publish(2); /* Frame B completes during extraction of depth A. */
    }
    struct ng_fx_vq *vq = out;
    vq->start = (uintptr_t)arena;
    vq->end = vq->start + ARENA_BYTES;
    vq->prot = 3;
    return 0;
}

int main(void)
{
    /* Address hint only. No fixed mappings. The original ptr_ok checks this range. */
    arena = mmap((void *)0x1000000000ull, ARENA_BYTES, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANON, -1, 0);
    if (arena == MAP_FAILED || (uintptr_t)arena < 0x1000000000ull ||
        (uintptr_t)arena + ARENA_BYTES > 0x20000000000ull) {
        puts("SKIP: host did not provide a mapping in ptr_ok range");
        return 2;
    }
    state.fn_virtual_query = (uintptr_t)query;
    state.copy = NG_COPY_SHOWING;
    state.flips = 1;
    capture.magic = NG_APPLY_MAGIC;
    capture.pbz_direct = 1;
    for (int i = 0; i < TEXTURES; i++)
        make_texture(i);

    uint32_t words[16] = {0};

    /* 1. Warmup: before fn_after is armed, pbz_view is 0. Extraction must publish descriptors
     * so the generator can stage tables, snapshot_ready stays 0, and pbz_finish_flip releases
     * the unsubmitted pins immediately without leaking or hanging. */
    capture.fn_after = 0;
    publish_view(0, 1, 0);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && words[0] == rhi(1)[16] && words[8] == rhi(0)[16]);
    assert(pbz_view_rect() == 0);
    assert(!pbz_snapshot_ready(&capture, words, 0, 0));
    assert(capture.pbz_pins_active == 2);
    pbz_finish_flip();
    assert(capture.pbz_pins_active == 0 && rhi(0)[2] == 3 && rhi(1)[2] == 3);

    /* 2. Armed submission, prev_slot lifetime protection, and completion retire. */
    capture.fn_after = 1;
    state.flips++;
    state.show_flips = 0;
    publish(0);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && words[0] == rhi(1)[16] && words[8] == rhi(0)[16]);
    assert(pbz_view_rect() == ((1600u << 16) | 900u));
    assert(pbz_snapshot_ready(&capture, words, 0, 0));
    pbz_submitted(0, 0, ~0u); /* mark = 1 */
    pbz_finish_flip();
    pbz_retire(0);
    assert(rhi(0)[2] == 4 && rhi(1)[2] == 4); /* GPU has not completed mark 1 */
    assert(capture.pbz_pins_active == 2);

    /* Frame 2 reads slot 0 as prev while writing slot 1 (mark = 2). */
    state.flips++;
    state.show_flips = 1;
    publish(0);
    pbz_apply_extract(&capture);
    assert(!pbz_set_available(0) && pbz_set_available(1));
    assert(!pbz_snapshot_ready(&capture, words, 0, 0));
    assert(pbz_snapshot_ready(&capture, words, 0, 1));
    pbz_submitted(0, 1, 0); /* mark = 2 covers both slot 1 and prev slot 0 */
    pbz_finish_flip();

    /* Completing mark 1 must NOT free slot 0 while mark 2 still reads slot 0 as prev. */
    state.flips++;
    state.show_flips = 2;
    pbz_retire(1);
    publish(0);
    pbz_apply_extract(&capture);
    assert(!pbz_set_available(0));
    assert(!pbz_snapshot_ready(&capture, words, 0, 0));
    assert(pbz_snapshot_ready(&capture, words, 0, 2));
    pbz_finish_flip(); /* skipped snapshot: unsubmitted pins released if not pending */
    assert(rhi(0)[2] == 4 && rhi(1)[2] == 4); /* still pinned by mark 2 */

    /* Completing mark 2 frees both slot 0 and slot 1 and releases pins. */
    pbz_retire(2);
    assert(pbz_set_available(0));
    assert(rhi(0)[2] == 3 && rhi(1)[2] == 3 && capture.pbz_pins_active == 0);

    /* 3. Skipped snapshot on previous flip must mark next valid frame as a cut (drops history). */
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && capture.cut == 1);
    pbz_finish_flip();
    assert(capture.pbz_pins_active == 0 && rhi(0)[2] == 3 && rhi(1)[2] == 3);

    /* 4. Missing hit, stale frame, missed producer frame, and concurrent publication mid-extract. */
    state.flips++;
    publish(2);
    capture.pbz_hits[1] = 0;
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words));
    assert(!pbz_snapshot_ready(&capture, words, 0, 1));
    assert(capture.pbz_pins_active == 0 && rhi(2)[2] == 3);

    state.flips++;
    publish(2);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && words[0] == rhi(3)[16] && words[8] == rhi(2)[16]);
    assert(capture.cut);
    pbz_finish_flip();

    state.flips++;
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words)); /* stale epoch: no duplicate snapshot */

    /* Missed TSR frame (two publications before one flip): calls += 2, cut = 1. */
    state.flips++;
    const uint64_t calls_before = capture.calls;
    publish(0);
    publish(2);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && capture.calls == calls_before + 2 && capture.cut == 1);
    pbz_finish_flip();

    /* Concurrent publication completing mid-extract: no mixed A + B, newly acquired pin released. */
    state.flips++;
    publish(0);
    advance_frame = 1;
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words));
    assert((capture.pbz_diag & 0xffffu) == 0x0a0au);
    assert(capture.pbz_pins_active == 0 && rhi(0)[2] == 3 && rhi(1)[2] == 3);
    state.flips++;
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && words[0] == rhi(3)[16] && words[8] == rhi(2)[16]);
    uint32_t saved[16];
    memcpy(saved, words, sizeof saved);
    pbz_finish_flip();

    /* Old bindings rejected, odd epoch rejected. */
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(!pbz_snapshot_ready(&capture, saved, 0, 0));
    pbz_finish_flip();

    state.flips++;
    ng_pbz_begin(&capture);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words));
    ng_pbz_end(&capture);

    /* 5. ViewRect bounds, DRS boundaries, +2 motion height invariant, layout bits, and pause/stop. */
    state.flips++;
    publish_view(0, 1, 0);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words) && ((capture.pbz_diag >> 8) & 0xffu) == 6u);
    assert(capture.pbz_pins_active == 0 && rhi(0)[2] == 3 && rhi(1)[2] == 3);

    state.flips++;
    publish_view(0, 1, (639u << 16) | 360u);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words));

    state.flips++;
    publish_view(0, 1, (640u << 16) | 359u);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words));

    state.flips++;
    publish_view(0, 1, (2048u << 16) | 720u);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words)); /* view exceeds texture width */

    state.flips++;
    publish_view(0, 1, (1920u << 16) | 1081u);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words)); /* view exceeds depth height (1080) */

    state.flips++;
    publish_view(0, 1, (640u << 16) | 360u); /* min valid DRS ViewRect */
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && pbz_view_rect() == ((640u << 16) | 360u));
    pbz_finish_flip();

    /* Max PBZ DRS bounds: depth 2816x1584, motion 2816x1586 (+2). */
    make_texture_dims(36, 2816, 1584, 29u);
    make_texture_dims(37, 2816, 1586, 36u);
    state.flips++;
    publish_view(36, 37, (2816u << 16) | 1584u);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && pbz_view_rect() == ((2816u << 16) | 1584u));
    pbz_finish_flip();

    /* Motion height != depth height + 2 must be rejected (+0, +1, +3). */
    for (unsigned extra = 0; extra <= 3; extra++) {
        if (extra == 2)
            continue;
        make_texture_dims(38, 1920, 1080, 29u);
        make_texture_dims(39, 1920, 1080 + extra, 36u);
        state.flips++;
        publish_view(38, 39, (1920u << 16) | 1080u);
        pbz_apply_extract(&capture);
        assert(!ng_apply_words(&capture, words) && ((capture.pbz_diag >> 8) & 0xffu) == 6u);
        assert(capture.pbz_pins_active == 0 && rhi(38)[2] == 3 && rhi(39)[2] == 3);
    }

    /* Layout bits in T# dword[2] must not extend extracted dimensions. */
    rhi(0)[18] |= 0x30003000u;
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words));
    pbz_finish_flip();

    /* Pause and stop must refuse extraction and force a cut upon resume. */
    state.copy = NG_COPY_PAUSED;
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words));
    state.copy = NG_COPY_SHOWING;
    state.stop = 1;
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words));
    state.stop = 0;
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words) && capture.cut == 1);
    pbz_finish_flip();

    /* 6. Steady recycling with 1-frame GPU lag: never exhausts the 32-entry pin table. */
    for (int i = 0; i < 36; i += 2) {
        state.flips++;
        state.show_flips = 10u + (unsigned)(i / 2);
        pbz_retire(state.show_flips - 1u);
        publish(i);
        pbz_apply_extract(&capture);
        assert(ng_apply_words(&capture, words));
        unsigned slot = state.show_flips % 3u;
        unsigned prev = i == 0 ? ~0u : (slot + 2u) % 3u;
        assert(pbz_snapshot_ready(&capture, words, 0, slot));
        pbz_submitted(0, slot, prev);
        pbz_finish_flip();
    }
    pbz_retire(100);
    for (int i = 0; i < 36; i++)
        assert(rhi(i)[2] == 3);
    assert(capture.pbz_pins_active == 0 && capture.pbz_pins_last_ref == 0);

    /* 7. Last-reference retention (refcount == 1): never drop 1 -> 0, report diagnostics,
     * and recover cleanly if the engine later acquires another reference. */
    rhi(0)[2] = 2;
    rhi(1)[2] = 3;
    state.flips++;
    state.show_flips = 100;
    publish(0);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words));
    assert(rhi(0)[2] == 3 && rhi(1)[2] == 4);
    pbz_submitted(0, 0, ~0u); /* mark = 101 */
    pbz_finish_flip();
    /* Simulate UE5 releasing both of its own refs while GPU was still running. */
    rhi(0)[2] = 1;
    pbz_retire(101);
    assert(rhi(0)[2] == 1); /* sole remaining ref preserved, never decremented to 0 */
    assert(rhi(1)[2] == 3); /* motion texture retired cleanly */
    assert(capture.pbz_pins_active == 1);
    assert(capture.pbz_pins_last_ref == 1);
    assert(capture.pbz_pins_last_held == 1);
    /* Repeated retire checks must not double-count the same stuck entry or touch refcount==1. */
    pbz_retire(102);
    assert(rhi(0)[2] == 1 && capture.pbz_pins_last_ref == 1 && capture.pbz_pins_last_held == 1);
    /* If UE5 later raises refcount > 1, retire cleanly releases NG's extra ref. */
    rhi(0)[2] = 2;
    pbz_retire(103);
    assert(rhi(0)[2] == 1 && capture.pbz_pins_active == 0 && capture.pbz_pins_last_ref == 0);
    assert(capture.pbz_pins_last_held == 1); /* historical count preserved */
    rhi(0)[2] = 3;

    /* 8. Deliberate pin-table exhaustion without GPU completion: 33rd pin fails closed
     * with explicit overflow diagnostics; clean retire restores all 32 entries. */
    for (int i = 0; i < 36; i += 2) {
        state.flips++;
        state.show_flips = 200u + (unsigned)(i / 2);
        publish(i);
        pbz_apply_extract(&capture);
        if (i < 32) {
            assert(ng_apply_words(&capture, words));
            pbz_submitted(0, (unsigned)(i / 2) % 3u, ~0u);
        } else {
            assert(!ng_apply_words(&capture, words) && (capture.pbz_diag & 0xffu) == 9u);
        }
        pbz_finish_flip();
    }
    assert(capture.pbz_pins_active == 32 && capture.pbz_pins_peak == 32);
    assert(capture.pbz_pins_overflow == 2); /* i=32 and i=34 */
    /* Leave one entry at refcount==1 across shutdown to verify mixed shutdown reporting. */
    rhi(0)[2] = 1;
    pbz_retire(300);
    assert(rhi(0)[2] == 1 && capture.pbz_pins_active == 1 && capture.pbz_pins_last_ref == 1);
    for (int i = 1; i < 32; i++)
        assert(rhi(i)[2] == 3);
    rhi(0)[2] = 2;
    pbz_retire(301);
    assert(capture.pbz_pins_active == 0 && capture.pbz_pins_last_ref == 0);

    /* 9. Refcount out-of-range (0 or > 64) rejected without touching memory. */
    rhi(0)[2] = 0;
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words) && rhi(0)[2] == 0);
    rhi(0)[2] = 65;
    state.flips++;
    publish(0);
    pbz_apply_extract(&capture);
    assert(!ng_apply_words(&capture, words) && rhi(0)[2] == 65);
    rhi(0)[2] = 3;

    /* 10. 32-bit completion marker wraparound (0xfffffffe -> 0x00000002). */
    mix_base = 0u;
    pbz_retire(0xfffffffeu);
    state.flips++;
    state.show_flips = 0xfffffffeu; /* mark = 0xffffffff */
    publish(0);
    pbz_apply_extract(&capture);
    assert(ng_apply_words(&capture, words));
    pbz_submitted(0, 0, ~0u);
    pbz_finish_flip();
    pbz_retire(0xfffffffeu);
    assert(!pbz_set_available(0) && capture.pbz_pins_active == 2);
    pbz_retire(0x00000001u);
    assert(pbz_set_available(0) && capture.pbz_pins_active == 0 && rhi(0)[2] == 3 && rhi(1)[2] == 3);

    munmap(arena, ARENA_BYTES);
    puts("ok pbz_frame_test: warmup, epochs, prev-slot, DRS/+2, last-ref, overflow, wraparound");
    return 0;
}
