# The invite card, the F1 menu and the friend picker without RinkSide's services
# (shared/renderer/core/nhl_quick_menu.inc): boots a dev build once per window size, offline, with invites and
# friends made up by the scripted pad, goes to the first menu and photographs each of them.
#
#   powershell -File tools\e2e\invite_ui_test.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>       build to test (default: the dev build; a release build has no scripted pad)
#     -Heights 720,...  window heights, 16:9 (default 720, 1080, 1440, 2160)
#     -Lock <file>      game window lock, created exclusively, deleted at the end ("" = none)
#
# Checks: a press made within 0.7 s of the card does not answer it; B declines one; Y puts it off (it waits in the menu);
# no card while the menu is open; the Guide button and View + Menu open the menu.
# Writes <Dir>\<height>_<xbox|ps>_<what>.png and the logs; exits 1 when a check fails.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int[]]$Heights = @(720, 1080, 1440, 2160),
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
    Set-Content $ini -Encoding ascii -Value ($keep + @("display_mode=0", "fullscreen=0", "menu_scale=100",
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

        # The menu: the invite put off, one more, the friends; then the settings.
        $cards = Count "\[overlay\] invite card"
        Send "GUIDE 200"; Start-Sleep -Seconds 2
        Check "${tag}: the Guide button opens the menu" ((Count "\[overlay\] menu open") -eq 1)
        Send "invite friendly Kufe77 180"; Start-Sleep -Seconds 2
        Check "${tag}: no card while the menu is open" ((Count "\[overlay\] invite card") -eq $cards)
        Photo "${tag}_friends"
        Send "RB 200"; Start-Sleep -Seconds 1
        Photo "${tag}_settings"
        Send (1..14 | ForEach-Object { "DOWN 120", "wait 150" }); Start-Sleep -Seconds 6
        Photo "${tag}_settings_display"
        Send "Y 200"; Start-Sleep -Seconds 1
        Photo "${tag}_quit"
        Send "B 200", "wait 500", "B 200"; Start-Sleep -Seconds 2

        # Shut: the friendly shows as a card now, and B declines it.
        Check "${tag}: the waiting invite shows once the menu is shut" ((Count "\[overlay\] invite card") -eq $cards + 1)
        Send "B 200"; Start-Sleep -Seconds 1
        Check "${tag}: B declines it" ((Count "invite from Kufe77 declined") -eq 1)
        Send "VIEWMENU"; Start-Sleep -Seconds 1
        Check "${tag}: View + Menu opens the menu" ((Count "\[overlay\] menu open") -eq 2)
        Send "B 200"; Start-Sleep -Seconds 1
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
$set = @{ NHL_VK_BACKEND = "1"; NHL_MUTE = "1"; NHL_INPUT_FOCUS = "0"; NHL_LOG_ASSET_OPENS = "1"; NHL_FPS_CAP = "60"
    NHL_ONLINE_FRIENDS = "L3odalton,Kufe77,Puck_Mueller,Blueliner,Torwart_01"
    NHL_HEADLESS = "1"; NHL_SCHEDULE_OFFLINE = "1"; NHL_NO_DISPLAY_AWAKE = "1"  # a hidden window, no other server
    NHL_MATCH_SERVER = $null; NHL_ONLINE = $null; NHL_ACCOUNT_TOKEN = $null; NHL_DEV_PAD = $null; NHL_BUTTON_ICONS = $null }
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
