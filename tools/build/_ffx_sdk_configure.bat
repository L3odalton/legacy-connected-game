@echo off
call "%~dp0_env.bat" || exit /b 1
set "BLD=%REXGLUE_SDK_BUILD%"
:: Clear a poisoned cache (one that set CMAKE_GENERATOR_PLATFORM, which Ninja
:: rejects) but keep _deps (FidelityFX clone). A clean cache stays: wiping it costs
:: a full configure (~3 minutes).
if exist "%BLD%\CMakeCache.txt" (
  findstr /b /c:"CMAKE_GENERATOR_PLATFORM:" "%BLD%\CMakeCache.txt" >nul && (
    del /q "%BLD%\CMakeCache.txt"
    if exist "%BLD%\CMakeFiles" rmdir /s /q "%BLD%\CMakeFiles"
  )
)
:: PERF: ship the runtime DLL as a -O3 + ThinLTO build with NO profiling
:: instrumentation. The release links the Release config (see
:: _ffx_sdk_build_install.bat) where REXGLUE_ENABLE_PROFILING is already stubbed,
:: but we also turn Tracy/perf-counters OFF outright so TracyClient.dll is not a
:: runtime dependency and the perf-counter registry is gone entirely. -flto=thin
:: (+ lld) does intra-DLL whole-program opt on the EDRAM/command-processor/Vulkan
:: hot paths (documentation/archive/current-status.md: dense gameplay is draw-submission/CPU bound).
:: -march=x86-64-v3 is a PORTABLE floor (AVX2/BMI/MOVBE, no SSE4a) — see
:: commit 49e6650; do NOT use -march=native (SSE4a EXTRQ #UD on Intel).
:: PGO of the runtime: a profile captured by tools\e2e\sdk_pgo_capture.ps1 steers inlining and layout of
:: the Release config (NHL_PGO=0 configures without it). It is used under a name with its hash, so that a
:: new profile changes the flags and every source is compiled again.
set "PGO_FILE="
if not "%NHL_PGO%"=="0" if exist "%~dp0pgo\rexruntime.profdata" (
  for /f %%h in ('powershell -NoProfile -Command "(Get-FileHash '%~dp0pgo\rexruntime.profdata').Hash.Substring(0,12)"') do set "PGO_HASH=%%h"
)
if defined PGO_HASH (
  if not exist "%BLD%" mkdir "%BLD%"
  copy /y "%~dp0pgo\rexruntime.profdata" "%BLD%\rexruntime-%PGO_HASH%.profdata" >nul || exit /b 1
  set "PGO_FILE=%BLD:\=/%/rexruntime-%PGO_HASH%.profdata"
)
if defined PGO_FILE (echo [sdk] PGO profile %PGO_HASH%) else (echo [sdk] no PGO profile)
:: FidelityFX: the SDK's cmake would load rexglue/FidelityFX-SDK, which is gone from GitHub (28 Dec 2026). It was AMD's
:: v1.1.4 with one commit on top, kept as tools\sdk\fidelityfx-linux.patch: the same files are made from AMD's repository.
set "FFX_SRC=%REXGLUE_SDK_SRC%\out\fidelityfx-src"
if not exist "%FFX_SRC%\ffx-api\CMakeLists.txt" (
  git -c core.autocrlf=false clone --depth 1 --branch v1.1.4 https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK.git "%FFX_SRC%" || exit /b 1
  git -C "%FFX_SRC%" -c core.autocrlf=false apply --whitespace=nowarn "%~dp0..\sdk\fidelityfx-linux.patch" || exit /b 1
)
cmake -S "%REXGLUE_SDK_SRC%" -B "%BLD%" ^
  "-DFETCHCONTENT_SOURCE_DIR_FIDELITYFX=%FFX_SRC:\=/%" ^
  "-DREXGLUE_PROFILE_USE=%PGO_FILE%" ^
  -G "Ninja Multi-Config" ^
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ ^
  "-DCMAKE_C_FLAGS=-march=x86-64-v3 -flto=thin" "-DCMAKE_CXX_FLAGS=-march=x86-64-v3 -flto=thin" ^
  "-DCMAKE_SHARED_LINKER_FLAGS=-flto=thin -fuse-ld=lld" ^
  "-DCMAKE_EXE_LINKER_FLAGS=-flto=thin -fuse-ld=lld" ^
  -DCMAKE_CXX_STANDARD=23 ^
  "-DCMAKE_CONFIGURATION_TYPES=Debug;Release;RelWithDebInfo" ^
  "-DCMAKE_CROSS_CONFIGS=all" "-DCMAKE_DEFAULT_CONFIGS=all" -DCMAKE_DEFAULT_BUILD_TYPE=Release ^
  "-DCMAKE_INSTALL_PREFIX=%REXGLUE_SDK_INSTALL%" ^
  -DREXGLUE_USE_D3D12=ON -DREXGLUE_USE_VULKAN=ON ^
  -DREXGLUE_ENABLE_FIDELITYFX=ON -DREXGLUE_FIDELITYFX_BACKEND=vk ^
  "-DREXGLUE_FIDELITYFX_PREBUILT_DIR=%REXGLUE_FFX_PREBUILT%" ^
  -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_ENABLE_PERF_COUNTERS=OFF
