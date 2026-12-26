# LB calls off an ordinary pass while RT (or RB, the saucer pass) is held, with the Skill Stick. The scripted pad
# (NHL_ICON_PASSING_TEST=2, shared/diagnostics/icon_pass_driver.cpp) goes after the puck and tries RT and RB, with and without LB.
# PASS: passes without LB left the stick, none with LB did. -IconPassing: the same with icon passing on.
# Artifact: out\bench\<Tag>\pass_cancel.txt.
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\pass_cancel_test.ps1 -GameRoot <game> [-Seconds 90] [-Seed 7] [-IconPassing]
# Needs a test profile (documentation/workflows/test-speed-bench.md) and the dev build.
param([Parameter(Mandatory = $true)][string]$GameRoot, [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
      [string]$Tag = "pass-cancel", [int]$Seconds = 90, [int]$Seed = 7, [switch]$IconPassing)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$run = Join-Path $repo "out\bench\$Tag"
$vars = "NHL_ICON_PASSING=$([int][bool]$IconPassing),NHL_ICON_PASSING_TEST=2,NHL_HEADLESS=1,NHL_VK_WINDOW=1280x720,NHL_VK_FULLSCREEN=0"
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") -GameRoot $GameRoot -Exe $Exe `
    -Tag $Tag -FpsCap 60 -Seconds $Seconds -Seed $Seed -Env $vars *> "$run.txt"
$left = 0; $tries = @()
foreach ($m in Select-String -Path (Join-Path $run "bench.log") -Pattern '\[cancel-test\] (begins|a pass left|turn \d+: (R[TB])( \+ LB)?, puck (\w+))') {
    $g = $m.Matches[0].Groups
    if ($g[1].Value -eq "begins") { $left = 0; continue }   # one that was under way before is not his
    if ($g[1].Value -eq "a pass left") { $left++; continue }
    $tries += [pscustomobject]@{ Button = $g[2].Value; LB = $g[3].Success; Passes = $left; Puck = $g[4].Value }
    $left = 0
}
$plain = @($tries | Where-Object { -not $_.LB -and $_.Passes }); $off = @($tries | Where-Object LB)
$ok = $plain.Count -ge 2 -and $off.Count -ge 2 -and -not @($off | Where-Object Passes).Count
$report = @($tries | ForEach-Object { "$($_.Button)$(if ($_.LB) { ' + LB' }): passes $($_.Passes), puck $($_.Puck)" }) + "result: $(if ($ok) { 'PASS' } else { 'FAIL' })"
Set-Content (Join-Path $run "pass_cancel.txt") $report
$report | ForEach-Object { Write-Host "[pass-cancel] $_" }
if (-not $ok) { exit 1 }
