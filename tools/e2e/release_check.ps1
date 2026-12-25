# Checks a release build (documentation/workflows/release-build.md): it starts, writes its log, shows
# a picture, and a few switches that are only for the dev build do nothing. Needs no second PC and no
# server; one start of about a minute.
#
#   powershell -File tools\e2e\release_check.ps1 -GameRoot <game> [-Exe <nhllegacy.exe>] [-Dir <run dir>]
#     -Exe      default: out\build\win-amd64-vk-opt\release\nhllegacy.exe
#     -Dev      the exe is a dev build: every one of the switches must work. Run once in a while,
#               as proof that the check notices a switch that works.
#     -Visible  show the window (without: cloaked, NHL_HEADLESS)
#     -Seconds  when the picture is taken, from the start on (default 60: the title)
#
# The picture is <Dir>\title.png. The script only knows that it isn't empty: look at it.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = 'out\build\win-amd64-vk-opt\release\nhllegacy.exe',
    [string]$Dir = (Join-Path $env:TEMP 'rinkside-release-check'),
    [switch]$Dev,
    [switch]$Visible,
    [int]$Seconds = 60
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$path = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $path)) { throw "build not found: $path" }
$user = Join-Path $Dir 'user'
$log = Join-Path $Dir 'game.log'
$picture = Join-Path $Dir 'title.png'
$pad = Join-Path $Dir 'pad.txt'
New-Item -ItemType Directory -Force $user | Out-Null
Remove-Item $log, $picture -ErrorAction SilentlyContinue
Set-Content (Join-Path $user 'language.txt') '0'        # no language question
Set-Content $pad 'mark forbidden'
$toml = Join-Path (Split-Path $path) 'nhllegacy.toml'    # the SDK's settings file
if (Test-Path $toml) { throw "$toml exists: the check writes its own" }

Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.Runtime.InteropServices; using System.Drawing;
public static class RcWin {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  delegate bool Each(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] static extern bool EnumWindows(Each f, IntPtr p);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, System.Text.StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  public static IntPtr Of(int pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, p) => { uint of; GetWindowThreadProcessId(h, out of); var s = new System.Text.StringBuilder(64);
      GetClassName(h, s, 64); if (of == pid && s.ToString() == "RexWindowClass") { found = h; return false; } return true; }, IntPtr.Zero);
    return found; }
  // Saves the client area and returns how many different colours a grid of its points has.
  public static int Shoot(IntPtr h, string file) {
    RECT r; if (!GetClientRect(h, out r) || r.R < 16 || r.B < 16) return 0;
    using (var b = new Bitmap(r.R, r.B)) {
      using (var g = Graphics.FromImage(b)) { IntPtr dc = g.GetHdc(); PrintWindow(h, dc, 3); g.ReleaseHdc(dc); }
      b.Save(file, System.Drawing.Imaging.ImageFormat.Png);
      var seen = new System.Collections.Generic.HashSet<int>();
      for (int y = 0; y < 48; y++) for (int x = 0; x < 64; x++) seen.Add(b.GetPixel(x * r.R / 64, y * r.B / 48).ToArgb());
      return seen.Count; } }
}
'@

$set = @{ NHL_DEV_PAD = $pad; NHL_FPS_CAP = '57'; NHL_LOG_ASSET_OPENS = '1'; REX_AUDIO_MAXQFRAMES = '9'
          NHL_ONLINE = '0'; NHL_MUTE = '1'; NHL_NO_DISPLAY_AWAKE = '1' }
if (-not $Visible) { $set.NHL_HEADLESS = '1' }
$was = @{}
$p = $null
$colours = 0
$early = $false
try {
    Set-Content $toml 'readback_resolve = "full"'
    foreach ($k in $set.Keys) { $was[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $set[$k]) }
    $p = Start-Process $path -WorkingDirectory $Dir -PassThru -ArgumentList @('--game_data_root', "`"$GameRoot`"",
        '--user_data_root', "`"$user`"", '--log_file', "`"$log`"", '--scribble_heap=true')
    $early = $p.WaitForExit($Seconds * 1000)
    if (-not $early) { $colours = [RcWin]::Shoot([RcWin]::Of($p.Id), $picture) }
} finally {
    if ($p -and -not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }     # only the one started here
    foreach ($k in $was.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) }
    Remove-Item $toml -ErrorAction SilentlyContinue
}

$text = if (Test-Path $log) { Get-Content $log -Raw } else { '' }
$script:failed = 0
function Check([string]$what, [bool]$ok) {
    Write-Host ("{0}  {1}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $what)
    if (-not $ok) { $script:failed++ }
}
$kind = if ($Dev) { 'dev' } else { 'release' }
Check "runs for $Seconds s" (-not $early)
Check "the log names the build: $([regex]::Match($text, '\[build\] (dev|release) \S+').Value)" ($text -match "\[build\] $kind ")
Check 'the log names the graphics card' ($text -match "Vulkan device '")
Check 'the log has frame rates' ($text -match '\[nhl-vk-fps\] fps=')
Check "a picture, $colours colours of 3072 points: $picture" ($colours -gt 50)
# What each switch leaves in the log when it works.
$traces = [ordered]@{ 'NHL_DEV_PAD, scripted input' = '\[dev-pad\] mark forbidden'; 'NHL_FPS_CAP' = '\[frame-pacing\] cap 57 '
                      'NHL_LOG_ASSET_OPENS' = '\[asset-open\]'; 'nhllegacy.toml' = 'Loaded config: ' }
foreach ($t in $traces.GetEnumerator()) {
    if ($Dev) { Check "works: $($t.Key)" ($text -match $t.Value) } else { Check "no effect: $($t.Key)" ($text -notmatch $t.Value) }
}
if (-not $Dev) {
    foreach ($n in 'NHL_DEV_PAD', 'NHL_FPS_CAP', 'NHL_LOG_ASSET_OPENS', 'REX_AUDIO_MAXQFRAMES') {
        Check "ignored: $n" ($text -match "\[build\] ignored variables: .*\b$n\b")
    }
    Check 'ignored: --scribble_heap' ($text -match '\[build\] ignored flags: .*--scribble_heap')
    Check 'taken: NHL_ONLINE, NHL_MUTE' ($text -notmatch 'ignored variables: .*NHL_(ONLINE|MUTE)')
}
if ($script:failed) { Write-Host "$($script:failed) failed ($log)"; exit 1 }
Write-Host "passed ($log)"
