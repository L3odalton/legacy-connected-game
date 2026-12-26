# Icon passing in a Play Now game (shared/gameplay/icon_passing.h). The game plays for the scripted pad
# (NHL_ICON_PASSING_TEST=1, shared/diagnostics/icon_pass_driver.cpp): it goes after the puck and passes by icon,
# A, B, X, Y and RB in turn, tapped and held, then one ordinary pass.
# Read from the log: "[icon-pass] player <p>[ (goalie)] to <r> by <button>[ saucer], launched to him|another".
#
# PASS: at least -Passes chosen passes left the stick, every one to the chosen teammate, ground and saucer ones
# among them, and no saucer pass before the button was let go. With -Off the setting is off and the same pad must not bring about a single one.
# -Case six: the pad's goalie is pulled, so there are five receivers; RB and three more must have passed.
# -Case goalie: loose pucks come to rest by the pad's goalie; he must have passed by icon.
# -Case pause: the pause menu opens again and again while the pad goes on; no icon may be on the screen in it.
# Artifacts: out\bench\<Tag>\ (bench.log, icons_NN.png: the window with the icons, icon_passing.txt).
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\icon_passing_test.ps1 -GameRoot <game> [-Exe <dev build>] [-Seconds 60] [-Off] [-PlayStation]
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$Tag = "icon-passing",
    [int]$Seconds = 60, [int]$Seed = 7,
    [int]$Passes = 5,
    [ValidateSet("", "six", "goalie", "pause")][string]$Case = "",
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
if ($Case -eq "six") { $vars += @("NHL_TEST_EMPTY_NETS=2", "NHL_ICON_PASSING_FEED=skater") }
if ($Case -eq "goalie") { $vars += "NHL_ICON_PASSING_FEED=goalie" }
if ($Env) { $vars += $Env -split "," }
# With a test profile the quick way through the menus (documentation/workflows/test-speed-bench.md).
$walk = if (Test-Path (Join-Path $repo "out\bench\profile-template")) { "" } else { "-Classic -PadSide Home" }
New-Item -ItemType Directory -Force (Split-Path $run) | Out-Null
if (Test-Path $log) { Remove-Item $log }
if ($PlayStation -or $Case -eq "pause") {
    $moves = Join-Path (Split-Path $run) "$Tag-pad.txt"
    Set-Content $moves -Encoding ascii (@(if ($PlayStation) { "kind playstation" }) + @(
        if ($Case -eq "pause") { 1..[Math]::Max(1, [int]($Seconds / 9)) | ForEach-Object { "wait 5000", "START", "wait 3500", "START" } }
        else { "wait $($Seconds * 1000)" }))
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
$seen = @(Select-String -Path $log -Pattern '\[icon-pass\] player (-?\d+)( \(goalie\))? to (-?\d+) by (\w+)( saucer)?, launched to (him|another)' |
    ForEach-Object { $g = $_.Matches[0].Groups; [pscustomobject]@{ Goalie = $g[2].Success; Button = $g[4].Value; Saucer = $g[5].Success; Him = $g[6].Value -eq "him"; Line = $_.Line } })
$wrong = @($seen | Where-Object { -not $_.Him })
$saucers = @($seen | Where-Object Saucer)
# In some moves the skater kicks the puck away instead: towards the chosen one, but the game names no receiver.
$kicks = @(Select-String -Path $log -Pattern '\[icon-pass\] player -?\d+ kicks towards -?\d+')
$early = 0; $down = $false
foreach ($m in Select-String -Path $log -Pattern '\[icon-test\] (turn \d+: the icons|the button is let go)|\[icon-pass\] .* saucer') {
    if ($m.Line -match 'the icons') { $down = $true } elseif ($m.Line -match 'let go') { $down = $false } elseif ($down) { $early++ }
}
$buttons = @($seen.Button | Sort-Object -Unique)
$goalies = @($seen | Where-Object Goalie)
$paused = @(Select-String -Path $log -Pattern '\[icon-test\] paused with the puck').Count
$inPause = @(Select-String -Path $log -Pattern '\[icon-test\] ICONS IN THE PAUSE').Count
$tries = @(Select-String -Path $log -Pattern '\[icon-test\] turn').Count
$ok = if ($Off) { $tries -gt 0 -and -not $seen.Count -and -not $kicks.Count }
      elseif ($wrong.Count -or $early -or $inPause) { $false }
      elseif ($Case -eq "goalie") { $goalies.Count -gt 0 }
      elseif ($Case -eq "pause") { $paused -gt 0 -and $seen.Count }
      elseif ($Case -eq "six" -and ($buttons.Count -lt 4 -or $buttons -notcontains "RB")) { $false }
      else { $seen.Count -ge $Passes -and -not $wrong.Count -and $saucers.Count -and $saucers.Count -lt $seen.Count }
$report = @($seen.Line) + @($kicks.Line) + @("setting $(if ($Off) { 'off' } else { 'on' }), $tries tries: $($seen.Count) passes by icon (saucer $($saucers.Count)), to another player $($wrong.Count); ticks asking for a kick $($kicks.Count)",
                           "buttons $($buttons -join ' '); saucer passes before the button was let go $early; by the goalie $($goalies.Count); pauses with the puck $paused, with icons $inPause",
                           "result: $(if ($ok) { 'PASS' } else { 'FAIL' })")
Set-Content (Join-Path $run "icon_passing.txt") $report
$report | Select-Object -Last 30 | ForEach-Object { Write-Host "[icon-test] $_" }
if (-not $ok) { exit 1 }
