# Source & Build Guide (`0.4.2-pbz-dev`)

This tree is the Phantom Blade Zero (`PPSA34579`, `01.304.642`) fork of FrameGen NextGeneration (FGNG), with the GTA VI game profile and patch/gametab tables removed and the host test suite restored for PBZ and shared components.

## PBZ-specific components

| Path | Role |
|---|---|
| `games/pbz/game.c`, `games/pbz/game.h`, `common/ng_game.h` | PBZ profile (`PPSA34579` `01.304.642`) and `.direct` TSR/CVar/branch offsets |
| `common/ng_apply.h` | Shared apply block, `ng_pbz_begin` / `ng_pbz_end` epoch protocol, and `pbz_pins_*` diagnostics union |
| `core/pbzapplystub.c`, `core/pbzcap.c` | Freestanding x86-64 TSR entry stub (`ViewRect` + temporary MotionBlur parameter lock) and `CreateTexture` capture stubs (`+2` velocity height pool guard) |
| `core/pbz.c` | Flip-thread T# extraction, validation (`+2` invariant, DRS `ViewRect`), GPU slot/prev-slot lifetime tracking, and 32-entry RHI refcount pin table (with last-ref retention) |
| `core/motion.c`, `core/fsr3.c`, `core/show.c`, `core/ui.c`, `core/post.c` | In-emit barriered PBZ `SH_SNAP` / `S_PREP` submission, direct-slot MOTION scatter (no separate `dil` or GTA Guard buffers), 4K backbuffer-alpha UI masks, `UI_PBZ_CUT` dispatch |
| `shaders/common/pbz_motion.glsl`, `shaders/motion/*`, `shaders/fsr3/*`, `shaders/post/sharpen.comp` | Shared polar vector decode/validation, DRS resampling, PBZ alpha UI fallbacks in both resolves, 8×8 luminance cut heuristic, alpha-aware HDR RCAS |
| `switches/pbz.def`, `tools/gen_webui.py`, `web/index.html`, `loader/preset.c` | 18-setting PBZ first-run template and PBZ Web UI |
| `loader/inject.c`, `loader/life.c`, `loader/main.c` | Direct hook + CVar rollback, removal of shared `libSceVideoOut.sprx` patching and unsafe `raw_running` writes, `pbz_pins=` status reporting |
| `tests/host/pbz_*.c`, `tests/host/pbz_*.cpp` | Synthetic PBZ host regressions covering epoch/pin/slot safety, UI/mask state machine, polar decode, DRS/`+2`, and CPU-translated `snap`/`scatter`/`uimotion`/`uihud`/`fi_mv_prep`/`resolve`/`fi_resolve` shaders |

## Host checks (PC / macOS / Linux, no PS5 SDK needed)

Requires a C/C++ compiler (`cc`, `c++`), `python3`, LLVM/LLD (`clang`, `ld.lld`, `llvm-objcopy`), `glslangValidator`, `spirv-opt`, and `spirv-val` (optional: Python `opencv-python` for `qr_decode.py`):

```sh
make gen               # regenerate docs/SWITCHES.md and ng_switches.glsl
make test              # shared + PBZ host tests (release and debug)
make test-pbz          # PBZ pipeline, UI, and translated shader tests
make check-core        # freestanding x86-64 core + all 8 stubs (size + placeholder checks)
make check-spirv       # compile and validate all 110 shader passes to SPIR-V
```

## Full PS5 payload build

Requires `PSBC_DIR` (built `opengnm-psbc`, see [docs/TOOLCHAIN.md](docs/TOOLCHAIN.md)) and `PS5_PAYLOAD_SDK` (`ps5-payload-dev/sdk`, including `prospero-clang`):

```sh
export PS5_PAYLOAD_SDK=<path to ps5-payload-sdk>
export PSBC_DIR=<path to built opengnm-psbc>
export PATH=<path to LLVM/bin>:$PATH
make shaders core loader check-release
```

Outputs:
- `build/release/ps5-fg-ng.elf` — release payload (verified by `make check-release` to contain no debug strings or debug pause assets)
- `build/debug/ps5-fg-ng.elf` — debug payload

Note: Host tests validate protocol logic, C/C++ memory/layout invariants, freestanding stub constraints, and CPU-translated shaders with synthetic inputs; they do not replace runtime validation on PS5 hardware.
