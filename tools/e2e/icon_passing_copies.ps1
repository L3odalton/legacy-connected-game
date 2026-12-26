# Icon passing on two copies of one match. The first plays with icon passing on and writes down the pads its
# simulation got. The second has the setting OFF, as an opponent's may be, plays by those pads and must reach the
# same game state on every tick, with the same passes. No server is needed; what the network does to a pad is not part of it
# (the D-pad byte, which carries the setting, is sent whole: documentation/game/simulation-and-netplay.md).
#
# Artifacts: out\bench\icon-copy1\, icon-copy2\ (bench.log, probe_digest_*.csv), icon-copies.txt (the comparison).
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\icon_passing_copies.ps1 -GameRoot <game> [-Seconds 60]
param([Parameter(Mandatory = $true)][string]$GameRoot, [int]$Seconds = 60)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$bench = Join-Path $repo "out\bench"
$tape = Join-Path $bench "icon-copies.pads"
$test = Join-Path $PSScriptRoot "icon_passing_test.ps1"
function Play([string]$tag, [string]$extra, [switch]$Off) {
    $a = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $test, "-GameRoot", $GameRoot, "-Tag", $tag, "-Seconds", $Seconds,
           "-Env", "NHL_DET_STORYPIN=120,$extra")
    if ($Off) { $a += "-Off" }
    & powershell @a | Out-Null
    $log = Join-Path $bench "$tag\bench.log"
    @(Select-String -Path $log -Pattern '\[icon-pass\] .*' | ForEach-Object { $_.Matches[0].Value })
}
$one = Play "icon-copy1" "NHL_ICON_PASSING_RECORD=$tape"
$two = Play "icon-copy2" "NHL_ICON_PASSING_REPLAY=$tape" -Off
$csv = "icon-copy1", "icon-copy2" | ForEach-Object { (Get-ChildItem (Join-Path $bench $_) -Filter "probe_digest_*.csv" | Select-Object -First 1).FullName }
$report = @(python (Join-Path $repo "tools\analysis\digest_compare.py") $csv[0] $csv[1])
$ticks = if ("$report" -match 'common ticks: (\d+)') { [int]$Matches[1] } else { 0 }
$same = "$report" -match 'full hash: identical on every common tick' -and $ticks -ge 30 * $Seconds
# One copy can have played a moment longer.
$n = [Math]::Min($one.Count, $two.Count)
$passes = $n -ge 3 -and -not (Compare-Object ($one | Select-Object -First $n) ($two | Select-Object -First $n) -SyncWindow 0)
$report += "passes by icon: $($one.Count) and $($two.Count), the same: $passes"
$report += "result: $(if ($same -and $passes) { 'PASS' } else { 'FAIL' })"
Set-Content (Join-Path $bench "icon-copies.txt") $report
$report | ForEach-Object { Write-Host "[icon-copies] $_" }
if (-not ($same -and $passes)) { exit 1 }
