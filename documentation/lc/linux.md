# Native Linux build: progress

Working copy: `~/rinkside` in WSL (Ubuntu-24.04), branch `feature/linux` from adcc98e7, remote `win`
(the Windows checkout). Not merged into main yet.

## Commands (inside WSL, in `~/rinkside`)

- SDK and game: `bash tools/build/linux/build.sh -j 10` (`--sdk` rebuilds the SDK after its patches change)
- Game alone: `nice ninja -C out/build/linux-amd64-release -j 10`
- Game folder, read-only (as root, gone when WSL stops):
  `mount -t drvfs -o ro,noatime '<the unpacked game>' /mnt/nhl/game`
- Replays: `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json bash tools/rendertest/traces.sh --tag linux --game /mnt/nhl/game --timeout 200`
- WSLg mounts `/tmp/.X11-unix` read-only, so Xvfb needs its own mount namespace there:
  `unshare -rm bash -c 'mount -t tmpfs -o mode=1777 none /tmp/.X11-unix && exec bash <script>'`
- log2f test: `clang++-20 -std=c++20 -O2 -march=x86-64-v3 -I . tools/tests/test_det_log2.cpp -o out/tests/det_log2`,
  run it with `rows.txt`, then `python3 -I tools/tests/test_det_log2.py rows.txt`

## Done and seen working

- SDK (about 5 min) and game compile and link; clang 20, `-march=x86-64-v3`, no LTO/PGO.
- Milestone 1, boot: title screen, first-run menus and the F1 / Guide menu, scripted pad, llvmpipe, 25-35 fps.
- Milestone 1, replays: all six traces, against the Windows replays of the same commit (`replay_merged`, scale 1, smaa).
  Packet, resolve and frame counts of goal_banner are the same. The differences sit on edges and in fine
  texture detail; no missing objects, no colour shift (mean per channel within 0.3 of 255).

| Trace | PSNR dB | SSIM | Mean diff (of 255) | Pixels off by >24 | Largest |
|---|---|---|---|---|---|
| goal_banner | 38.28 | 0.992 | 0.83 | 0.53 % | 153 |
| open_play | 36.73 | 0.992 | 0.97 | 0.91 % | 137 |
| opening_faceoff | 36.24 | 0.993 | 1.06 | 0.80 % | 155 |
| pause_menu | 54.00 | 0.999 | 0.24 | 0.00 % | 11 |
| replay | 36.55 | 0.991 | 1.10 | 0.78 % | 177 |
| team_select | 51.77 | 0.996 | 0.36 | 0.00 % | 5 |

  SSIM is computed in float64. `tools/rendertest/compare.py` sums in lower precision and printed 1.0091 for
  pause_menu, which is impossible; its verdicts were not affected here.
- `test_det_log2`: 0 wrong of 23,878 checked inputs (glibc's own log2f: 3,016 wrong).
- SIGTERM and Ctrl+C end the game.
- Bug found by the boot: on Linux nothing below the top folder of `_mods` and the generated tree was used
  (backslashes in the path). Fixed in `loose_tree_device.cpp`; 4,481 files replaced and 8,477 added, before 2 and 2.

- Replays repeat exactly: a second run on the final build gave byte-identical pictures.
- Crash report (`NHL_CRASH_TEST=5`): written to `logs/` beside the game, names the crashing guest function. WSL also
  saves a 2.5 GB dump per crash in `%TEMP%\wsl-crashes`; the test's was deleted.

## Written, compiled, not tested

- Friends/lobby connection to the launcher helper, online play, HTTP calls
- Goal horns and Custom Audio from MP3 and WAV; sound in general (runs were muted, no audio device)
- Quit dialog, fullscreen, window resize, dark mode detection, attention hint, freeze report
- A match: neither played nor simulated on Linux
- A real GPU driver (RADV, NVIDIA); real controllers
- `setup_sdk.sh` on a clean checkout without a local SDK copy

## Open

- AAC/M4A, WMA and FLAC music files are skipped
- Mouse recentring, side mouse buttons, monitor choice
- Exclusive fullscreen is borderless
- The in-match "Match" page (mutes) hangs on voice status, so it never shows
- No report after a stack overflow; faults inside developer dump tools are not caught
- Loose .dds overrides (needs tdb-rx2-ffi for Linux)
- FidelityFX is absent: bilinear, shown in the settings
- Build with `-mcmodel=large` as upstream; smaller model, ThinLTO and PGO not tried
- Package (below); the launcher needs the server's side before it can go online or update itself

## Deterministic maths (Windows against Linux)

- Generated code calls these: `std::fma` 5,907 (exact), `sqrt` 326 and `simde_mm_sqrt_ps` 2,206 (exact by IEEE),
  `std::isnan` 2,188, `log2f` 252. Only `log2f` depends on the C library. No sin, cos, pow, exp2, rcp, rsqrt, x87.
- Hooks: no C library maths in gameplay, netplay or match code. `pad_tuning.cpp` has some, on local input
  before it is sent.
- `NHLLEGACY_DET_LOG2` is ON on Linux and OFF on Windows. **Both must have it on before they play each other.
  Turning it on changes the Windows build (all generated files recompile): check the trace hashes and a
  simulation-equality run there first.**
- Hand-written `a*b+c` can be fused by the compiler: same `-march` and contraction setting on both sides.
  clang 23 (Windows) against clang 20 (Linux) is not checked.
- Float state (MXCSR) is reset per thread by the SDK patch on Linux.
- No Windows-against-Linux simulation comparison has been run.

## Disk

- C: 25 GB free (32 GB before the builds). In WSL: `out` 1.1 GB, of it build 672 MB, SDK 101 MB, copied traces and pictures the rest.

# Phase B: launcher, helper, package, test runs

## Launcher ("NHL Legacy 360" only)

Working copy `~/nhl-launcher` in WSL, branch `feature/linux-launcher` from 77402e81, 3 commits, remote `win`, push disabled.

- Build: `CC=clang-20 CXX=clang++-20 cmake -S nhl/launcher/app -B nhl/build_app -G Ninja -DCMAKE_BUILD_TYPE=Release`
  (SDL comes from `toolchain/SDL3-3.4.20.zip`, copied from the Windows checkout), then `nice cmake --build nhl/build_app -j4`, 25 s.
- Package: `tools/pack_launcher.py`, `pack(launcher, program, out, version, xbox=True, linux=True)`; `build_launcher.py` does not know Linux yet.
- Seen: the window in WSLg (Help page) and under Xvfb (setup and all seven pages, scripted controller); installing the
  program files from the packed file, the menu entry, desktop shortcut, bin, bug report, uninstalling (small test program).
- Not tried: installing from an ISO, starting the game from the launcher, sign-in, online, an update, sound page effects,
  the file dialog, importing .rar/.7z and songs. The changed shared files have not been compiled on Windows.
- Missing: own songs in EA Trax need a Linux ffmpeg with libmp3lame and a Linux ealayer3; artist and title come from the
  file name only (Windows reads the tags); .rar/.7z need bsdtar or 7z on the system.
- Texts still from Windows: "Start menu".

## Helper: built, not used online

`GOOS=linux GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags "-s -w" ./cmd/lcconnect` from legacy-connected 2611e42
builds without a change and starts. Its own tests were not run on Linux.

### To do in legacy-connected (nothing there was changed)

As it is, the Linux helper finds no game beside it, sends no platform, and the server takes it for a PS3 build without a
number: refused as soon as the server has a PS3 launcher.

1. `internal/gamebuild/gamebuild.go`: a third platform, e.g. `xbox-linux`, files `xbox/nhllegacy` (first) and
   `xbox/librexruntime.so`; `Of` looks for it like for `xbox`, `Has` then covers it.
2. `cmd/lcconnect`: `-build xbox-linux` for `launcher` (`?build=xbox-linux`); `season` stays `xbox`, the files are the same.
   The launcher must then pass it (`home.cpp`). `update.exe` can stay as the name of the loaded file, the launcher uses the
   same; `Launcher.exe` in the id can stay too, `pack_launcher.py` writes it for Linux as well.
3. `cmd/legacy-connected/launcherfile.go`: `readLauncher` wants "MZ" at the start and `lcconnect.exe` in the zip: accept
   `\x7fELF` with `lcconnect`; `xbox bool` becomes the platform; the glob and the stored name `*.exe` need the third folder.
4. `gamebuild.go`: `platformNames`, `launcherOf`, `requiredBuilds`. `gamePlatform()` derives the platform from what the game
   signs in as, and that is Xbox 360 on both systems: it must take the helper's (`s.via.platform`) there, or a Linux player
   is measured by the Windows build and gets no match.
5. `download.go`, `adminfiles.go`, `uploadlook.go:336`: a third row, file name without `.exe` (see Package).
6. Matches: Windows and Linux players may meet from the start (the owner's decision). `buildsDiffer` compares within a
   platform only, so a third platform needs no change there. They are separated only if a test shows that the two
   compute different matches; the place for that would be `buildsDiffer`, with `gamePlatform()` of point 4.
   Each platform still needs the build of its own launcher, so an operator uploads both launchers of one release.
7. `docs/protocol.md` (LC-Platform), `docs/operator.md`, the tests of gamebuild, download and launcher.

## Package: recommendation

**The same single file as on Windows (launcher with the package behind it), handed out in a .tar.**

- It works already: the ELF carries zip, mark and length, and installs itself into `~/.local/share/NHL Legacy 360`.
- The .tar is only for the browser, which drops the executable bit. The server must write it while sending, because it puts
  its address behind the file for each download; compression gains nothing, the content is a zip.
- Self-update stays as it is: download the changed files, write beside, rename over the running program (allowed on Linux);
  the launcher sets the executable bit of every ELF file itself.
- AppImage: read-only inside, so the update would need a second way, or the game would live outside it anyway; it needs FUSE.
- Flatpak: updates belong to Flatpak, the sandbox gets in the way of ISO, controllers and the helper, and it needs a repository.
- Baseline: the present files need glibc 2.38 and GLIBCXX_3.4.32 (Ubuntu 24.04). For release build in an older container
  (Debian 12 or the Steam Linux Runtime) and link libstdc++ statically into game and runtime, as the launcher does.
  Game and runtime also need GTK 3, libcurl 4 and X11 from the system.
- Steam Deck (assumed, no device here): install in Desktop Mode, add the launcher as a non-Steam game; Steam Input shows an
  Xbox controller, which SDL reads. In Game Mode gamescope shows one window at a time: the launcher hides itself while the
  game runs. Its own folder view replaces the system dialog, which gamescope may not show. To check there: focus after the
  game ends, 1280x800, the on-screen keyboard for sign-in, suspend and resume, SteamOS' glibc.

## Test runs (`~/rinkside`, branch `feature/linux`, tip 4b608c5e)

All run with the game; results in "Phase C".

- To the main menu: `tools/e2e/bench_playnow.sh --game /mnt/nhl/game --menu --slow 3`
- Into a match, with sound: `tools/e2e/bench_playnow.sh --game /mnt/nhl/game --profile <copy of the Windows checkout's out/bench/profile-template> --audio --slow 3`
- Pictures to compare with Windows: `tools/rendertest/run.sh --tag linux --game /mnt/nhl/game --profile <...> --slow 3`
- Sound: `tools/e2e/audio_level.py` reads SDL's disk driver (six channels, 32 bit float, 48 kHz), writes a wav, fails on
  silence, clipping and holes; checked with a test tone. The SDK had that driver compiled out: now on in
  `rexglue-lc-linux.patch`, SDK rebuilt and installed, game relinked.
- `compare.py`: float64, commit f82c3e81, can be taken over to Windows by itself.

# Phase C: merged with the Windows state, runs with the game

- Merged: rinkside feature/renderer db34ed88 (99e5eb2c), launcher feature/xbox-launcher 1a754840 (a7b29c2). SDK, game and
  launcher rebuilt. The Windows branch has moved on since (0a8d3a5d); that is not merged.
- Heavy runs: `taskset -c 0-5 nice -n 19`, `LP_NUM_THREADS=6`, builds `-j6`.
- Fixed in `rexglue-lc-linux.patch`, all three in `threading_posix.cpp` (Linux only):
  - 89ed56f9: a thread created suspended could miss its resume and slept for good; the game hung at varying points while
    loading (seen in backtraces: two threads that never left their start routine).
  - 4d0b60b8: setting an event and resetting it at once lost the waiting threads (test: 300 of 300 before, 0 after).
  - 89ed56f9: waiting for several objects spun on a full core.
- Main menu from an empty profile: reached, seven pictures looked at, fine.
- Match, CPU against CPU: loads and plays, pictures looked at (faceoff phase, play, goal scene, bench), fine. The first three
  shots are black behind the scoreboard: Windows has the same phase of some 5 s, the slow run hits it.
- After the fixes four of four starts into menu or match got through (match, menu, sound, long match).
- Six traces against Windows `replay_pm_crc`: pass, PSNR 36.2 to 54.0, SSIM 0.991 to 0.999.
- Sound through the disk driver: there in menus, play and goal song, no clipping. **Open:** one gap of 91 ms in the goal
  song and about 20 of 5 ms (one buffer) in 118 s. The run had 6 threads at lowest priority with software rendering; whether
  that is the cause is not known. Check on a computer with a graphics card.

## Simulation, Linux against Windows

- Same seeded match with a goal, Linux (DET_LOG2 on) against Windows `rt_pm_live_crc` (DET_LOG2 off): full hash identical on
  all 1050 common ticks, 340 of them live play. One short offline match, one computer, one processor.
- Not covered: other processors, online play, penalties, overtime. No reason so far to keep the systems apart.

### Windows run needed

A longer match for the comparison: Linux has 9758 ticks, 4984 live, in `C:\Code\XBOXrecomp\work\linux\det_linux_long.csv`.

1. Own worktree of rinkside at db34ed88 (not the checkout in use), SDK set up as usual there. Then
   `tools\build\_build_vk_opt.bat configure`, in the same build environment
   `cmake -DNHLLEGACY_DET_LOG2=ON out/build/win-amd64-vk-opt`, then `tools\build\_build_vk_opt.bat`.
   The switch recompiles all generated sources. These build steps are read from the script, not tried.
2. In that worktree, with `out\bench\profile-template` copied from the main checkout:
   `tools\e2e\bench_playnow.ps1 -GameRoot "<the unpacked game>" -CpuVsCpu -Seed 1 -Seconds 420 -FpsCap 60 -Tag detlog2 -Env "NHL_DET_STORYPIN=120,NHL_VK_WINDOW=640x360,NHL_VK_FULLSCREEN=0,NHL_VK_SS=1,NHL_MUTE=1"`
   The script sets NHL_PROBE, NHL_DET_TICKCLOCK, NHL_DET_RNGSEED, NHL_DEV_BENCHSEED and NHL_DET_CAMGATE itself. No NHL_TEST_EVENTS.
3. `bench.log` must say "[det] NHLLEGACY_DET_LOG2 on". File needed: `out\bench\detlog2\probe_digest_<pid>.csv`.
4. `python tools\analysis\digest_compare.py <that file> C:\Code\XBOXrecomp\work\linux\det_linux_long.csv`
   Wanted: "full hash: identical on every common tick"; otherwise the first differing tick and its columns.

The same run with the present Windows build (switch off) needs no build and already says whether the long match agrees.

Packages installed in WSL (apt, Ubuntu archive): gdb, libbabeltrace1, libdebuginfod-common, libdebuginfod1t64, libipt2,
libsource-highlight-common, libsource-highlight4t64.
