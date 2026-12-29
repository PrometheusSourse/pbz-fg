# Phantom Blade Zero — PBZ-FG (`0.4.2-pbz-dev`)

Frame Generation for **Phantom Blade Zero** (`PPSA34579`, `01.304.642`) on PS5, built on Swordpdf's [FrameGen NextGeneration (FGNG)](https://github.com/Swordpdf/ps5-fgng).

> **Build status:** This branch (`fix/pbz-frame-pipeline`, version `0.4.2-pbz-dev`) has been verified with host unit tests, CPU-translated shader tests, freestanding x86-64 core/stub compilation checks, SPIR-V validation (`110` shader passes), and live runtime testing on a **Base PS5 (`CFI-1008A`), FW `14.42`** (Quality mode, 4K HDR, MOTION `30 → 60`: `game_fps=30.1 → shown_fps=60.1`, `pbz_extract=depth:ok motion:ok`, `pbz_pins=active 2/32 peak 2 overflow 0`, `cuts_seen=28`, clean exit). FSR3 live switching, 120 Hz modes, and PS5 Pro remain untested on hardware.

## Supported target & real capabilities

- **Game:** Phantom Blade Zero `PPSA34579`, content version **`01.304.642` only** (other versions are not supported and fail closed on byte/signature verification).
- **Generators:** **MOTION** (`generator=0`, default) and **FSR3** (`generator=1`).
- **Frame-rate modes (`mode`):**
  - `0` — `30 → 60` (default)
  - `1` — `40 → 120` (requires 120 Hz output)
  - `2` — `60 → 120` (requires 120 Hz output and sufficient GPU headroom)
  - `3` — `Unlocked` (no added frames; frame-step unlock only)
  - Mode changes take effect on the **next game start**. 120 Hz output uses the standard `sceVideoOutConfigureOutput` request (no shared system-library patching).
- **UI & settings:** Built-in PBZ Web UI (`http://<console-ip>:8111/`) + QR card (`web_qr=1`) + `/data/ps5-fg-ng/settings.txt` (18 PBZ-relevant settings from `switches/pbz.def`; legacy FGNG `settings.txt` files are still parsed and migrated). There is **no** in-game pause-menu `FGNG Settings` tab on PBZ.

## Key changes in `0.4.2-pbz-dev`

- **Synchronized TSR frame pipeline (`core/pbz.c`, `core/pbzapplystub.c`, `core/show.c`, `core/motion.c`, `core/fsr3.c`):**
  - Single-producer epoch protocol (`ng_pbz_begin` / `ng_pbz_end`) separates render-thread capture from flip-thread extraction, rejecting stale, odd-epoch, partial, or mid-extract overwritten pairs.
  - PBZ never invokes the generic GTA VI render-context callback. `SH_SNAP` (MOTION) and `S_PREP` (FSR3) are planned only when the selected generator runs and emitted inside `motion_emit` / `fsr3_emit` after `stage_emit_begin`'s EOP barrier and before the generator passes' barrier.
  - Validates T# descriptors, formats (`29` depth / `36` motion), `motion_h == depth_h + 2` pool-guard invariant, DRS `ViewRect` bounds (`640×360` up to texture dimensions), and both current-slot and previous-slot (`prev` / `dmPrev`) GPU completion markers before slot reuse.
- **Bounded RHI resource pinning & diagnostics (`core/pbz.c`, `common/ng_apply.h`, `loader/main.c`):**
  - Acquires an extra UE5 `FRHIResource` refcount (bounded CAS retry loop, 32-entry pin table) until the GPU completion marker passes, then releases it. Unsubmitted pins are released immediately at the end of the flip.
  - **Last-reference safety:** Never decrements `refcount == 1 -> 0` (no unverified UE5 destructor call). Exhaustion fails closed; `status.txt` reports `pbz_pins=active X/32 peak Y last_ref_held Z overflow N last_ref_events M cas_retries K`.
- **Shared polar motion decode, UI masks & safe fallbacks (`shaders/common/pbz_motion.glsl`, `shaders/motion/`, `shaders/fsr3/`):**
  - Shared `pbz_valid` / `pbz_motion` decoding across MOTION and FSR3; out-of-range raw depth or polar vectors are rejected and counted in FSR3's corruption detector.
  - Enables `r.Slate.UIAlphaMaskForFG = 1` for 4K backbuffer alpha UI masks and moving-prompt tracking on **both** MOTION and FSR3; disables GTA VI hardcoded minimap/compass zones; falls back to backbuffer-alpha UI protection in **both** `motion/resolve.comp` and `fsr3/fi_resolve.comp` when `ui_masks=0` or warming up; alpha-aware HDR sharpening.
  - **Scene-cut heuristic:** When `scenes=0` and 4K UI masks are active, `UI_CHECK` runs a conservative 8×8 luminance grid check (threshold `48/64` non-UI points) to suppress interpolation across abrupt cuts. **Limitation:** this is a luminance heuristic, **not** UE5's real `bCameraCut` flag — cuts with similar brightness or heavily UI-covered screens will not trigger it, and sudden full-screen flashes can trigger a single-frame fallback.
- **Lower MOTION work-memory footprint:** PBZ MOTION scatters directly from the active snapshot slot without allocating the separate dilation buffer or GTA Character Guard buffer (calculated ~48 MiB reduction at `2720×1532`; not yet measured on PS5 hardware).
- **Hardened loader & safer defaults (`loader/inject.c`, `loader/life.c`, `loader/main.c`):**
  - Removed shared `libSceVideoOut.sprx` patching and startup GOT diagnostic loops; disabled unsafe running-process raw memory writes (`raw_running`); added rollback on partial patch/CVar failure; removed legacy pre-int3 wait on fresh installs without a running game.

## Known limitations

- **Only `PPSA34579` `01.304.642`** is profiled. Do not use on other patches without re-verifying all offsets.
- **Limited hardware test coverage** for `0.4.2-pbz-dev`: verified on Base PS5 (`CFI-1008A`) FW `14.42` in Quality 4K HDR MOTION `30 → 60`; FSR3, 120 Hz / VRR, and PS5 Pro remain untested.
- **Live web-UI writes on firmwares where debugger write is blocked (e.g. FW `14.42`):** Because unsafe running-process raw writes (`raw_running`) are disabled, settings edited in the web UI while the game is already running are saved to `settings.txt` and take effect on the next game start rather than hot-patching the running process.
- **RHI last-reference retention:** If UE5 drops all of its own references to a captured texture while NG still holds a pin, NG keeps `refcount == 1` rather than guessing a destructor address. Check `pbz_pins=` in `status.txt` (`last_ref_held` / `overflow`).
- **Camera-cut detection:** Uses the 8×8 luminance heuristic (`scenes=0`, 4K `ui_masks=1`) plus producer epoch-gap detection; real `bCameraCut` is not read.
- **Display resolution for exact UI masks:** `ui_masks=1` requires 4K (`3840×2160`) display buffers; otherwise both resolves fall back to backbuffer-alpha UI protection.

## Settings (`/data/ps5-fg-ng/settings.txt`)

On first run the loader creates `/data/ps5-fg-ng/settings.txt` with commented PBZ defaults (`switches/pbz.def`, 18 parameters). Key options:

- `enabled=1` — frame generation on (`1`) or off (`0`)
- `mode=0` — `0` (`30 → 60`), `1` (`40 → 120`), `2` (`60 → 120`), `3` (`Unlocked`); applies on next start
- `generator=0` — `0` (`MOTION`, default), `1` (`FSR3`)
- `hdr=1` — `1` (10-bit, PBZ default), `0` (auto), `2` (8-bit)
- `ui_masks=1` — 4K backbuffer alpha UI masks + moving-prompt tracking (`0` falls back to per-pixel alpha hold)
- `scenes=0` — `0` (`REAL`, includes 8×8 luminance cut heuristic with 4K masks), `1` (`BLEND`), `2` (`MIXED`)
- `pace_grid=2` — `2` (lowest 30→60 flip-queue delay, default), `1` (extra 16.7 ms cushion), `0` (queue limit only)
- `force_120hz=1` — `0` (system answer only), `1` (display measure), `2` (force 120 Hz); applies on next start
- `web=1`, `web_qr=1`, `report=1`, `fps_counter=0`, `counter_box=50`, `sharpen=0`, `color=0`, `anti_lag=0`, `queue=2`, `auto_launch=1`

## Building & testing

See [SOURCE.md](SOURCE.md) and [docs/TOOLCHAIN.md](docs/TOOLCHAIN.md) for toolchain setup.

```sh
# Host tests (no PS5 SDK or PSBC required):
make test              # all shared + PBZ host tests (release & debug)
make test-pbz          # PBZ frame pipeline, UI, and translated shader tests
make check-core        # freestanding x86-64 core + all 8 stubs (release & debug)
make check-spirv       # compile & validate all 110 GLSL->SPIR-V shader passes

# Full PS5 console payload (requires PSBC_DIR and PS5_PAYLOAD_SDK):
make shaders core loader check-release
# Output: build/release/ps5-fg-ng.elf (and build/debug/ps5-fg-ng.elf)
```

## Rollback path

If anything misbehaves on the console:

1. **Stop the resident loader cleanly:** create `/data/ps5-fg-ng/stop` (via FTP/file manager) or reboot the console.
2. **Skip one game launch:** set `auto_launch=0` in `/data/ps5-fg-ng/settings.txt`.
3. **Bypass PBZ direct hooks or CVars for isolation:** create `/data/ps5-fg-ng/pbz-no-direct` or `/data/ps5-fg-ng/pbz-no-cvars`.
4. **Reset settings or revert ELF:** remove `/data/ps5-fg-ng/settings.txt` (it is regenerated cleanly) and send the previous known-good release ELF instead.

## PS5 Verification Checklist

Before treating a console build as release-ready, verify on actual PS5 hardware (`PPSA34579` `01.304.642`):

- [x] Clean launch in Quality mode (`hdr=1`, `generator=0` MOTION, `mode=0` 30→60): verified on Base PS5 FW `14.42` (`game_fps=30.1 → shown_fps=60.1`, `pbz_extract=depth:ok motion:ok`, `pbz_pins=active 2/32 peak 2 last_ref_held 0 overflow 0`, clean exit).
- [ ] Switch live between `generator=0` (MOTION) and `generator=1` (FSR3) several times; confirm clean drain with no GPU hang or corrupted frame.
- [ ] Test DRS transitions (combat / heavy areas) and pause/resume (`enabled=0` → `1`) and game menus; verify no stale-frame warp or hang.
- [ ] Verify HUD & floating prompts with `ui_masks=1` AND safe alpha fallback with `ui_masks=0` on both MOTION and FSR3.
- [ ] Verify HDR sharpening (`sharpen=40`) does not halo HUD text (`alpha=1`).
- [x] Verify scene cuts (`scenes=0`, `cuts_seen=28`) and confirm `report.zip` + `status-prev.txt` capture `pbz_pins=` cleanly on exit.
- [ ] Verify PBZ Web UI (`http://<console-ip>:8111/`) on phone and desktop (auth gate, live toggle, `status.txt` / `report.zip` download).
- [ ] On a 120 Hz display, verify `mode=1` (`40 → 120`) and `mode=2` (`60 → 120`) apply on next start without touching system libraries.

## Credits & License

Built on [Swordpdf/ps5-fgng](https://github.com/Swordpdf/ps5-fgng). See [CREDITS.md](CREDITS.md) and [LICENSE](LICENSE). No game files, firmware, or proprietary assets are included.
