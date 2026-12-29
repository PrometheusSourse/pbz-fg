/* Host shader verification for PBZ resolve paths:
 *  - shaders/motion/resolve.comp (NG_HDR=1): UI_PBZ_CUT, exact=0 alpha UI fallback, no GTA fixed boxes
 *  - shaders/fsr3/fi_resolve.comp (HW_HDR=1): UI_PBZ_CUT, exact=0 alpha UI fallback, exact=1 mask hold, tiny dummy masks */
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "glsl.hpp"

namespace glsl::pass_mo_resolve {
void run(Env &, int, int);
}
namespace glsl::pass_fsr3_resolve {
void run(Env &, int, int);
}

static bool near_rgb(const uint8_t *px, const glsl::vec4 &want, int tol = 8)
{
    const int r = (int)(want.x * 255.0f + 0.5f);
    const int g = (int)(want.y * 255.0f + 0.5f);
    const int b = (int)(want.z * 255.0f + 0.5f);
    return std::abs((int)px[0] - r) <= tol && std::abs((int)px[1] - g) <= tol && std::abs((int)px[2] - b) <= tol;
}

/* 1. MOTION resolve.comp (NG_HDR=1) in PBZ mode: UI_PBZ_CUT & exact=0 alpha fallback & no GTA boxes. */
static void test_motion_resolve(void)
{
    using namespace glsl;
    const int dw = 128, dh = 128;
    const int rw = 64, rh = 64;
    const vec4 colA(0.10f, 0.20f, 0.90f, 0.0f);
    const vec4 colB(0.90f, 0.20f, 0.10f, 0.0f);
    const vec4 colWorld(0.20f, 0.80f, 0.20f, 0.0f);
    const vec4 colUi(0.95f, 0.95f, 0.10f, 1.0f);

    std::vector<vec4> older((size_t)dw * dh, colA);
    std::vector<vec4> newer((size_t)dw * dh, colB);
    std::vector<uint8_t> out((size_t)dw * dh * 4, 0u);
    /* Uniform motion m = (8 display px, 0) => render motion = (4, 0). */
    std::vector<uint> snap((size_t)rw * rh * 2 * 2, 0u);
    std::vector<uint> keys((size_t)rw * rh, 1u);
    std::vector<uint> field((size_t)rw * rh * 2, 0u);
    const uint m_word = packHalf2x16(vec2(4.0f, 0.0f));
    const uint d_word = floatBitsToUint(0.25f);
    for (int i = 0; i < rw * rh; ++i) {
        snap[i * 2] = m_word;
        snap[i * 2 + 1] = d_word;
        snap[(rw * rh + i) * 2] = m_word;
        snap[(rw * rh + i) * 2 + 1] = d_word;
        field[i * 2] = m_word;
        field[i * 2 + 1] = d_word;
    }

    struct NgMotion {
        ivec2 render_size, display_size;
        float t;
        uint cur, prev, flags;
        ivec2 fine_size;
        uint fine, reach;
        ivec2 coarse_size;
        uint coarse, pad1;
    } ng{};
    ng.render_size = ivec2(rw, rh);
    ng.display_size = ivec2(dw, dh);
    ng.t = 0.25f;
    ng.cur = (uint)(rw * rh * 2);
    ng.prev = 0u;
    ng.flags = 1u | 0x40000000u; /* FLAG_PREV | FLAG_PBZ_POLAR */

    struct NgUi {
        uint flags, frame, maskB, maskA, list, ntimes;
        float t0, t1;
        ivec2 render_size;
        float to_render;
        uint snapB;
        ivec2 display_size;
        uint sampB, result;
    } ui{};
    ui.display_size = ivec2(dw, dh);
    ui.render_size = ivec2(rw, rh);
    ui.frame = 10u;

    const uint SAMP_OFF = 6u * (3840u / 32u) * 2160u;
    std::vector<uint> uibuf((size_t)SAMP_OFF + 4u, 0u);
    std::vector<uint> uist(64u, 0u);

    Env env{};
    env.NgMotion = &ng; env.NgMotion_size = sizeof ng;
    env.NgUi = &ui; env.NgUi_size = sizeof ui;
    env.older = { older.data(), dw, dh };
    env.newer = { newer.data(), dw, dh };
    env.NgSnap = snap.data();
    env.NgKeys = keys.data();
    env.NgField = field.data();
    env.dst = { out.data(), dw, dh };
    env.NgUiBuf = uibuf.data();
    env.NgUiState = uist.data();

    /* Case A: UI_PBZ_CUT set + cut decision 1 -> outputs nearer real frame (A at t=0.25, B at t=0.75). */
    ui.flags = 8192u | 16384u; /* UI_PBZ | UI_PBZ_CUT */
    uibuf[SAMP_OFF] = 1u;
    ng.t = 0.25f;
    env.x0 = 64; env.y0 = 64;
    pass_mo_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colA));
    ng.t = 0.75f;
    pass_mo_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colB));

    /* Case B: UI_PBZ_CUT clear (scenes!=0) with stale SAMP_OFF=1 -> warps instead of passthrough. */
    std::fill(older.begin(), older.end(), colA);
    std::fill(newer.begin(), newer.end(), colB);
    for (int dx = -2; dx <= 2; ++dx) {
        older[64 * dw + 68 + dx] = colWorld;
        newer[64 * dw + 60 + dx] = colWorld;
    }
    ui.flags = 8192u; /* UI_PBZ only, no UI_EXACT, no UI_PBZ_CUT */
    ng.t = 0.5f;
    pass_mo_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colWorld));

    /* Case C: pbz && !exact backbuffer alpha fallback:
     * 1) Destination pixel marked UI (alpha=1 in B at t=0.5) is held as nr (colUi). */
    newer[64 * dw + 64] = colUi;
    pass_mo_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colUi));
    newer[64 * dw + 64] = colB;

    /* 2) Source sample qA lands on UI (alpha=1) while qB is clean scene (colWorld, alpha=0):
     *    even at t=0.25 (preferring A normally), cA is rejected as UI and clean cB wins. */
    std::fill(older.begin(), older.end(), colA);
    std::fill(newer.begin(), newer.end(), colB);
    for (int dx = -1; dx <= 1; ++dx) {
        older[64 * dw + 66 + dx] = colUi;    /* qA at t=0.25 (x=66.5; keep destination x=64 clean) */
        newer[64 * dw + 58 + dx] = colWorld; /* qB at t=0.25 (x=58.5) */
    }
    ng.t = 0.25f;
    pass_mo_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colWorld));

    /* Case D: GTA minimap corner (bottom-left) with alpha=0 warps cleanly in PBZ mode. */
    const int mx = 16, my = 112;
    for (int dx = -2; dx <= 2; ++dx) {
        older[my * dw + mx + 4 + dx] = colWorld;
        newer[my * dw + mx - 4 + dx] = colWorld;
    }
    ng.t = 0.5f;
    env.x0 = mx; env.y0 = my;
    pass_mo_resolve::run(env, mx + 1, my + 1);
    assert(near_rgb(&out[(my * dw + mx) * 4], colWorld));
    std::puts("ok pbz_resolve_test: motion resolve UI_PBZ_CUT + alpha fallback");
}

/* 2. FSR3 fi_resolve.comp (HW_HDR=1) in PBZ mode: UI_PBZ_CUT, exact=0 alpha fallback, tiny dummy masks, exact=1. */
static void test_fsr3_resolve(void)
{
    using namespace glsl;
    const int dw = 128, dh = 128;
    const int mw = 1280, mh = 720;
    const vec4 colA(0.10f, 0.20f, 0.90f, 0.0f);
    const vec4 colB(0.90f, 0.20f, 0.10f, 0.0f);
    const vec4 colWorld(0.20f, 0.80f, 0.20f, 0.0f);
    const vec4 colUi(0.95f, 0.95f, 0.10f, 1.0f);

    std::vector<vec4> frameA((size_t)dw * dh, colA);
    std::vector<vec4> frameB((size_t)dw * dh, colB);
    std::vector<uint8_t> out((size_t)dw * dh * 4, 0u);
    std::vector<vec4> ofField(60 * 34, vec4(0.0f));
    const float nearness = 12.0f;
    std::vector<vec4> mvField((size_t)mw * mh, vec4(8.0f, 0.0f, nearness, 2.0f));
    std::vector<vec4> dmPrev((size_t)mw * mh, vec4(8.0f, 0.0f, nearness, nearness));
    std::vector<vec4> dmCurr((size_t)mw * mh, vec4(8.0f, 0.0f, nearness, nearness));
    std::vector<uint> tags(256, 0u);
    tags[12u + (10u % 3u)] = 10u;
    tags[12u + (9u % 3u)] = 9u;

    struct Fsr3Block {
        uint flags, level, num_levels, dir;
        float t;
        uint w, h, seq, rw, rh, pass, mask_b, mask_a, ui;
    } pc{};
    pc.w = (uint)dw; pc.h = (uint)dh;
    pc.rw = (uint)dw; pc.rh = (uint)dh;
    pc.seq = 10u;
    pc.flags = 128u | 256u | 262144u | 1048576u; /* F_10BIT | ofDisabled | F_FILL_FIX | F_B_PREPPED */

    /* Tiny 64-word dummy buffer when UI_PBZ_CUT and exact are off: proves no OOB read into masks. */
    std::vector<uint> tiny_masks(64u, 0u);

    Env env{};
    env.Fsr3Block = &pc; env.Fsr3Block_size = sizeof pc;
    env.frameA = { frameA.data(), dw, dh };
    env.frameB = { frameB.data(), dw, dh };
    env.ofField = { ofField.data(), 60, 34 };
    env.gameMvField = { mvField.data(), mw, mh };
    env.dmPrev = { dmPrev.data(), mw, mh };
    env.dmCurr = { dmCurr.data(), mw, mh };
    env.Tags = tags.data();
    env.outImg = { out.data(), dw, dh };
    env.Masks = tiny_masks.data();

    /* Case A: pbz && !exact (ui_masks=0) with tiny dummy masks:
     * 1) Clean scene warps to colWorld. */
    for (int dx = -2; dx <= 2; ++dx) {
        frameA[64 * dw + 68 + dx] = colWorld;
        frameB[64 * dw + 60 + dx] = colWorld;
    }
    pc.ui = 8192u; /* UI_PBZ only */
    pc.t = 0.5f;
    env.x0 = 64; env.y0 = 64;
    pass_fsr3_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colWorld));

    /* 2) Destination pixel marked UI by PBZ backbuffer alpha (alpha=1) -> held as near0 (colUi). */
    frameB[64 * dw + 64] = colUi;
    pass_fsr3_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colUi));
    frameB[64 * dw + 64] = colB;

    /* 3) Source sample qA lands on UI (alpha=1), qB lands on clean world (alpha=0) -> rejects cA, takes cB. */
    std::fill(frameA.begin(), frameA.end(), colA);
    std::fill(frameB.begin(), frameB.end(), colB);
    for (int dx = -1; dx <= 1; ++dx) {
        frameA[64 * dw + 66 + dx] = colUi;    /* qA at t=0.25 (x=66.5; keep destination x=64 clean) */
        frameB[64 * dw + 58 + dx] = colWorld; /* qB at t=0.25 (x=58.5) */
    }
    pc.t = 0.25f;
    pass_fsr3_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colWorld));

    /* Case B: UI_PBZ_CUT set with full masks buffer -> cut word 1 returns nearer real frame. */
    const uint UI_MN = (3840u / 32u) * 2160u;
    std::vector<uint> full_masks((size_t)(6u * UI_MN + 4u), 0u);
    full_masks[6u * UI_MN] = 1u;
    env.Masks = full_masks.data();
    pc.ui = 1u | 8192u | 16384u; /* UI_MASKS | UI_PBZ | UI_PBZ_CUT */
    pc.t = 0.25f;
    pass_fsr3_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colA));
    pc.t = 0.75f;
    pass_fsr3_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], colB));

    /* Case C: exact=1 with UI_PBZ_CUT=1 and cut word 0: masked UI pixel held as near0 even with alpha=0. */
    full_masks[6u * UI_MN] = 0u;
    pc.mask_b = 0u;
    pc.mask_a = 2u * UI_MN;
    pc.flags |= 4096u; /* F_UI_EXACT */
    full_masks[pc.mask_b + 64u * 120u + (64u >> 5)] |= 1u << (64u & 31u);
    frameB[64 * dw + 64] = vec4(0.95f, 0.95f, 0.10f, 0.0f);
    pc.t = 0.5f;
    pass_fsr3_resolve::run(env, 65, 65);
    assert(near_rgb(&out[(64 * dw + 64) * 4], vec4(0.95f, 0.95f, 0.10f, 0.0f)));
    std::puts("ok pbz_resolve_test: fsr3 fi_resolve UI_PBZ_CUT + alpha fallback + exact");
}

int main(void)
{
    test_motion_resolve();
    test_fsr3_resolve();
    return 0;
}
