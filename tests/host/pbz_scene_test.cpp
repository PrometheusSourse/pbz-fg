/* Exercise the PBZ branch of UI_CHECK. Only lane zero writes its decision. */
#include <cassert>
#include <cstdio>
#include <vector>
#include "glsl.hpp"
namespace glsl {
inline vec4 unpackUnorm4x8(uint word)
{
    return vec4(float(word & 255u), float((word >> 8) & 255u),
                float((word >> 16) & 255u), float(word >> 24)) / 255.0f;
}
}
#define gl_LocalInvocationIndex 0u
#define gl_WorkGroupID uvec3(0, 0, 0)
#include "check.cpp"

int main()
{
    using namespace glsl;
    using namespace glsl::pass_check;
    NgUi params{};
    params.display_size = ivec2(8, 8);
    params.flags = UI_PBZ | UI_PBZ_CUT;
    std::vector<vec4> a(64, vec4(0)), b(64, vec4(0));
    std::vector<uint> words(UI_WORDS, 0u);
    Env env{};
    env.older = {a.data(), 8, 8};
    env.newer = {b.data(), 8, 8};
    env.NgUi = &params;
    env.NgUi_size = sizeof params;
    env.NgUiBuf = words.data();
    auto check = [&](unsigned expected) {
        run(env, 1, 1);
        assert(words[SAMP_OFF] == expected);
    };
    check(0); // stationary
    for (int i = 0; i < 47; ++i)
        b[i] = vec4(1, 1, 1, 0);
    check(0); // localized change
    b[47] = vec4(1, 1, 1, 0);
    check(1); // widespread change
    b[47].w = 1;
    check(0); // ignore UI, overwrite the old decision
    puts("ok pbz_scene_test");
}
