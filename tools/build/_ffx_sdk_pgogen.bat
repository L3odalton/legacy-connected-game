@echo off
:: PGO of the runtime, stage 1: rexruntime.dll with counters, in build and output folders of its own (the
:: normal SDK build and install stay). Then tools\e2e\sdk_pgo_capture.ps1 plays with it and writes
:: tools\build\pgo\rexruntime.profdata, which _ffx_sdk_configure.bat uses. No ThinLTO, as in
:: _build_vk_pgogen.bat. Needs the normal SDK build: its FidelityFX and its list of exports.
call "%~dp0_env.bat" || exit /b 1
set "GEN=%REXGLUE_SDK_SRC%\out\build\win-amd64-pgogen"
set "FLAGS=-march=x86-64-v3 -fprofile-generate -mllvm -static-func-full-module-prefix=false"
cmake -S "%REXGLUE_SDK_SRC%" -B "%GEN%" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ ^
  "-DCMAKE_C_FLAGS=%FLAGS%" "-DCMAKE_CXX_FLAGS=%FLAGS%" ^
  "-DCMAKE_SHARED_LINKER_FLAGS=-fprofile-generate -fuse-ld=lld -Xlinker /EXPORT:__llvm_profile_write_file" ^
  "-DCMAKE_EXE_LINKER_FLAGS=-fprofile-generate -fuse-ld=lld" ^
  -DCMAKE_CXX_STANDARD=23 ^
  "-DREXGLUE_OUTPUT_DIR=%GEN:\=/%/bin" ^
  "-DREXGLUE_EXPORTS_DEF=%REXGLUE_SDK_BUILD:\=/%/src/system/CMakeFiles/rexruntime.dir/Release/exports.def" ^
  "-DFETCHCONTENT_SOURCE_DIR_FIDELITYFX=%REXGLUE_SDK_BUILD:\=/%/_deps/fidelityfx-src" ^
  -DREXGLUE_USE_D3D12=ON -DREXGLUE_USE_VULKAN=ON ^
  -DREXGLUE_ENABLE_FIDELITYFX=ON -DREXGLUE_FIDELITYFX_BACKEND=vk ^
  "-DREXGLUE_FIDELITYFX_PREBUILT_DIR=%REXGLUE_FFX_PREBUILT%" ^
  -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_ENABLE_PERF_COUNTERS=OFF
if errorlevel 1 exit /b 1
cmake --build "%GEN%" --target rexruntime
