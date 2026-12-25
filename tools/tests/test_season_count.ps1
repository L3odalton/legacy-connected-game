# Builds and runs test_season_count.cpp in a folder of its own under %TEMP%. Needs clang.
param([string]$Compiler = 'clang++.exe')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $env:TEMP ('rinkside-season-count-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out -Force | Out-Null
try {
  $exe = Join-Path $out 'test.exe'
  & $Compiler -std=c++23 -O1 -Wall -Wextra -Werror -I $repo (Join-Path $PSScriptRoot 'test_season_count.cpp') -o $exe
  if ($LASTEXITCODE) { throw 'Season count test compilation failed' }
  & $exe
  if ($LASTEXITCODE) { throw 'Season count tests failed' }
} finally { Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue }
