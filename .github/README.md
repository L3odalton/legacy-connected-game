# Legacy Connected: the game

NHL Legacy (Xbox 360) as a Windows program, with our launcher. It is a fork of
[RinkSide](https://github.com/rinkside15/Rinkside), whose own description is in [README.md](../README.md), and plays on a
[Legacy Connected](https://github.com/L3odalton/legacy-connected) server.

| Repository | What it is |
|---|---|
| legacy-connected | the server, its web pages and the connection helper LC Connect |
| **legacy-connected-game** | the game and the launcher (this one) |
| legacy-connected-season-builder | builds the file with a season |

## What is where

| Folder | What is in it |
|---|---|
| `lc-launcher/` | our launcher; `launcher/` is RinkSide's and not used by us |
| `lc-launcher/tools/` | builds the one file players get |
| `offline/`, `online/`, `shared/` | the game's code, RinkSide's and ours |
| `tools/build/lc_build.cmd` | builds the game |
| `tools/rendertest/`, `tools/e2e/` | picture tests and scripted runs |
| `tools/lc/` | runs the game against our server and measures it |
| `documentation/` | how it works, by topic |

## Building

It needs Windows, Visual Studio 2022 Build Tools (C++), CMake, Ninja, Go, Python 3.11 or newer, the Vulkan SDK, LLVM 23.1.3
unpacked into `toolchain/`, and an unpacked copy of the game of your own. The SDK comes from `tools/build/setup_sdk.ps1`, the
translated code of the game from `documentation/bootstrap.md`; neither is in the repository.

    tools\build\lc_build.cmd configure       once
    tools\build\lc_build.cmd release         the game, into out\build\win-amd64-vk-opt\release
    python lc-launcher\tools\build_launcher.py

The last line makes `NHL Legacy 360.exe`, the launcher with the game and LC Connect in it. LC Connect is built from the
server's repository, which lies beside this one in a folder named `server` or `legacy-connected`.

## Taking a new version of RinkSide

`upstream` is RinkSide; nothing is pushed there. `main` is ours: `git fetch upstream`, then merge `upstream/master` on a
branch, build and test, then into `main`. Our own files stay in folders of their own where possible, so that little collides.

## Not in here

Nothing of the game: no disc files, no translated code, no shaders (`data/shader_seed` beside the repositories). A finished
`NHL Legacy 360.exe` holds the game's code and is not published.
