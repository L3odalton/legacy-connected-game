# The collision engine's bodies hold no broken value (shared/runtime/physics_body_guard.cpp). CPU-vs-CPU matches of
# one seed, so two runs of the same case play the same match; the probe writes a digest of every tick.
#
#   plain, stock           nothing is broken: with the guard and without it (NHL_BODY_GUARD=0) every tick is the same
#   impulse1, impulse2     now and then an impulse is not a number: both copies stay the same on every tick
#   push1, push2           likewise the push that moves an object out of another
#   position, momentum, turn   likewise a body's own value
#   puck, control          the puck's position (kind 4) every time, with the guard and without it: without, the contact
#                          stack fills up with the 297 records of the match of 2026-12-27
#
# PASS: the pairs are identical, the guard spoke in every broken case and never in plain, and the contact stack
# filled up in the control only. Artifacts: out\bench\body-<case>\, out\bench\physics-body.txt.
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\physics_body_test.ps1 -GameRoot <game> [-Seconds 45] [-AtOnce 2]
param([Parameter(Mandatory = $true)][string]$GameRoot,
      [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe", [int]$Seconds = 45, [int]$Seed = 1, [int]$AtOnce = 2,
      [string]$Only = "")   # e.g. "impulse1,impulse2"
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$bench = Join-Path $repo "out\bench"
$cases = [ordered]@{
    plain = ""; stock = "NHL_BODY_GUARD=0"
    impulse1 = "NHL_TEST_BODY=impulse"; impulse2 = "NHL_TEST_BODY=impulse"
    push1 = "NHL_TEST_BODY=push"; push2 = "NHL_TEST_BODY=push"
    position = "NHL_TEST_BODY=position"; momentum = "NHL_TEST_BODY=momentum"; turn = "NHL_TEST_BODY=turn"
    puck = "NHL_TEST_BODY=position:4"; control = "NHL_TEST_BODY=position:4,NHL_BODY_GUARD=0"
}
if ($Only) { foreach ($c in @($cases.Keys)) { if ($c -notin ($Only -split ",")) { $cases.Remove($c) } } }
# bench_playnow.ps1 stops other copies of the build it starts, so each case has its own: links to the one build.
$build = Split-Path (Join-Path $repo $Exe)
function Copy-Build([string]$c) {
    $dir = Join-Path $bench "body-build\$c"
    New-Item -ItemType Directory -Force $dir | Out-Null
    foreach ($f in @(Get-Item (Join-Path $repo $Exe)) + @(Get-ChildItem $build -Filter *.dll)) {
        $to = Join-Path $dir $f.Name
        if (Test-Path $to) { Remove-Item $to }
        New-Item -ItemType HardLink -Path $to -Target $f.FullName | Out-Null
    }
    Join-Path $dir (Split-Path $Exe -Leaf)
}
$running = @()
foreach ($c in $cases.Keys) {
    while (@($running | Where-Object { -not $_.HasExited }).Count -ge $AtOnce) { Start-Sleep -Milliseconds 500 }
    $vars = @("NHL_HEADLESS=1", "NHL_VK_FULLSCREEN=0", "NHL_DET_STORYPIN=120") + @($cases[$c] -split "," | Where-Object { $_ })
    $running += Start-Process powershell -PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $bench "body-$c.txt") -ArgumentList (
        "-NoProfile -ExecutionPolicy Bypass -File `"$(Join-Path $PSScriptRoot 'bench_playnow.ps1')`" -GameRoot `"$GameRoot`" " +
        "-Exe `"$(Copy-Build $c)`" -Tag body-$c -FpsCap 60 -Seconds $Seconds -Seed $Seed -Env `"$($vars -join ',')`"")
    Start-Sleep -Seconds 3
}
$running | Wait-Process

$ok = $true
$report = @()
$seen = @{}
foreach ($c in $cases.Keys) {
    $log = Join-Path $bench "body-$c\bench.log"
    $lines = if (Test-Path $log) { Get-Content $log } else { @() }
    $said = @($lines -match '\[body\] object').Count
    $full = @($lines -match 'the contact stack is full').Count
    $csv = (Get-ChildItem (Join-Path $bench "body-$c") -Filter "probe_digest_*.csv" -ErrorAction SilentlyContinue | Select-Object -First 1).FullName
    $ticks = if ($csv) { @(Get-Content $csv).Count - 1 } else { 0 }
    $seen[$c] = $csv
    $good = ($ticks -ge 30 * $Seconds -or $c -eq "control") -and $(switch ($c) {
        { $_ -in "plain", "stock" } { $said -eq 0 -and $full -eq 0 }
        "control" { $full -gt 0 }
        default { $said -gt 0 -and $full -eq 0 } })
    $ok = $ok -and $good
    $report += "$c : $ticks ticks, guard spoke $said times, contact stack full $full times: $(if ($good) { 'ok' } else { 'NOT ok' })"
}
foreach ($pair in @("plain", "stock"), @("impulse1", "impulse2"), @("push1", "push2")) {
    if (-not ($cases.Contains($pair[0]) -and $cases.Contains($pair[1]))) { continue }
    $diff = if ($seen[$pair[0]] -and $seen[$pair[1]]) { "$(python (Join-Path $repo 'tools\analysis\digest_compare.py') $seen[$pair[0]] $seen[$pair[1]])" } else { "" }
    $same = $diff -match 'full hash: identical on every common tick'
    $ok = $ok -and $same
    $report += "$($pair -join ' and '): $(if ($same) { 'the same on every tick' } else { "NOT the same: $diff" })"
}
$report += "result: $(if ($ok) { 'PASS' } else { 'FAIL' })"
Set-Content (Join-Path $bench "physics-body.txt") $report
$report | ForEach-Object { Write-Host "[body-test] $_" }
if (-not $ok) { exit 1 }
