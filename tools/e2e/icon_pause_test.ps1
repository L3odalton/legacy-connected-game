# RT is held with the puck, the pause menu opens, RT is let go in it: nothing may leave the stick when the game goes on
# (NHL_ICON_PASSING_TEST=3, shared/diagnostics/icon_pass_driver.cpp).
# PASS: at least two such pauses, no icons in them, and no pass within a second and a half after any. A pass can leave in
# the tick before the pads know that it goes on: it counts too.
# Artifact: out\bench\<Tag>\icon_pause.txt.
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\icon_pause_test.ps1 -GameRoot <game> [-Seconds 60] [-Seed 7] [-Off]
# Needs a test profile (documentation/workflows/test-speed-bench.md) and the dev build. -Off: icon passing off, how the game itself does it.
param([Parameter(Mandatory = $true)][string]$GameRoot, [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
      [string]$Tag = "icon-pause-release", [int]$Seconds = 60, [int]$Seed = 7, [switch]$Off)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$run = Join-Path $repo "out\bench\$Tag"
$vars = "NHL_ICON_PASSING=$([int](-not $Off)),NHL_ICON_PASSING_TEST=3,NHL_ICON_PASSING_FEED=skater,NHL_HEADLESS=1,NHL_VK_WINDOW=1280x720,NHL_VK_FULLSCREEN=0"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") -GameRoot $GameRoot -Exe $Exe `
    -Tag $Tag -FpsCap 60 -Seconds $Seconds -Seed $Seed -Env $vars *> "$run.txt"
$lines = @(Select-String -Path (Join-Path $run "bench.log") -Pattern '\[(pause|cancel)-test\] .*|ICONS IN THE PAUSE' | ForEach-Object { $_.Matches[0].Value })
$pauses = @($lines -match 'it goes on').Count
$passes = @($lines | Where-Object { $_ -match 'left the stick, (\d+) ticks' -and [int]$Matches[1] -le 45 }).Count
$icons = @($lines -match 'ICONS IN').Count
$ok = $pauses -ge 2 -and -not $passes -and -not $icons
$report = $lines + "pauses with RT and the puck $pauses, passes after them $passes, icons in them $icons" + "result: $(if ($ok) { 'PASS' } else { 'FAIL' })"
Set-Content (Join-Path $run "icon_pause.txt") $report
$report | Select-Object -Last 40 | ForEach-Object { Write-Host "[icon-pause] $_" }
if (-not $ok) { exit 1 }
