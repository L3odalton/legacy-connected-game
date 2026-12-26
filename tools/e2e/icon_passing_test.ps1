# Icon passing in a Play Now game (shared/gameplay/icon_passing.h). The game plays for the scripted pad
# (NHL_ICON_PASSING_TEST=1, shared/diagnostics/icon_pass_driver.cpp): it goes after the puck and passes by icon,
# A, B, X and Y in turn, tapped and held, then one ordinary pass.
# Read from the log: "[icon-pass] player <p> to <r>[ saucer], launched to him|another".
#
# PASS: at least -Passes chosen passes left the stick, every one to the chosen teammate, ground and saucer ones
# among them. With -Off the setting is off and the same pad must not bring about a single one.
# Artifacts: out\bench\<Tag>\ (bench.log, icons_NN.png: the window with the icons, icon_passing.txt).
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\icon_passing_test.ps1 -GameRoot <game> [-Exe <dev build>] [-Seconds 60] [-Off] [-PlayStation]
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$Tag = "icon-passing",
    [int]$Seconds = 60, [int]$Seed = 7,
    [int]$Passes = 5,
    [switch]$Off,
    [switch]$PlayStation,   # the pad says it is one: its icons
    [string]$Env = ""
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$run = Join-Path $repo "out\bench\$Tag"
$log = Join-Path $run "bench.log"
$vars = @("NHL_ICON_PASSING=$(if ($Off) { 0 } else { 1 })", "NHL_ICON_PASSING_TEST=1", "NHL_HEADLESS=1",
          "NHL_VK_WINDOW=1280x720", "NHL_VK_FULLSCREEN=0")
if ($Env) { $vars += $Env -split "," }
# With a test profile the quick way through the menus (documentation/workflows/test-speed-bench.md).
$walk = if (Test-Path (Join-Path $repo "out\bench\profile-template")) { "" } else { "-Classic -PadSide Home" }
New-Item -ItemType Directory -Force (Split-Path $run) | Out-Null
if (Test-Path $log) { Remove-Item $log }
if ($PlayStation) {
    $moves = Join-Path (Split-Path $run) "$Tag-pad.txt"
    Set-Content $moves -Encoding ascii @("kind playstation", "wait $($Seconds * 1000)")
    $walk += " -PadMoves `"$moves`""
}
$bench = Start-Process powershell -PassThru -WindowStyle Hidden -RedirectStandardOutput "$run.txt" -ArgumentList (
    "-NoProfile -ExecutionPolicy Bypass -File `"$(Join-Path $PSScriptRoot 'bench_playnow.ps1')`" -GameRoot `"$GameRoot`" " +
    "-Exe `"$Exe`" -Tag $Tag $walk -FpsCap 60 -Seconds $Seconds -Seed $Seed -Env `"$($vars -join ',')`"")

# The dev pad's "shot" is the game's picture without the icons, so the window itself is taken.
Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.Drawing; using System.Runtime.InteropServices;
public static class IconShot {
  [StructLayout(LayoutKind.Sequential)] struct R { public int l, t, r, b; }
  [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  public static bool Take(IntPtr h, string file) {
    R r; if (h == IntPtr.Zero || !GetClientRect(h, out r) || r.r < 1) return false;
    using (var b = new Bitmap(r.r, r.b)) {
      using (var g = Graphics.FromImage(b)) { var dc = g.GetHdc(); PrintWindow(h, dc, 3); g.ReleaseHdc(dc); }
      b.Save(file); return true;
    }
  }
}
'@
$taken = 0
while (-not $bench.HasExited) {
    Start-Sleep -Milliseconds 100
    if (-not (Test-Path $log)) { continue }
    $ups = @(Select-String -Path $log -Pattern '\[icon-test\] turn \d+: the icons are up' -ErrorAction SilentlyContinue).Count
    if ($ups -le $taken) { continue }
    $taken = $ups
    $id = [regex]::Match((Get-Content "$run.txt" -Raw), 'pid (\d+)').Groups[1].Value
    $game = Get-Process -Id $id -ErrorAction SilentlyContinue
    if ($game) { [void][IconShot]::Take($game.MainWindowHandle, (Join-Path $run ("icons_{0:D2}.png" -f $taken))) }
}
$seen = @(Select-String -Path $log -Pattern '\[icon-pass\] player (-?\d+) to (-?\d+)( saucer)?, launched to (him|another)' |
    ForEach-Object { $g = $_.Matches[0].Groups; [pscustomobject]@{ Saucer = $g[3].Success; Him = $g[4].Value -eq "him"; Line = $_.Line } })
$wrong = @($seen | Where-Object { -not $_.Him })
$saucers = @($seen | Where-Object Saucer)
# In some moves the skater kicks the puck away instead: towards the chosen one, but the game names no receiver.
$kicks = @(Select-String -Path $log -Pattern '\[icon-pass\] player -?\d+ kicks towards -?\d+')
$tries = @(Select-String -Path $log -Pattern '\[icon-test\] turn').Count
$ok = if ($Off) { $tries -gt 0 -and -not $seen.Count -and -not $kicks.Count }
      else { $seen.Count -ge $Passes -and -not $wrong.Count -and $saucers.Count -and $saucers.Count -lt $seen.Count }
$report = @($seen.Line) + @($kicks.Line) + @("setting $(if ($Off) { 'off' } else { 'on' }), $tries tries: $($seen.Count) passes by icon (saucer $($saucers.Count)), to another player $($wrong.Count); ticks asking for a kick $($kicks.Count)",
                           "result: $(if ($ok) { 'PASS' } else { 'FAIL' })")
Set-Content (Join-Path $run "icon_passing.txt") $report
$report | Select-Object -Last 30 | ForEach-Object { Write-Host "[icon-test] $_" }
if (-not $ok) { exit 1 }
