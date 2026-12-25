# The invite card, the F1 menu and the friend picker without RinkSide's services
# (shared/renderer/core/nhl_quick_menu.inc): boots a dev build once per window size, offline, with invites and
# friends made up by the scripted pad, goes to the first menu and photographs each of them.
#
#   powershell -File tools\e2e\invite_ui_test.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>       build to test (default: the dev build; a release build has no scripted pad)
#     -Heights 720,...  window heights, 16:9 (default 720, 1080, 1440, 2160)
#     -Lock <file>      game window lock, created exclusively, deleted at the end ("" = none)
#
#     -MenuScale 125    the menu size (menu_scale), percent
#
# Checks: a press made within 0.7 s of the card does not answer it; B declines one; Y puts it off (it waits in the menu);
# no card while the menu is open; the Guide button and View + Menu open the menu, on the tab used last; Very Low asks
# first and Cancel keeps the preset; a changed vibration and dead zone are saved and the dead zone acts on the game's
# pad read at once (the scripted pad is sent no rumble: that sample is only logged).
# Writes <Dir>\<height>_<xbox|ps>_<what>.png and the logs; exits 1 when a check fails.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int[]]$Heights = @(720, 1080, 1440, 2160),
    [int]$MenuScale = 100,
    [string]$Lock = (& "$PSScriptRoot\rig\default_lock.ps1"),
    [int]$TimeoutSec = 150
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$user = Join-Path $Dir "user"; $cache = Join-Path $Dir "cache"
New-Item -ItemType Directory -Force $user, $cache | Out-Null
$profileSeed = Join-Path $repo "out\bench\profile-template"
if (Test-Path $profileSeed) { Copy-Item -Recurse -Force "$profileSeed\*" $user }  # past the first-run questions
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class InvWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[InvWin]::SetProcessDPIAware() | Out-Null
$checks = @()
function Check([string]$what, [bool]$pass) {
    $script:checks += [pscustomobject]@{ what = $what; pass = $pass }
    Write-Host "[invite-ui] $(if ($pass) { 'PASS' } else { 'FAIL' }) $what"
}
function Send([string[]]$lines) {
    for ($try = 1; ; $try++) {
        try { Add-Content -Path $script:pad -Value ($lines -join "`r`n"); return }
        catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 50 }
    }
}
function LogText {
    if (-not (Test-Path $script:log)) { return "" }
    $f = [IO.File]::Open($script:log, 'Open', 'Read', 'ReadWrite')
    try { return (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Close() }
}
function Count([string]$pattern) { return [regex]::Matches((LogText), $pattern).Count }
function Saved([string]$line) { return @(Get-Content $ini) -contains $line }
function Press([string]$button, [int]$times = 1) {
    Send (1..$times | ForEach-Object { "$button 100", "wait 120" }); Start-Sleep -Milliseconds (250 * $times + 700)
}
# The window as it is shown, the overlay included, and its size against the one asked for.
function Photo([string]$name) {
    $script:game.Refresh(); $h = $script:game.MainWindowHandle
    $r = New-Object InvWin+RECT
    if ($h -eq 0 -or -not [InvWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { Check "photo $name" $false; return }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [InvWin]::PrintWindow($h, $dc, 3) | Out-Null
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save((Join-Path $Dir "$name.png")); $bmp.Dispose()
    if ($r.B -ne $script:height) { Write-Host "[invite-ui] note: $name is $($r.R)x$($r.B): Windows kept the window on the screen" }
}
function Run([int]$height, [string]$icons) {
    $script:height = $height
    $tag = "${height}_$icons"
    $script:log = Join-Path $Dir "$tag.log"; $script:pad = Join-Path $Dir "$tag.pad.txt"
    Remove-Item $script:log -ErrorAction SilentlyContinue
    Set-Content -Path $script:pad -Value ""
    Set-Content $ini -Encoding ascii -Value ($keep + @("display_mode=0", "fullscreen=0", "menu_scale=$MenuScale",
            "window_width=$([int]($height * 16 / 9))", "window_height=$height"))
    $env:NHL_DEV_PAD = $script:pad
    $env:NHL_BUTTON_ICONS = if ($icons -eq "ps") { "playstation" } else { "xbox" }
    $script:game = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"", "--cache_root", "`"$cache`"",
        "--log_file", "`"$($script:log)`"")
    try {
        $deadline = (Get-Date).AddSeconds($TimeoutSec)
        $picker = $false; $menu = $false
        while (-not $menu -and -not $script:game.HasExited -and (Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 500
            $text = LogText
            if (-not $picker -and $text.Contains("languageselect.big")) { $picker = $true; Send "wait 3000", "A" }
            if ($text.Contains("[db-open] db\nhlng.db")) { Send "START 100" }
            $menu = $text -match "draws/frame=(8[5-9]|9\d|\d{3,})"
        }
        Check "${tag}: the first menu" $menu
        if (-not $menu) { return }
        Start-Sleep -Seconds 4

        # The card: a game of a league. The early A must not answer it.
        Send "invite game Eisbrecher_Nord 600 Winterliga Nord", "wait 250", "A"
        Start-Sleep -Seconds 2
        Photo "${tag}_card"
        Check "${tag}: the early A answered nothing" ((Count "invite from \S+ accepted") -eq 0)
        Send "Y 200"; Start-Sleep -Seconds 1
        Send "invite league L3odalton 600 Winterliga Nord"; Start-Sleep -Seconds 2
        Photo "${tag}_card_league"
        Send "A 200"; Start-Sleep -Seconds 1

        # The menu: Friends while an invite waits (the one put off), then every tab.
        $cards = Count "\[overlay\] invite card"
        Send "GUIDE 200"; Start-Sleep -Seconds 2
        Check "${tag}: the Guide button opens the menu" ((Count "\[overlay\] menu open") -eq 1)
        Check "${tag}: a waiting invite opens on Friends" ((Count "\[overlay\] quick page 0") -eq 1)
        Send "invite friendly Kufe77 180"; Start-Sleep -Seconds 2
        Check "${tag}: no card while the menu is open" ((Count "\[overlay\] invite card") -eq $cards)
        Photo "${tag}_friends"
        Press "RB"; Photo "${tag}_display"
        # V-Sync is the last row but one; changed, it says it waits for the next start.
        Press "DOWN" 10; Press "UP"; Press "RIGHT"
        Photo "${tag}_display_restart"
        Check "${tag}: V-Sync off is saved" (Saved "vsync=0")
        Press "RIGHT"
        Press "RB"; Photo "${tag}_graphics"
        Press "RIGHT" 2  # Default, Low, Very Low: the question
        Photo "${tag}_very_low"
        Press "B"
        Check "${tag}: Cancel keeps Very Low out" (-not (Saved "perf_hide=70"))
        Press "DOWN" 20
        Photo "${tag}_graphics_end"
        Press "RB"; Photo "${tag}_overlay"
        Press "RB"; Photo "${tag}_sound"
        Press "RB"; Photo "${tag}_controller"
        Send "Y 200"; Start-Sleep -Seconds 1
        Photo "${tag}_quit"
        Send "B 200", "wait 500", "B 200"; Start-Sleep -Seconds 2

        # Shut: the friendly shows as a card now, and B declines it.
        Check "${tag}: the waiting invite shows once the menu is shut" ((Count "\[overlay\] invite card") -eq $cards + 1)
        Send "B 200"; Start-Sleep -Seconds 1
        Check "${tag}: B declines it" ((Count "invite from Kufe77 declined") -eq 1)
        Send "VIEWMENU"; Start-Sleep -Seconds 1
        Check "${tag}: View + Menu opens the menu" ((Count "\[overlay\] menu open") -eq 2)
        # The invite put off still waits, so the menu is on Friends: decline it, go to Controller, shut and reopen.
        Press "X"; Press "RB" 5
        Send "B 200"; Start-Sleep -Seconds 1; Send "GUIDE 200"; Start-Sleep -Seconds 2
        Check "${tag}: the menu opens on the tab used last" ((Count "\[overlay\] quick page 5") -eq 3)
        # Vibration, then the left stick's dead zone: the default passes 9000 of the stick on, 30 % does not.
        Press "LEFT"
        Press "DOWN"; Press "RIGHT" 7
        Photo "${tag}_controller_changed"
        Check "${tag}: vibration is saved" (Saved "pad_rumble=75")
        Check "${tag}: the sample goes to the pad in use" ((Count "rumble sample: pad 0, 75%") -eq 1)
        Check "${tag}: the dead zone is saved" (Saved "pad_ls_deadzone=30")
        Check "${tag}: both are taken at once" ((Count "settings now: dead zone left 30%, right the game's, rumble 75%") -ge 1)
        Send "B 200"; Start-Sleep -Seconds 1
        Send "LX 9000 800"; Start-Sleep -Seconds 2
        Check "${tag}: the game's pad read has the new dead zone" ((Count "ls=\(9000,0\) rs=\(0,0\) -> buttons=0000 lt=0 rt=0 ls=\(0,0\)") -ge 1)
        Send "picker"; Start-Sleep -Seconds 2
        Photo "${tag}_picker"
        Send "B 200"; Start-Sleep -Seconds 1
        Check "${tag}: the game is still up" (-not $script:game.HasExited)
    } finally {
        if (-not $script:game.HasExited) { $script:game.Kill(); $script:game.WaitForExit(10000) | Out-Null }
    }
}
$ini = Join-Path (Split-Path $exePath) "nhl_enhancements.ini"
$iniBackup = if (Test-Path $ini) { Get-Content $ini } else { $null }
$keep = @($iniBackup | Where-Object { $_ -and $_ -notmatch '^(display_mode|fullscreen|window_width|window_height|menu_scale)=' })
$set = @{ NHL_VK_BACKEND = "1"; NHL_MUTE = "1"; NHL_INPUT_FOCUS = "0"; NHL_LOG_ASSET_OPENS = "1"; NHL_FPS_CAP = "60"; NHL_PAD_TUNING_LOG = "1"
    NHL_ONLINE_FRIENDS = "L3odalton,Kufe77,Puck_Mueller,Blueliner,Torwart_01"
    NHL_HEADLESS = "1"; NHL_SCHEDULE_OFFLINE = "1"; NHL_NO_DISPLAY_AWAKE = "1"  # a hidden window, no other server
    NHL_MATCH_SERVER = $null; NHL_ONLINE = "0"; NHL_ACCOUNT_TOKEN = $null; NHL_DEV_PAD = $null; NHL_BUTTON_ICONS = $null }
$before = @{}
foreach ($k in $set.Keys) { $before[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $set[$k]) }
$locked = $false
try {
    if ($Lock) {
        $end = (Get-Date).AddMinutes(30)
        while (-not $locked) {
            try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; $locked = $true }
            catch { if ((Get-Date) -gt $end) { throw "lock $Lock held for 30 min" }; Start-Sleep -Seconds 15 }
        }
    }
    foreach ($h in $Heights) { foreach ($icons in "xbox", "ps") { Run $h $icons } }
} finally {
    if ($null -ne $iniBackup) { Set-Content $ini -Encoding ascii -Value $iniBackup }
    elseif (Test-Path $ini) { Remove-Item $ini }
    foreach ($k in $before.Keys) { [Environment]::SetEnvironmentVariable($k, $before[$k]) }
    if ($locked) { Remove-Item $Lock -ErrorAction SilentlyContinue }
}
$failed = @($checks | Where-Object { -not $_.pass })
if ($failed.Count) { Write-Host "[invite-ui] FAIL: $(($failed.what) -join '; ')"; exit 1 }
Write-Host "[invite-ui] PASS"
