/* Host check of the real PBZ profile, UI loader and core decisions.
 * GPU memory and shaders are represented by local buffers and a ready state. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "loader/uiscan.h"
#include "core/ui.c"
extern const struct ng_game ng_game_pbz;
static uint64_t shared[1024];
static uint8_t dummy_gpu[OFF_UI_END];
static uint8_t mask_storage[4 * BUF_WORDS];
struct ng_shared *g = (struct ng_shared *)shared;
uint8_t *gpu = dummy_gpu;
struct ng_cfg cfg;
uint32_t shown_w = 3840, shown_h = 2160;
const struct ngs_header *shader;
static int direct = 1;
int pbz_direct_mode(void) { return direct; }
uint32_t hdr_format(void) { return NG_FMT_RGB10A2; }
void post_hud_answer(uint32_t word, uint32_t frame) { (void)word; (void)frame; }
void flush(const void *p, uint64_t n) { (void)p; (void)n; }
void copy(void *dst, const void *src, uint64_t n) { memcpy(dst,src,n); }
#define DUMMY_BLOB(name) const uint8_t ng_motion_ui_##name[1]={0}, ng_motion_ui_##name##_end[1]={0}
DUMMY_BLOB(mask); DUMMY_BLOB(check); DUMMY_BLOB(hud0);
DUMMY_BLOB(hud1); DUMMY_BLOB(motion0); DUMMY_BLOB(motion1);
static int store_ui(pid_t pid, uint64_t address, const void *p, size_t n)
{
    (void)pid;
    assert(address == 0 && n == sizeof(struct ng_ui));
    memcpy(block_ui(), p, n);
    return 0;
}
int main(void)
{
    cfg.ui_masks = 1;
    set_up = fit = 1;
    buf = mask_storage;
    int loader = ng_ui_begin(&ng_game_pbz, 0, 0, store_ui);
    int fsr3 = ui_fsr3_start();
    printf("PBZ ui_bytes=%u ui_masks=1 loader=%d FSR3 mask path=%d\n", ng_game_pbz.ui_bytes,loader,fsr3);
    assert(!loader && fsr3);
    struct ui_masks m = {0};
    for (int i=1;i<=2;i++) {
        g->flips = i;
        ui_frame(0,0,1,1,0,2720,1532,0,0,NULL,0);
        if (i == 1)
            assert(!ui_masks_now(&m));
    }
    int masks = ui_masks_now(&m);
    printf("PBZ 4K after two ui_frame calls: masks=%d exact=%d motion=%d FSR3 mask path=%d\n",masks,m.exact,m.motion,ui_fsr3_start());
    assert(masks && m.exact && m.motion && ui_fsr3_start());
    assert((m.flags & (UI_PBZ | UI_PBZ_CUT)) == (UI_PBZ | UI_PBZ_CUT));
    ui_rest();
    g->flips++;
    ui_frame(0,0,1,1,0,2720,1532,0,0,NULL,0);
    assert(!ui_masks_now(&m));
    shown_w = 1920;
    assert(!ui_fsr3_start());
    shown_w = 3840;
    cfg.ui_masks = 0;
    assert(!ui_fsr3_start());
    cfg.ui_masks = 1;
    direct = 0;
    assert(!ui_fsr3_start());
    struct ng_game control = ng_game_pbz;
    control.ui_bytes = 1; /* Only the presence of the generic UI layer changes. */
    loader = ng_ui_begin(&control, 0, 0, store_ui);
    printf("Control with generic layer: loader=%d FSR3 mask path=%d\n",loader,ui_fsr3_start());
    assert(loader && ui_fsr3_start());
    cfg.ui_masks = 0;
    assert(!ui_fsr3_start());
    puts("ok pbz_ui_test");
    return 0;
}
