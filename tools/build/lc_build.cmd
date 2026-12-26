@echo off
rem Builds the game with the compiler in toolchain\: lc_build.cmd [configure | release]; without a word the dev build.
rem First time: configure, then release. Results: out\build\win-amd64-vk-opt\ and its folder release\.
setlocal
for %%i in ("%~dp0..\..") do set "ROOT=%%~fi"
for /d %%i in ("%ROOT%\toolchain\clang+llvm-*") do set "PATH=%%i\bin;%PATH%"
set "RINKSIDE_BUILD_VIEW=off"
cd /d "%ROOT%"
call tools\build\_build_vk_opt.bat %*
