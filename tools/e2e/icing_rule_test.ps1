# Hybrid icing against the NHL rule in CPU against CPU matches (shared/gameplay/hybrid_icing.h, probe icing_probe.cpp).
#   line    releases judged from 1.7 m before the centre to 0.4 m past it: an icing starts exactly until the puck touches the red line
#   play    released pucks driven down the ice, the goalies as they play: icings are called, his speed reads as he goes
#   goalie  the same, judged as if the goalie went for the puck behind the goal line: always waved off
#   original  as line, with a season file that does not name the rule: the game's own 4 ft stay
#   bench   the same, judged as if he skated to the bench: never waved off, where the game's own test would
# PASS: as above. Artifact: out\bench\<Tag>\icing_rule.txt.
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\icing_rule_test.ps1 -GameRoot <game> -Case line [-Seconds 60] [-Seed 1]
# Needs a test profile (documentation/workflows/test-speed-bench.md) and the dev build.
param([Parameter(Mandatory = $true)][string]$GameRoot, [ValidateSet("line", "play", "goalie", "bench", "original")][string]$Case = "line",
      [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe", [string]$Tag = "icing-$Case", [int]$Seconds = 60, [int]$Seed = 1)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$run = Join-Path $repo "out\bench\$Tag"
$more = @{ line = "NHL_ICING_LINE=1"; original = "NHL_ICING_LINE=1"; play = "NHL_ICING_FORCE=1"; goalie = "NHL_ICING_FORCE=1,NHL_ICING_GOALIE=1"; bench = "NHL_ICING_FORCE=1,NHL_ICING_GOALIE=2" }[$Case]
$vars = "NHL_ICING_LOG=1,$more,NHL_HEADLESS=1,NHL_VK_WINDOW=1280x720,NHL_VK_FULLSCREEN=0"
# The game's folder by links, with a season file of its own.
$root = Join-Path $repo "out\bench\$Tag-game"
if (Test-Path $root) {   # the links alone, never what they lead to
    foreach ($d in @(Get-ChildItem $root -Directory) + @(Get-ChildItem (Join-Path $root "_mods") -Directory)) { if ($d.LinkType) { [IO.Directory]::Delete($d.FullName) } }
}
New-Item -ItemType Directory -Force (Join-Path $root "_mods\season") | Out-Null
foreach ($part in "", "_mods") {
    foreach ($f in Get-ChildItem (Join-Path $GameRoot $part)) {
        $to = Join-Path (Join-Path $root $part) $f.Name
        if ($f.Name -in "_mods", "season", "lc-files.txt" -or (Test-Path $to)) { continue }
        New-Item -ItemType $(if ($f.PSIsContainer) { "Junction" } else { "HardLink" }) -Path $to -Target $f.FullName | Out-Null
    }
}
$text = @(Get-Content (Join-Path $GameRoot "_mods\season\season.txt") | Where-Object { $_ -notmatch '^rule' })
if ($Case -ne "original") { $text += "rule = hybrid_icing" }
Set-Content (Join-Path $root "_mods\season\season.txt") $text
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") -GameRoot $root -Exe $Exe `
    -Tag $Tag -FpsCap 60 -Seconds $Seconds -Seed $Seed -CpuVsCpu -Env $vars *> "$run.txt"
$lines = @(Select-String -Path (Join-Path $run "bench.log") -Pattern '\[icing\] ' | ForEach-Object { $_.Line -replace '^.*\[icing\] ', '' })
$report = @($lines | Where-Object { $_ -match '^setting' })
$called = @($lines | Where-Object { $_ -match 'CALLED' }).Count
if ($Case -in "line", "original") {
    $wrong = 0; $starts = 0; $gained = 0; $between = 0
    foreach ($l in $lines) {
        if ($l -notmatch 'at (-?[\d.]+) m, gained from (-?[\d.]+) m, strength (\d+)-(\d+), phase (\d)') { continue }
        $at = [double]$Matches[1]; $line = [double]$Matches[2] - $(if ($Case -eq "original") { 1.2192 }); $on = $Matches[5] -ne "0"
        if ($Matches[3] -ne $Matches[4]) { continue }   # a team may be short-handed: free to ice it
        if ($on -ne ($at -le $line)) { $wrong++; $report += "wrong: $l" }
        if ($on) { $starts++; if ($at -gt $line - 1.2 -and $Case -eq "line") { $between++ } } else { $gained++ }
    }
    $report += "releases: $starts start an icing ($between of them within the game's own 4 ft), $gained have gained the line, $wrong wrong"
    $ok = ($between -ge 2 -or $Case -eq "original") -and $starts -ge 2 -and $gained -ge 2 -and -not $wrong
} else {
    $goes = @($lines | Where-Object { $_ -match 'goalie \d+ at .*ours waved off' })
    $only = @($lines | Where-Object { $_ -match 'goalie \d+ at .*ours stands, the game''s waved off' })
    $report += $goes + $only
    $report += "goalie waves it off: $($goes.Count) ($(@($goes | Where-Object { $_ -match 'phase 2' }).Count) after the goal line); only the game's own test would: $($only.Count); icings called: $called"
    $off = 0; $n = 0
    foreach ($l in $lines) {
        if ($l -notmatch 'went \((-?[\d.]+),(-?[\d.]+)\) m/s, reads \((-?[\d.]+),(-?[\d.]+)\)') { continue }
        $n++; if ([math]::Abs($Matches[1] - $Matches[3]) + [math]::Abs($Matches[2] - $Matches[4]) -gt 1) { $off++ }
    }
    $report += "goalie's speed: $n compared, $off differ by more than 1 m/s"
    $ok = switch ($Case) {
        "play" { $called -ge 1 -and $n -ge 10 -and $off -le $n / 10 }
        "goalie" { $goes.Count -ge 1 -and -not $called }
        "bench" { -not $goes.Count -and $only.Count -ge 1 -and $called -ge 1 }
    }
}
$report += "result: $(if ($ok) { 'PASS' } else { 'FAIL' })"
Set-Content (Join-Path $run "icing_rule.txt") $report
$report | ForEach-Object { Write-Host "[icing-rule] $_" }
if (-not $ok) { exit 1 }
