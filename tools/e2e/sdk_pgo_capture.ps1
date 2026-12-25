# Captures the PGO profile of the runtime (rexruntime.dll): the GPU command thread, the submission thread,
# audio decoding, kernel calls. Plays the seeded CPU-vs-CPU match (bench_playnow.ps1) with the instrumented
# DLL of tools\build\_ffx_sdk_pgogen.bat beside a copy of the normal game, without taking the focus.
#
#   pwsh -File tools\e2e\sdk_pgo_capture.ps1 -GameRoot <game> [-Exe <path>] [-Seconds 60]
#
# Three matches: the defaults, the passes of integrated GPUs, and 1.5x at a 60 fps cap.
# Then _ffx_sdk_configure.bat and _ffx_sdk_build_install.bat: the configure takes the new profile. It holds
# execution counts per function, no game data. Recapture after larger SDK changes; changed functions are
# built as without a profile until then.
param([Parameter(Mandatory = $true)][string]$GameRoot, [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe", [int]$Seconds = 60)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not [IO.Path]::IsPathRooted($Exe)) { $Exe = Join-Path $repo $Exe }
$gen = Join-Path $repo "third_party\rexglue-sdk\out\build\win-amd64-pgogen\bin"
$dir = Join-Path $repo "out\sdk-pgo"
if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
New-Item -ItemType Directory $dir | Out-Null
Copy-Item $Exe $dir
Copy-Item (Join-Path (Split-Path $Exe) "*.dll") $dir
Copy-Item (Join-Path $gen "rexruntime.dll") $dir -Force
$game = Join-Path $dir "nhllegacy.exe"
$runs = @(
    @{ cap = -1; env = "" },
    @{ cap = -1; env = ",NHL_VK_CHEAPER_PASSES=1" },
    @{ cap = 60; env = ",NHL_VK_SS=1.5,NHL_VK_CHEAPER_PASSES=0" }
)
$env:NHL_HEADLESS = "1"
$raws = @()
foreach ($i in 0..($runs.Count - 1)) {
    $flag = "$dir\dump-$i.flag"; $raw = "$dir\$i.profraw"
    $env:LLVM_PROFILE_FILE = $raw
    & pwsh -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") -GameRoot $GameRoot -Exe $game -CpuVsCpu `
        -Seconds $Seconds -FpsCap $runs[$i].cap -Tag "sdk-pgo-$i" -LeaveRunning `
        -Env "NHL_PGO_RUNTIME_DUMP=$flag,NHL_VK_NO_VSYNC=1,NHL_VK_WINDOW=1280x720,NHL_VK_FULLSCREEN=0,NHL_DET_STORYPIN=120,NHL_TEST_EVENTS=300:goal:home$($runs[$i].env)" | Write-Host
    $p = Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $game }
    if (-not $p) { throw "the game ended before the profile was written (out\bench\sdk-pgo-$i)" }
    Set-Content $flag "dump"
    if (-not $p.WaitForExit(60000)) { $p.Kill(); throw "no profile after 60 s" }
    if (-not (Test-Path $raw)) { throw "no $raw (is the DLL instrumented?)" }
    $raws += $raw
}
Remove-Item Env:LLVM_PROFILE_FILE
$out = Join-Path $repo "tools\build\pgo\rexruntime.profdata"
& llvm-profdata merge -sparse "-output=$out" @raws
if ($LASTEXITCODE) { throw "llvm-profdata failed" }
Remove-Item -Recurse -Force $dir
Write-Host ("[pgo] {0}: {1:N1} MB" -f $out, ((Get-Item $out).Length / 1MB))
