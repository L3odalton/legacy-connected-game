# Dev build and release build

One source, two exes. The dev build is what every script, rig and test uses and what a plain build makes. The
release build is what players get: the same objects, with the switches for tests, cheats and diagnostics off.

| | Dev | Release |
|---|---|---|
| Build | `tools\build\_build_vk_opt.bat` (target `nhllegacy`) | `tools\build\_build_vk_opt.bat release` (target `nhllegacy_release`) |
| Folder | `out/build/win-amd64-vk-opt` | `out/build/win-amd64-vk-opt/release` |
| `NHL_*`, `REX_*`, `RINKSIDE_*` variables | all | only `kVariables` |
| Command line flags of the SDK | all | only `kFlags`, and `--lc_unpack`, `--lc_unpack_to` |
| `nhllegacy.toml` beside the exe | read | not read |
| Engine tunables (`nhl_tunables.json`, F1 Developer) | with `NHL_DEV_OVERLAYS=1`; a saved file always | none |

## How it works

`shared/app/build_kind.cpp` is the only source that is compiled twice, without LTO, so the code of everything else is the
same in both exes. In the release build its start-up code runs before every other initializer of the exe
(`#pragma init_seg(lib)`) and takes each variable of ours that is not in `kVariables` out of the process's environment. So the
hundreds of `getenv` calls need no change, a new one is off in the release build by itself, and the SDK's DLL,
which shares the C runtime, sees the same. What the game sets itself later (`NHL_VK_BACKEND`, the pad script of a spectating
copy) works as before. The flags are put back to their defaults in `NhllegacyApp::Create`, after the SDK has parsed them and
before anything uses them; `OnConfigurePaths` drops the settings file.

A switch that players need goes into `kVariables` with the reason beside it. Nothing that changes a match, seeds it or
feeds it input belongs there. A setting for players is a key in `nhl_enhancements.ini` instead.

Both exes carry the text `NHL_BUILD_KIND=<dev|release> <commit>` (`+`: built from changed files;
`tools/build/commit_header.cmake`). The log starts with it (`[build] release 93be8cdd`, then what was ignored), crash and
freeze reports have a `build:` line, and the packing script and the bug report of the Legacy Connected launcher read it.

This keeps players from switching test behaviour on. It is no protection against someone who changes the exe or
its memory, and a server cannot tell the two builds apart.

## Checks

- `tools/tests/test_build_kind.ps1`: the variables and flags, for both kinds. Needs clang only.
- `tools/e2e/release_check.ps1 -GameRoot <game>`: starts the release exe once with switches of the dev build set (variables, a
  flag, `nhllegacy.toml`) and looks in its log for the build line and for what the switches would have left there; takes a picture of the title.
  `-Dev -Exe <dev exe>` wants every switch to work, which shows that the check can fail.
- Everything else (rigs, scripted pad, seeds) needs the dev build, and its result carries over because the objects are the same.
