# Phantom Blade Zero — PBZ-FG v0.4.2

Frame Generation for **Phantom Blade Zero** (`PPSA34579`, `01.304.642`) on PS5, built on Swordpdf's [FrameGen NextGeneration (FGNG)](https://github.com/Swordpdf/ps5-fgng).

- **Downloads & release notes:** [Releases](https://github.com/newHeath/pbz-fg/releases)
- **Bug reports & feedback:** [Issues](https://github.com/newHeath/pbz-fg/issues)
- **Default generator:** **MOTION** (recommended), with optional **FSR3** (`generator=1`).

Tested on base PS5 (FW `5.50`) and base PS5 / PS5 Slim (FW `13.60`), Quality mode, 4K, 10-bit/HDR output. Built with updated `ps5-payload-sdk` `crt1.o` for FW `14.40` / `14.42` compatibility.

## What's new in v0.4.2

- **Exact 1.0x UE5 motion vectors:** fixed a `1.53x` display-vs-ViewRect scale mismatch and temporarily locks `MotionBlurAmount = 0.5`, `MotionBlurMax = 100.0`, and `MotionBlurTimeScale = 1.0` during TSR only — smooth camera panning, jumping, and fast combat even with in-game Motion Blur **Off**.
- **Clean HUD & 60 FPS floating prompts:** enables PBZ's built-in `r.Slate.UIAlphaMaskForFG = 1` and feeds the binary backbuffer UI alpha mask into FGNG's `uimask` + `uimotion` pipeline — crisp static HUD and smooth 60 FPS world-space prompts like `(O)` with zero hardcoded boxes.
- **Live DRS resampling & no double-dilation:** resamples UE5's Dynamic Resolution `ViewRect` per frame and skips redundant dilation in `clear.comp`.
- **Low-latency 30 → 60 pacing by default:** `pace_grid=2` is now the built-in default, cutting `first_flip_wait_ms` from ~29.5 ms down to ~8–12 ms out of the box.
- **FW 14.40 / 14.42 & ASLR safety:** rebuilt with updated `crt1.o` and runtime-patched `FRDGBuilder::CreateTexture` address in `core/pbzcap.c`.
- **Anti-Lag hook & title-screen guard:** wired PBZ's `scePadReadState` import hook and guarded `3840x2160` title/loading textures.

## Requirements

- **Game:** Phantom Blade Zero `PPSA34579`, version `01.304.642`
- **Console:** Base PS5 or PS5 Slim (PS5 Pro is currently untested — testers with `/data/ps5-fg-ng/report.zip` welcome)
- **In-game settings:** **Quality** mode, Motion Blur **Off**
- **Display:** 10-bit/HDR output (`hdr=1` is the PBZ default)
- **Payloads:** `elfldr` (port `9021`) and **ShadowMount+** (or an equivalent `/data` mount payload loaded before the game)

## Install

1. **Close Phantom Blade Zero** before sending the loader.
2. Send `pbz-fg-v0.4.2.elf` from [Releases](https://github.com/newHeath/pbz-fg/releases) to port `9021`. The loader stays resident across game starts and automatically creates `/data/ps5-fg-ng/settings.txt` with tested defaults.
3. Launch Phantom Blade Zero, set **Quality** mode and **Motion Blur Off**, and enter gameplay.

To stop the resident loader, create `/data/ps5-fg-ng/stop`. If a run ends early after a crash, delete `/data/ps5-fg-ng/state/unhealthy` before relaunching.

## Settings (optional)

The loader creates `/data/ps5-fg-ng/settings.txt` automatically on first run with tested defaults (`generator=0`, `pace_grid=2`, `hdr=1`, `anti_lag=0`). You can edit it live via FTP or a PS5 file manager if you want to customize:

- `generator=0` — **MOTION** (default, recommended). Set `generator=1` for optional **FSR3**.
- `pace_grid=2` — lowest flip-queue delay for `30 → 60` (default). Set `pace_grid=1` if you prefer an extra 16.7 ms stutter cushion.
- `fps_counter=0` — off by default. Set `1` for `R / G / T` FPS overlay, `2` for details, `3` for frame-time graph.
- `hdr=1` — 10-bit output (required, PBZ default).
- `mode=0` — `30 → 60` (default). Set `mode=1` for `40 → 120` or `mode=2` for `60 → 120` on 120 Hz displays (depends on GPU headroom).

## Reporting issues

When opening an issue, include:
- **PS5 model** (Base / Slim / Pro) and **firmware version**
- **Game version** (`01.304.642`) and **graphics mode** (Quality / Performance)
- **`/data/ps5-fg-ng/report.zip`** (written automatically when the game exits; contains `status.txt`, black box, hitches, and settings with no personal data)

## Building from source

See `SOURCE.md` for the PS5 payload SDK and shader toolchain setup. Run `make shaders loader check-release` to build `build/release/ps5-fg-ng.elf`.

## Credits & License

Built on [Swordpdf/ps5-fgng](https://github.com/Swordpdf/ps5-fgng). See `CREDITS.md` and `LICENSE`. No game files, firmware, or proprietary assets are included.
