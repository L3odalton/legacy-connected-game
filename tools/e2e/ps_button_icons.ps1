# The button icons follow the controller (shared/input/ps_buttons.cpp): boots a dev build once, offline,
# with two scripted pads, pad 1 an Xbox and pad 2 a PlayStation one, and opens the Game Manual, whose
# footer shows five of the icons. Then, with the screen open: the icons change to PlayStation when pad 2
# is used and back when pad 1 is, not while pad 1 is still busy; ten changes in a row; the same after a
# visit to other screens. The footer must be the same picture each time a kind comes back, but for the
# light that runs along it.
#
#   powershell -File tools\e2e\ps_button_icons.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>   build to test (default: the dev build; a release build has no scripted pads)
#     -Lock <file>  game window lock, created exclusively, deleted at the end ("" = none)
#
# Writes <Dir>\game.log, the pictures, the PlayStation icon files (ps-icons\, NHL_PS_BUTTONS_DUMP) and
# ps-icons.png (each beside the game's own); exits 1 when a check fails.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$Lock = (& "$PSScriptRoot\rig\default_lock.ps1"),
    [int]$Height = 720,
    [int]$TimeoutSec = 200
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"; $dump = Join-Path $Dir "ps-icons"
$log = Join-Path $Dir "game.log"; $pads = @((Join-Path $Dir "pad1.txt"), (Join-Path $Dir "pad2.txt"))
Remove-Item -Recurse -Force $user, $dump, $log -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $cache, $user | Out-Null
$profileSeed = Join-Path $repo "out\bench\profile-template"
if (Test-Path $profileSeed) { Copy-Item -Recurse -Force "$profileSeed\*" $user }  # past the first-run questions
Add-Type -AssemblyName System.Drawing
$ok = $true
function Check([string]$what, [bool]$pass, [string]$detail = "") {
    if (-not $pass) { $script:ok = $false }
    Write-Host ("{0} {1}{2}" -f $(if ($pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" }))
}
function Send([int]$pad, [string[]]$lines) {
    for ($try = 1; ; $try++) {
        try { Add-Content -Path $pads[$pad - 1] -Value ($lines -join "`r`n"); return }
        catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 50 }
    }
}
function LogText {
    if (-not (Test-Path $log)) { return "" }
    $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
    try { return (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Close() }
}
$script:marks = 0
function Finish([int]$pad) {  # the commands sent to the pad so far have run
    $script:marks++
    $m = "icons-$($script:marks)-ran"; Send $pad @("mark $m")
    for ($i = 0; $i -lt 300 -and -not (LogText).Contains("mark $m"); $i++) { Start-Sleep -Milliseconds 100 }
}
# The left half of the footer, where the icons are, as one string of its pixels' brightness.
function Footer([string]$name) {
    Send 1 @("shot $name", "wait 200"); Finish 1
    $b = New-Object Drawing.Bitmap (Join-Path $Dir "$name.png")
    try {
        $s = New-Object byte[] (120 * 22)
        for ($y = 0; $y -lt 22; $y++) { for ($x = 0; $x -lt 120; $x++) {
            $p = $b.GetPixel([int]($b.Width * (0.07 + 0.2 * $x / 120)), [int]($b.Height * (0.842 + 0.036 * $y / 22)))
            $s[$y * 120 + $x] = [byte](($p.R + $p.G + $p.B) / 3) } }
        return ,$s
    } finally { $b.Dispose() }
}
function Off($a, $b) { $n = 0; for ($i = 0; $i -lt $a.Length; $i++) { if ([Math]::Abs($a[$i] - $b[$i]) -gt 24) { $n++ } }; $n }

$ini = Join-Path (Split-Path $exePath) "nhl_enhancements.ini"
$iniBackup = if (Test-Path $ini) { Get-Content $ini } else { $null }
$set = @{ NHL_VK_BACKEND = "1"; NHL_MUTE = "1"; NHL_INPUT_FOCUS = "0"; NHL_LOG_ASSET_OPENS = "1"; NHL_FPS_CAP = "60"
    NHL_HEADLESS = "1"; NHL_SCHEDULE_OFFLINE = "1"; NHL_NO_DISPLAY_AWAKE = "1"; NHL_ONLINE = "0"
    NHL_DEV_PAD = $pads[0]; NHL_DEV_PAD2 = $pads[1]; NHL_PS_BUTTONS_DUMP = $dump
    NHL_MATCH_SERVER = $null; NHL_ACCOUNT_TOKEN = $null; NHL_BUTTON_ICONS = $null }
$before = @{}
foreach ($k in $set.Keys) { $before[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $set[$k]) }
$locked = $false; $game = $null
try {
    if ($Lock) {
        $end = (Get-Date).AddMinutes(30)
        while (-not $locked) {
            try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; $locked = $true }
            catch { if ((Get-Date) -gt $end) { throw "lock $Lock held for 30 min" }; Start-Sleep -Seconds 15 }
        }
    }
    Set-Content $ini -Encoding ascii -Value (@($iniBackup | Where-Object { $_ -and $_ -notmatch '^(display_mode|fullscreen|window_width|window_height|render_1080p|supersampling|button_icons)=' }) +
        @("display_mode=0", "fullscreen=0", "window_width=$([int]($Height * 16 / 9))", "window_height=$Height",
          "render_1080p=$([int]($Height -eq 1080))", "supersampling=$([Math]::Max(1, [Math]::Floor($Height / 720)))"))
    Set-Content $pads[0] ""; Set-Content $pads[1] "kind playstation"
    $game = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"", "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
    $deadline = (Get-Date).AddSeconds($TimeoutSec); $picker = $false; $menu = $false
    while (-not $menu -and -not $game.HasExited -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $text = LogText
        if (-not $picker -and $text.Contains("languageselect.big")) { $picker = $true; Send 1 "wait 3000", "A" }
        if ($text.Contains("[db-open] db\nhlng.db")) { Send 1 "START 100" }
        $menu = $text -match "draws/frame=(8[5-9]|9\d|\d{3,})"
    }
    Check "the first menu" $menu
    if ($menu) {
        Start-Sleep -Seconds 4
        Send 1 "BACK", "wait 3500"
        $xbox = Footer "xbox"
        # The stick clicks do nothing here. Pad 1 is quiet long enough by then.
        Send 2 "RS 100", "wait 300"; Finish 2
        $ps = Footer "playstation"
        Check "the open screen changes to PlayStation icons" ((Off $xbox $ps) -gt 200) "$(Off $xbox $ps) of 2640 points"
        # Both in use: pad 1 keeps the icons.
        Start-Sleep -Milliseconds 1700
        Send 1 "LS 100", "wait 300"; Finish 1
        $back = Footer "xbox-again"
        Check "and back" ((Off $xbox $back) -lt 60) "$(Off $xbox $back) points"
        $changes = [regex]::Matches((LogText), "loaded pictures exchanged").Count
        Send 1 (1..12 | ForEach-Object { "LS 100", "wait 300" }); Send 2 (1..12 | ForEach-Object { "RS 100", "wait 290" })
        Finish 1; Finish 2
        Check "no flicker while both pads are used" ([regex]::Matches((LogText), "loaded pictures exchanged").Count -eq $changes)
        Send 2 "kind none"; Finish 2   # from here on pad 1 alone, unplugged and plugged in as the other kind
        Send 1 (1..10 | ForEach-Object { $(if ($_ % 2) { "kind playstation" } else { "kind xbox" }), "wait 150" })
        Send 1 "B", "wait 3000", "kind playstation", "wait 100", "DOWN", "wait 700", "UP", "wait 700", "BACK", "wait 3500"
        $ps2 = Footer "playstation-later"
        Send 1 "kind xbox", "wait 300"
        $xbox2 = Footer "xbox-later"
        Check "after ten changes and other screens: PlayStation" ((Off $ps $ps2) -lt 60) "$(Off $ps $ps2) points"
        Check "after ten changes and other screens: Xbox" ((Off $xbox $xbox2) -lt 60) "$(Off $xbox $xbox2) points"
        $text = LogText
        $ms = @([regex]::Matches($text, "pictures exchanged in ([0-9.]+) ms") | ForEach-Object { [double]$_.Groups[1].Value })
        Check "every change took under 5 ms" ($ms.Count -ge 12 -and ($ms | Measure-Object -Maximum).Maximum -lt 5) "$($ms.Count) changes, longest $(($ms | Measure-Object -Maximum).Maximum) ms"
        $bad = @([regex]::Matches($text, "\[ps-buttons\] [^\r\n]*(kept|any more)[^\r\n]*") | ForEach-Object { $_.Value })
        Check "no icon stayed behind" ($bad.Count -eq 0) ($bad -join "; ")
    }
} finally {
    if ($game -and -not $game.HasExited) { $game.Kill(); $game.WaitForExit(10000) | Out-Null }
    if ($null -ne $iniBackup) { Set-Content $ini $iniBackup -Encoding ascii } else { Remove-Item $ini -ErrorAction SilentlyContinue }
    foreach ($k in $before.Keys) { [Environment]::SetEnvironmentVariable($k, $before[$k]) }
    if ($locked) { Remove-Item $Lock -ErrorAction SilentlyContinue }
}
# Each PlayStation icon beside the game's own (tools/content/ps_button_art.py --compare).
if (Test-Path $dump) { py (Join-Path $repo "tools\content\ps_button_art.py") --compare $dump --game $GameRoot --out (Join-Path $Dir "ps-icons.png") }
Write-Host ("[ps-buttons] {0} (pictures in {1})" -f $(if ($ok) { "PASS" } else { "FAIL" }), $Dir)
exit $(if ($ok) { 0 } else { 1 })
