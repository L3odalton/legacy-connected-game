# Builds and runs test_settings_file.cpp in a folder of its own under %TEMP%. Needs clang only.
param([string]$Compiler = 'clang++.exe')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $env:TEMP ('rinkside-settings-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path (Join-Path $out 'rex'), (Join-Path $out 'data') -Force | Out-Null
try {
@'
#pragma once
#include <cstdlib>
#include <filesystem>
namespace rex::filesystem {
inline std::filesystem::path GetExecutableFolder() { return std::getenv("SETTINGS_TEST_DIR"); }
}  // namespace rex::filesystem
'@ | Set-Content -LiteralPath (Join-Path $out 'rex/filesystem.h') -Encoding ASCII
  $exe = Join-Path $out 'settings-test.exe'
  & $Compiler -std=c++20 -O1 -Wall -Wno-deprecated-declarations -I $out -I $repo (Join-Path $PSScriptRoot 'test_settings_file.cpp') -o $exe
  if ($LASTEXITCODE) { throw 'Settings test compilation failed' }
  $env:SETTINGS_TEST_DIR = Join-Path $out 'data'
  & $exe
  if ($LASTEXITCODE) { throw 'Settings file tests failed' }
} finally {
  Remove-Item Env:SETTINGS_TEST_DIR -ErrorAction SilentlyContinue
  Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
}
