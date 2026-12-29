/* CPU execution of both MOTION UI motion passes using the project's GLSL translator.
 * The same ring is placed at tile centres with the same depth and world motion everywhere. */
#include <cassert>
#include <cstdio>
#include <vector>
#include "uimo0.cpp"

namespace glsl::pass_uimo1 { void run(Env &, int, int); }

static unsigned classify(int cx, int cy, int dx, bool pbz = true)
{
    using namespace glsl;
    using namespace glsl::pass_uimo0;
    assert(cx % 32 == 16 && cy % 32 == 16);
    NgUi params{};
    params.flags = UI_MASKS | UI_EXACT | UI_MOTION | UI_HDR | (pbz ? UI_PBZ : UI_HUD);
    params.frame = 10;
    params.maskA = 2u * MN;
    params.maskB = 0;
    params.ntimes = 1;
    params.t0 = 0.5f;
    params.render_size = ivec2(1920,1080);
    params.display_size = ivec2(3840,2160);
    params.to_render = 0.5f;
    std::vector<uint32_t> mask(UI_WORDS), state(ST_WORDS), world(1920*1080*2);
    for (size_t i = 0; i < world.size(); i += 2) {
        world[i] = packHalf2x16(vec2(-dx * params.to_render, 0.0f));
        world[i+1] = floatBitsToUint(0.125f);
    }
    auto ring = [&](uint32_t base, int x0) {
        for (int y = -12; y <= 12; ++y) {
            for (int x = -12; x <= 12; ++x) {
                int r2 = x*x + y*y;
                if (r2 >= 64 && r2 <= 144) {
                    uint32_t col = x0 + x;
                    mask[base + (cy+y)*MW + col/32] |= 1u << (col%32);
                }
            }
        }
    };
    ring(params.maskA, cx - dx);
    ring(params.maskB, cx);
    Env env{};
    env.NgSnap = world.data();
    env.NgUiBuf = mask.data();
    env.NgUiState = state.data();
    env.NgUi = &params;
    env.NgUi_size = sizeof params;
    pass_uimo0::run(env, TX, TY);
    pass_uimo1::run(env, TX, TY);
    auto tile = tile_of(ivec2(cx, cy));
    auto answer = mask[TM_OFF + 2*tile + 1];
    auto candidate = unpackHalf2x16(mask[TM_OFF + 2*tile]);
    const char *label[] = {"NONE", "STILL", "MOVING", "UNSURE"};
    assert(answer < 4);
    std::printf("B=(%d,%d), dx=%d px, candidate=%.1f, classification=%s\n",
                cx, cy, dx, candidate.x, label[answer]);
    return answer;
}
int main()
{
    using namespace glsl::pass_uimo0;
    assert(classify(1936,912,0) == TS_STILL);
    assert(classify(1936,912,64) == TS_MOVING);
    assert(classify(1936,112,64,false) == TS_STILL);
    assert(classify(1936,112,64) == TS_MOVING);
    assert(classify(1936,208,64) == TS_MOVING);
    assert(classify(400,1840,64,false) == TS_STILL);
    assert(classify(400,1840,64) == TS_MOVING);
    assert(classify(400,1680,64) == TS_MOVING);
}
