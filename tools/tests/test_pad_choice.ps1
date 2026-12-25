# Builds and runs test_pad_choice.cpp in a folder of its own under %TEMP%. Needs clang and the SDK's headers.
param([string]$Compiler = 'clang++.exe')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $env:TEMP ('rinkside-pad-choice-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out -Force | Out-Null
try {
  $exe = Join-Path $out 'test.exe'
  $sdk = Join-Path $repo 'third_party\rexglue-sdk'
  & $Compiler -std=c++23 -O1 -Wno-deprecated-declarations -I $repo -I "$sdk\include" -I "$sdk\thirdparty\fmt\include" -I "$sdk\thirdparty\spdlog\include" `
      (Join-Path $PSScriptRoot 'test_pad_choice.cpp') -o $exe
  if ($LASTEXITCODE) { throw 'Pad choice test compilation failed' }
  & $exe
  if ($LASTEXITCODE) { throw 'Pad choice tests failed' }
} finally { Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue }
