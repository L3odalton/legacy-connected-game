# Builds and runs test_build_kind.cpp against both build kinds, in a folder of its own under %TEMP%.
# Needs clang only.
param([string]$Compiler = 'clang++.exe')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $env:TEMP ('rinkside-kind-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out -Force | Out-Null
$set = 'NHL_DEV_PAD', 'NHL_NETPLAY', 'NHL_DET_SEED', 'REX_LOG_FILE', 'RINKSIDE_FPS_CAP', 'nhl_test_goals',
       'NHL_ONLINE', 'nhl_profile_name', 'NHL_OT_REALTIME', 'NHLX'
try {
  Set-Content (Join-Path $out 'nhl_build_commit.h') '#define NHL_BUILD_COMMIT "abc"' -Encoding ASCII
  Set-Content (Join-Path $out 'early.cpp') @'
#include <cstdlib>
#include <string>
std::string g_early = std::getenv("NHL_DET_SEED") ? "set" : "none";
'@ -Encoding ASCII
  foreach ($n in $set) { Set-Item "Env:$n" '1' }
  foreach ($kind in 'dev', 'release') {
    $exe = Join-Path $out "$kind.exe"
    & $Compiler -std=c++20 -O1 -Wall -Wno-deprecated-declarations -Wno-parentheses -I $out -I $repo "-DNHL_RELEASE_BUILD=$([int]($kind -eq 'release'))" `
        (Join-Path $out 'early.cpp') (Join-Path $PSScriptRoot 'test_build_kind.cpp') (Join-Path $repo 'shared\app\build_kind.cpp') -o $exe
    if ($LASTEXITCODE) { throw 'Build kind test compilation failed' }
    & $exe $kind
    if ($LASTEXITCODE) { throw "Build kind tests failed ($kind)" }
  }
} finally {
  foreach ($n in $set) { Remove-Item "Env:$n" -ErrorAction SilentlyContinue }
  Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
}
