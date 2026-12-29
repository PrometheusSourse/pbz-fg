#include <cassert>
#include <cstdio>
#include <vector>
#include "snap.cpp"

namespace glsl::pass_keys { void run(Env &, int, int); }
namespace glsl::pass_write { void run(Env &, int, int); }
int main(){
    using namespace glsl;
    const int w=1280,h=720;
    pass_snap::NgMotion block{};
    block.render_size={w,h};
    block.display_size={3840,2160};
    std::vector<vec4> mot(w*h,vec4(0)), dep(w*h,vec4(0));
    std::vector<uint32_t> result(w*h*2);
    Env env{};
    env.NgMotion=&block; env.NgMotion_size=sizeof block;
    env.motion={mot.data(),w,h}; env.depth={dep.data(),w,h}; env.NgSnap=result.data();
    env.x0=w-1;env.y0=h-1;
    auto test=[&](int vw,int vh,float r,float angle,float expected){
        block.flags=pass_snap::FLAG_PBZ_POLAR;
        block.fine_size={vw,vh};
        int last=(vh-1)*w+(vw-1);
        mot[last]=vec4(r,angle,0,0);dep[last]=vec4(0.75f,0,0,0);
        pass_snap::run(env,w,h);
        vec2 v = unpackHalf2x16(result[w*h*2-2]);float z=uintBitsToFloat(result.back());
        std::printf("Rect %dx%d, radius %.0f, angle %.2f -> pixels (%.2f, %.2f), depth %.3f\n",vw,vh,r,angle,v.x,v.y,z);
        assert(glsl::abs(v.x-expected)<0.01f && glsl::abs(v.y)<0.01f && z==0.375f);
        mot[last]=dep[last]=vec4(0);
    };
    test(w,h,12,.5f,-16);
    test(w/2,h/2,12,.5f,-16);
    test(w/2,h/2,288,.5f,-384);
    test(w/2,h/2,300,.5f,0);
    test(w,h,10,1.5f,0);
    assert(!pass_snap::pbz_valid(vec2(300, .5f)));
    assert(pass_snap::pbz_valid(vec2(299, .5f)));

    // Poison slot 0. The scatters must read the current slot, including
    // on a second added frame, without a separate dilated copy.
    block.render_size = {1,1};
    block.cur = 4;
    uint32_t input[] = {0,0,0,0,packHalf2x16(vec2(.5f,0)),floatBitsToUint(.25f)};
    uint32_t keys[1] = {}, field[2] = {};
    env.x0 = env.y0 = 0;
    env.NgDil = input;
    env.NgKeys = keys;
    env.NgField = field;
    for (float t : {1.0f/3, 0.5f, 2.0f/3}) {
        keys[0] = field[0] = 0;
        block.t = t;
        pass_keys::run(env,1,1);
        pass_write::run(env,1,1);
        assert(keys[0] == floatBitsToUint(.25f)+1 && field[0] == input[4]);
    }
    puts("ok pbz_snap_test");
}
