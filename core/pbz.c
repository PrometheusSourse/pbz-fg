/* pbz.c - Phantom Blade Zero's TSR image descriptors at the flip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * PBZ's direct hook (ng_game.direct) captures the FRDGTexture objects the TSR function creates; it cannot read their
 * T# descriptors at CreateTexture (they are not ready). v0.3 scanned them at the flip. The core does the same here:
 * before the pacing wait, the two objects are scanned for the T#
 * descriptors with the depth/motion format and the words are copied into the apply block. The generic upscaler table
 * path fills words[] itself. Only a PBZ producer sets pbz_direct.
 */
#include "core.h"
#include "fx.h"

typedef int32_t (*vq_fn)(const void *, int32_t, void *, uint64_t);

/* what v0.3 checked with msync: the pointer is in a readable mapping of the game's heap/GPU range */
static int ptr_ok(uint64_t p, uint32_t len, int access)
{
    if (!g->fn_virtual_query || p < 0x1000000000ull || p >= 0x20000000000ull || (p & 7u))
        return 0;
    struct ng_fx_vq q;
    if (((vq_fn)g->fn_virtual_query)((const void *)(uintptr_t)p, 0, &q, sizeof q) != 0)
        return 0;
    if (p < q.start || p >= q.end || (uint64_t)len > q.end - p)
        return 0;
    return (q.prot & access) == access;
}

/* The flip thread owns this table. A reference stays until the last frame
 * that sampled it has completed. Never run an unknown destructor by dropping
 * the last UE reference. Retry those entries and refuse new work on overflow. */
enum { PBZ_PIN_CAP = 32u, PBZ_CAS_TRIES = 16u };
struct pin {
    uint64_t rhi;
    uint32_t until;
    uint8_t submitted;
    uint8_t last_ref;
    unsigned descriptor; /* hint only, always validate the current contents */
};
static struct pin pins[PBZ_PIN_CAP];
static struct pin *pair[2];
static struct ng_apply *last_apply;
static uint32_t last_epoch, view, completed;
static uint64_t last_snapshot_flip;
static int direct_seen, continuous, has_snapshot_flip;
static uint16_t diag_peak, diag_cas_retry;
static uint32_t diag_overflow, diag_last_held;

static void sync_pin_diag(struct ng_apply *a)
{
    if (!a || a->magic != NG_APPLY_MAGIC || !a->pbz_direct)
        return;
    uint16_t active = 0, last_ref = 0;
    for (unsigned i = 0; i < PBZ_PIN_CAP; i++) {
        if (!pins[i].rhi)
            continue;
        active++;
        if (pins[i].last_ref)
            last_ref++;
    }
    if (active > diag_peak)
        diag_peak = active;
    a->pbz_pins_active = active;
    a->pbz_pins_peak = diag_peak;
    a->pbz_pins_last_ref = last_ref;
    a->pbz_pins_cas_retry = diag_cas_retry;
    a->pbz_pins_overflow = diag_overflow;
    a->pbz_pins_last_held = diag_last_held;
}

static struct pin *find_pin(uint64_t rhi)
{
    for (unsigned i = 0; i < PBZ_PIN_CAP; i++)
        if (pins[i].rhi == rhi)
            return pins + i;
    return 0;
}

static struct pin *pin_rhi(uint64_t rhi)
{
    struct pin *room = find_pin(0);
    if (!room) {
        diag_overflow++;
        return 0;
    }
    int32_t *refs = (int32_t *)(uintptr_t)(rhi + 8);
    int32_t n = __atomic_load_n(refs, __ATOMIC_RELAXED);
    for (unsigned tries = 0; tries < PBZ_CAS_TRIES; tries++) {
        if (n < 1 || n > 64)
            return 0;
        if (__atomic_compare_exchange_n(refs, &n, n + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            room->rhi = rhi;
            room->until = 0;
            room->submitted = 0;
            room->last_ref = 0;
            room->descriptor = 0;
            return room;
        }
        if (diag_cas_retry < 0xffffu)
            diag_cas_retry++;
    }
    return 0;
}

/* Release an extra reference once the GPU no longer needs this resource.
 * Never decrement refcount 1 -> 0: UE5's FRHIResource destructor is not called here. */
static int unpin_rhi(struct pin *p)
{
    if (!p || !p->rhi)
        return 0;
    int32_t *refs = (int32_t *)(uintptr_t)(p->rhi + 8);
    int32_t n = __atomic_load_n(refs, __ATOMIC_RELAXED);
    for (unsigned tries = 0; tries < PBZ_CAS_TRIES; tries++) {
        if (n <= 1) {
            if (!p->last_ref) {
                p->last_ref = 1;
                diag_last_held++;
            }
            return 0;
        }
        if (__atomic_compare_exchange_n(refs, &n, n - 1, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
            *p = (struct pin){0};
            return 1;
        }
        if (diag_cas_retry < 0xffffu)
            diag_cas_retry++;
    }
    return 0;
}

static int pending(uint32_t mark)
{
    return (int32_t)(mark - completed) > 0;
}

/* These are the same markers that stage_emit_end writes after all passes.
 * Both the slot written by this frame and any previous slot read by its resolve stay protected. */
static struct { uint32_t mark; int active; } slots[2][3];

void pbz_retire(uint32_t done)
{
    completed = done;
    for (unsigned s = 0; s < 2; s++)
        for (unsigned k = 0; k < 3; k++)
            if (slots[s][k].active && !pending(slots[s][k].mark))
                slots[s][k].active = 0;
    for (unsigned i = 0; i < PBZ_PIN_CAP; i++) {
        struct pin *p = &pins[i];
        if (!p->rhi || (p->submitted && pending(p->until)))
            continue;
        p->submitted = 0;
        (void)unpin_rhi(p);
    }
    pair[0] = pair[1] = 0;
    sync_pin_diag(last_apply);
}

void pbz_finish_flip(void)
{
    for (unsigned i = 0; i < PBZ_PIN_CAP; i++) {
        struct pin *p = &pins[i];
        if (!p->rhi || p->submitted)
            continue;
        (void)unpin_rhi(p);
    }
    pair[0] = pair[1] = 0;
    view = 0;
    sync_pin_diag(last_apply);
}

int pbz_set_available(uint32_t set)
{
    if (set > 1)
        return 0;
    for (unsigned i = 0; i < 3; i++)
        if (slots[set][i].active && pending(slots[set][i].mark))
            return 0;
    return 1;
}

int pbz_snapshot_ready(const struct ng_apply *a, const uint32_t staged[16], uint32_t set, uint32_t slot)
{
    if (!pair[0] || !pair[1] || !view || set > 1 || slot >= 3)
        return 0;
    if (slots[set][slot].active && pending(slots[set][slot].mark))
        return 0;
    uint32_t words[16];
    if (!ng_apply_words(a, words))
        return 0;
    for (unsigned i = 0; i < 16; i++)
        if (words[i] != staged[i])
            return 0;
    return 1;
}

void pbz_submitted(uint32_t set, uint32_t slot, uint32_t prev_slot)
{
    if (set > 1 || slot >= 3 || !pair[0] || !pair[1])
        return;
    const uint32_t mark = g->show_flips + mix_base + 1;
    last_snapshot_flip = g->flips;
    has_snapshot_flip = 1;
    slots[set][slot].mark = mark;
    slots[set][slot].active = 1;
    if (prev_slot < 3 && prev_slot != slot) {
        slots[set][prev_slot].mark = mark;
        slots[set][prev_slot].active = 1;
    }
    for (unsigned i = 0; i < 2; i++) {
        pair[i]->until = mark;
        pair[i]->submitted = 1;
        pair[i]->last_ref = 0;
    }
    sync_pin_diag(last_apply);
}

uint32_t pbz_view_rect(void)
{
    return view;
}

/* extract status codes stored in ng_apply.pbz_diag (b0..7 depth, b8..15 motion):
 * 0=not run, 1=ok, 2=rdg ptr_ok fail, 3=rhi ptr_ok fail, 4=no T#, 5=bad base, 6=bad dims, 7=bad fmt, 8=no vq, 9=pin refused, 10=unstable or missing pair */
static int extract(uint64_t rdg, uint32_t want_fmt, uint32_t out[8], struct pin **hold, int *newly_pinned,
                   uint8_t *why_out, uint16_t *fmt_out, uint32_t *dim_out)
{
    *hold = 0;
    *newly_pinned = 0;
    if (!g->fn_virtual_query) {
        *why_out = 8u;
        return 0;
    }
    if (!ptr_ok(rdg, 64, 1)) {
        *why_out = 2u;
        return 0;
    }
    const uint8_t *t = (const uint8_t *)(uintptr_t)rdg;
    const uint64_t rhi = *(const volatile uint64_t *)(t + 0x10);
    if (!ptr_ok(rhi, 512, 3)) {
        *why_out = 3u;
        return 0;
    }
    *hold = find_pin(rhi);
    const volatile uint32_t *u32 = (const volatile uint32_t *)(uintptr_t)rhi;
    uint8_t best_why = 4u;
    uint16_t best_fmt = 0u;
    uint32_t best_dim = 0u;
    const unsigned hint = *hold ? (*hold)->descriptor : 0;
    for (unsigned cursor = hint ? 14 : 16; cursor + 8 <= 128; cursor += 2) {
        const unsigned dw = cursor == 14 ? hint : cursor;
        if (cursor == hint)
            continue;
        const volatile uint32_t *d = u32 + dw;
        const uint32_t type_word = d[3];
        const uint32_t tp = type_word >> 28;
        if (tp != 9u && tp != 10u)
            continue;
        const uint32_t address = d[0], format = d[1], size = d[2];
        const uint64_t base_a = ((uint64_t)address << 8) | ((uint64_t)(format & 0xffu) << 40);
        const uint32_t width = (((size & 0xfffu) << 2) | (format >> 30)) + 1u;
        const uint32_t height = ((size >> 14) & 0x3fffu) + 1u;
        const uint32_t fmt = (format >> 20) & 0x1ffu;
        if ((base_a & 0xfffull) || base_a < 0x1000000000ull || base_a >= 0x20000000000ull) {
            if (best_why < 5u)
                best_why = 5u;
            continue;
        }
        if (width < 1280u || width > 2816u || height < 720u || height > (want_fmt == 36u ? 1586u : 1584u)) {
            if (best_why < 6u) {
                best_why = 6u;
                best_fmt = (uint16_t)fmt;
                best_dim = (width << 16) | (height & 0xffffu);
            }
            continue;
        }
        if (fmt != want_fmt) {
            if (best_why < 7u) {
                best_why = 7u;
                best_fmt = (uint16_t)fmt;
                best_dim = (width << 16) | (height & 0xffffu);
            }
            continue;
        }
        /* Never touch a reference count until we have identified the resource.
         * Check again after acquisition, before making its descriptor visible. */
        if (!*hold) {
            *hold = pin_rhi(rhi);
            if (!*hold) {
                *why_out = 9u;
                return 0;
            }
            *newly_pinned = 1;
        }
        for (int i = 0; i < 8; i++)
            out[i] = d[i];
        if (out[0] != address || out[1] != format || out[2] != size || out[3] != type_word ||
            *(const volatile uint64_t *)(t + 0x10) != rhi) {
            *why_out = 10u;
            return 0;
        }
        (*hold)->descriptor = dw;
        *why_out = 1u;
        *fmt_out = (uint16_t)fmt;
        *dim_out = (width << 16) | (height & 0xffffu);
        return 1;
    }
    *why_out = best_why;
    if (best_fmt)
        *fmt_out = best_fmt;
    if (best_dim)
        *dim_out = best_dim;
    return 0;
}

/* 1 = this game uses the PBZ direct hook (the core's snapshot must go into the game's DCB at the flip, because the
 * TSR wrapper call site has no GTA VI-style render-thread context) */
int pbz_direct_mode(void)
{
    return direct_seen;
}

/* Copy the producer's data only once per flip, before pacing can yield to
 * another frame. Neither generator ever rereads the producer's ViewRect. */
void pbz_apply_extract(struct ng_apply *a)
{
    if (!a || a->magic != NG_APPLY_MAGIC || !a->pbz_direct)
        return;
    direct_seen = 1;
    last_apply = a;
    pair[0] = pair[1] = 0;
    view = 0;
    struct pin *depth = 0, *motion = 0;
    int depth_new = 0, motion_new = 0;
    uint32_t words[16], dd = 0, md = 0;
    uint16_t fmt = 0;
    uint8_t dw = 10, mw = 0;
    const uint32_t epoch = __atomic_load_n(&a->pbz_epoch, __ATOMIC_ACQUIRE);
    const uint32_t vr = __atomic_load_n(&a->pbz_view, __ATOMIC_RELAXED);
    const uint64_t d = __atomic_load_n(&a->object[NG_APPLY_DEPTH], __ATOMIC_RELAXED);
    const uint64_t m = __atomic_load_n(&a->object[NG_APPLY_MOTION], __ATOMIC_RELAXED);
    const uint32_t h0 = __atomic_load_n(&a->pbz_hits[0], __ATOMIC_RELAXED);
    const uint32_t h1 = __atomic_load_n(&a->pbz_hits[1], __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const int fresh = !(epoch & 1) && epoch != last_epoch;
    int ok = fresh && !g->stop && g->copy == NG_COPY_SHOWING && h0 == 1 && h1 == 1 &&
             __atomic_load_n(&a->pbz_epoch, __ATOMIC_RELAXED) == epoch &&
             extract(d, 29u, words + 8, &depth, &depth_new, &dw, &fmt, &dd) &&
             extract(m, 36u, words, &motion, &motion_new, &mw, &fmt, &md);
    if (ok && (depth == motion || !words[0] || !words[8] || md != dd + 2u ||
               (a->fn_after && (!vr || (vr >> 16) < 640u || (vr & 0xffffu) < 360u ||
                                (vr >> 16) > (dd >> 16) || (vr & 0xffffu) > (dd & 0xffffu))))) {
        ok = 0;
        mw = 6;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&a->pbz_epoch, __ATOMIC_RELAXED) != epoch) {
        ok = 0;
        dw = mw = 10;
    }
    if (!ok) {
        if (depth && depth_new)
            (void)unpin_rhi(depth);
        if (motion && motion_new && motion != depth)
            (void)unpin_rhi(motion);
    }

    a->seq++;
    a->words_at[NG_APPLY_DEPTH] = a->words_at[NG_APPLY_MOTION] = 0;
    a->cut = ok && (!continuous || (uint32_t)(epoch - last_epoch) != 2u ||
                    (has_snapshot_flip && g->flips != last_snapshot_flip + 1));
    if (fresh) {
        a->calls += (uint32_t)(epoch - last_epoch) / 2u;
        last_epoch = epoch;
    }
    continuous = ok;
    if (ok) {
        for (unsigned i = 0; i < 8; i++) {
            a->words[NG_APPLY_MOTION][i] = words[i];
            a->words[NG_APPLY_DEPTH][i] = words[i + 8];
        }
        pair[0] = depth;
        pair[1] = motion;
        view = vr;
        a->cuts += a->cut;
        a->words_at[NG_APPLY_MOTION] = (uintptr_t)&a->words[NG_APPLY_MOTION][0];
        a->words_at[NG_APPLY_DEPTH] = (uintptr_t)&a->words[NG_APPLY_DEPTH][0];
    } else if (a->fn_after)
        g->snap_refused++;
    a->pbz_diag = dw | ((uint32_t)mw << 8) | ((uint32_t)fmt << 16);
    a->pbz_diag_dim = md ? md : dd;
    sync_pin_diag(a);
    a->seq++;
}
