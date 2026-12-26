# The renderer: what we changed

RinkSide's core (Xenia's shader translation, EDRAM, host render targets) stays. Videos, picture output, pipeline cache,
settings and upscaling are ours. Our changes to the SDK are the patches `tools/sdk/rexglue-lc-01` to `-12`, one per topic,
maintained with `lc_series.sh`; taking a new SDK version is described in `../build-and-sdk.md`.

## Checking a change

- `tools/rendertest/traces.ps1 -Capture`, then `-Replay -Tag <t> [-Scale 1|2|3]`: six scenes as GPU traces. Two replays give
  the same bytes, so this is the exact comparison. Capture at scale 1 only.
- `tools/rendertest/run.ps1 -Tag <t> [-Scale] [-Perf] [-FreshCache]`: a scripted CPU match, pictures and frame times. Two live
  runs never draw the same picture.
- `tools/rendertest/compare.py set|check|pair`: PSNR, SSIM, finds green, black and single-coloured pictures.

## How it works now

- **Pipelines:** the driver's cache is kept on disk (`<cache>/shaders/local/*.vkcache`), all stored pipelines are prepared at
  the start, and `shader_seed/` beside the program serves a fresh installation. It holds the game's shader code and is never
  committed. New pipelines from a run: `tools/lc/merge_seed.py <cache>/shaders/shareable`. Log `[vk-pipeline]`.
- **Pacing:** V-Sync picks the present mode (FIFO or immediate), one draw per game frame, one timer. Log `[present-pace]`.
- **Videos:** libavcodec in the process, one decoder per instance, with the alpha stream. Log `[vp6]`, dump `NHL_VP6_DUMP`.
- **Edges:** SMAA on the 3D scene only (`scene_aa`), in place of the game's FXAA; the menus and the scorebug stay untouched.
  Mip bias -0.5.
- **Text:** glyphs are rasterised at the render scale.
- **Presets:** High is 1440p inside; Low draws the 3D scene with one sample and goal scenes without SSAO and self-shadows; Very
  Low adds a 75 % scene, no reflections or particles and simple player models. The crowd stays on in every preset.
  "3D scene resolution" and "2x MSAA" work at 720p inside only.
- **Temporal upscaling:** FSR 3.1 and 4 run behind `NHL_TAA=fsr3|fsr4` and lose against drawing at the real resolution
  everywhere we measured. Not offered to players.

## Measured

RX 9070 XT, 1440p inside, no V-Sync: about 165 frames per second before, 425 after; no hitch above 50 ms with a warm cache.
Integrated Radeon of a Ryzen 9600X at 720p, match / goal scenes: Default 50 / 33, Low 55 / 41, Very Low 67 / 58.

## Open

- NVIDIA and Intel are untested, input delay with FIFO is not measured.
- Single long frames (48 to 65 ms) at the first 3D picture and the first line-up; several causes of similar size.
