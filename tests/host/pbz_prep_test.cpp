/* Host shader verification for shaders/fsr3/fi_mv_prep.comp in PBZ mode:
 * DRS ViewRect resampling, +2 motion pool-guard height, polar decoding, and invalid vector/depth counting. */
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include "glsl.hpp"

namespace glsl {
inline void barrier() {}
struct PrepEnv {
    const void *Fsr3Block;
    size_t Fsr3Block_size;
    uvec2 *Snap;
    uint32_t *Keys, *Tags;
    sampler2D motion_tex, depth_tex;
    image2D dmOut, lvl1a, lvl1b;
    int x0, y0;
};
inline void pbz_store_f(const image2D &im, ivec2 p, vec4 v)
{
    if (p.x < 0 || p.y < 0 || p.x >= im.w || p.y >= im.h)
        return;
    reinterpret_cast<vec4 *>(im.bytes)[(size_t)p.y * (size_t)im.w + (size_t)p.x] = v;
}
}

#define shared
#define gl_LocalInvocationIndex 0u
#define Env PrepEnv
#define imageStore pbz_store_f
#include "fsr3_prep.cpp"
#undef imageStore
#undef Env
#undef gl_LocalInvocationIndex
#undef shared

int main(void)
{
    using namespace glsl;
    using namespace glsl::pass_fsr3_prep;

    const int dw = 1920, dh = 1080, mh = 1082;
    const int vw = 1600, vh = 900; /* DRS active ViewRect inside 1920x1080 depth / 1920x1082 motion */
    std::vector<vec4> mot((size_t)dw * mh, vec4(0.0f));
    std::vector<vec4> dep((size_t)dw * dh, vec4(0.0f));
    /* Poison rows 1080..1081 (+2 pool guard) and outside ViewRect to prove they are never sampled. */
    for (int y = 0; y < mh; ++y)
        for (int x = 0; x < dw; ++x)
            if (x >= vw || y >= vh)
                mot[(size_t)y * dw + x] = vec4(999.0f, 9.0f, 0.0f, 0.0f);
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x)
            if (x >= vw || y >= vh)
                dep[(size_t)y * dw + x] = vec4(9.0f, 0.0f, 0.0f, 0.0f);

    /* Inside ViewRect: valid polar vector r=12 (48 4K px), angle=0.5 -> (-48, 0), raw depth 0.5 -> scaled 0.25. */
    for (int y = 0; y < vh; ++y) {
        for (int x = 0; x < vw; ++x) {
            mot[(size_t)y * dw + x] = vec4(12.0f, 0.5f, 0.0f, 0.0f);
            dep[(size_t)y * dw + x] = vec4(0.5f, 0.0f, 0.0f, 0.0f);
        }
    }

    std::vector<vec4> dm((size_t)MW * MH, vec4(0.0f));
    std::vector<vec4> lvl1a((size_t)MW * MH, vec4(0.0f)), lvl1b((size_t)MW * MH, vec4(0.0f));
    std::vector<uint> keys((size_t)MW * MH * 2, 0u);
    std::vector<uint> tags(256, 0u);

    Fsr3Block pc{};
    pc.flags = 1073741824u; /* F_PBZ_POLAR */
    pc.seq = 10u;
    pc.rw = (uint)vw;
    pc.rh = (uint)vh;
    pc.w = MW;
    pc.h = MH;
    pc.dir = 1u;

    PrepEnv env{};
    env.Fsr3Block = &pc;
    env.Fsr3Block_size = sizeof pc;
    env.motion_tex = { mot.data(), dw, mh };
    env.depth_tex = { dep.data(), dw, dh };
    env.dmOut = { reinterpret_cast<uint8_t *>(dm.data()), (int)MW, (int)MH };
    env.lvl1a = { reinterpret_cast<uint8_t *>(lvl1a.data()), (int)MW, (int)MH };
    env.lvl1b = { reinterpret_cast<uint8_t *>(lvl1b.data()), (int)MW, (int)MH };
    env.Keys = keys.data();
    env.Tags = tags.data();

    /* Corner cell (0,0) and far bottom-right cell (MW-1, MH-1). */
    env.x0 = 0; env.y0 = 0;
    pass_fsr3_prep::run(env, 1, 1);
    env.x0 = (int)MW - 1; env.y0 = (int)MH - 1;
    pass_fsr3_prep::run(env, (int)MW, (int)MH);

    const float expect_near = depth_to_nearness(0.25f);
    for (size_t idx : { (size_t)0, (size_t)(MH - 1) * MW + (MW - 1) }) {
        assert(std::fabs(dm[idx].x - (-48.0f)) < 0.05f);
        assert(std::fabs(dm[idx].y) < 0.05f);
        assert(std::fabs(dm[idx].z - expect_near) < 0.02f);
        assert(std::fabs(dm[idx].w - expect_near) < 0.02f);
    }
    assert(tags[12u + (11u % 3u)] == 11u);
    assert(tags[mvc_tag(11u)] == 0u);

    /* Corrupt 4-aligned cell (0,0) with invalid polar radius (r=300) and out-of-range raw depth (1.5). */
    mot[0] = vec4(300.0f, 0.5f, 0.0f, 0.0f);
    dep[0] = vec4(1.5f, 0.0f, 0.0f, 0.0f);
    env.x0 = 0; env.y0 = 0;
    pass_fsr3_prep::run(env, 1, 1);
    assert(tags[mvc_tag(11u)] == 1u);
    assert(std::isfinite(dm[0].x) && std::isfinite(dm[0].y));

    /* Corrupt cell (4,0) with negative radius and NaN depth. */
    const int qx = (int)(4.25f * (float)vw / (float)MW);
    mot[qx] = vec4(-2.0f, 0.5f, 0.0f, 0.0f);
    dep[qx] = vec4(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 0.0f);
    env.x0 = 4; env.y0 = 0;
    pass_fsr3_prep::run(env, 5, 1);
    assert(tags[mvc_tag(11u)] == 2u);
    assert(std::isfinite(dm[4].x) && std::isfinite(dm[4].y));
    std::puts("ok pbz_prep_test: fsr3 fi_mv_prep DRS/+2/polar/corruption");
    return 0;
}
