# Exact pictures for renderer changes: GPU traces of a scripted match, drawn again without the game.
#   traces.ps1 -Capture [-Exe <path>]                                      records the traces
#   traces.ps1 -Replay -Tag <name> [-Scale 1|1.5|2|3] [-Exe <path>] [-Env "k=v,k=v"]
#                                                                          draws every one of them
#   compare.py set out\rendertest\replay_<a> out\rendertest\replay_<b>     compares two replays
# A live match never draws the same picture twice; a trace holds the GPU commands of two frames and
# all the memory they read, so two replays by one build must give the same picture (the same hash).
# -Capture plays the match of run.ps1 (seed 1, CPU against CPU, a goal on demand) through
# tools\e2e\bench_playnow.ps1 with trace_pad.txt and leaves <name>.xtr in out\rendertest\traces\, with
# <name>_live.png, the picture the game showed about then. The traces hold game data: they stay here.
# A replay fails too when another anti-aliasing ran than the one that is set (scene_aa.ps1).
# -Replay writes out\rendertest\replay_<Tag>\<name>.png and <name>.log.
param(
    [switch]$Capture,
    [switch]$Replay,
    [string]$Tag = "",
    [ValidateSet("1", "1.5", "2", "3")][string]$Scale = "1",
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "C:\Code\XBOXrecomp\work\install\NHL Legacy\xbox\game",
    [string]$Ffmpeg = "",
    [string]$Env = "",
    [int]$TimeoutSec = 180      # one replay
)
$ErrorActionPreference = "Stop"
if ($Capture -eq $Replay) { throw "one of -Capture and -Replay" }
if ($Replay -and -not $Tag) { throw "-Replay needs -Tag <name>" }
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
if (-not $Ffmpeg) { $Ffmpeg = Join-Path $repo "tools\release\vendor\ffmpeg\ffmpeg.exe" }
. (Join-Path $PSScriptRoot "scene_aa.ps1")
$traces = Join-Path $repo "out\rendertest\traces"
$names = @("team_select", "opening_faceoff", "open_play", "goal_banner", "replay", "pause_menu")

# Only what is set here reaches the game: a variable left over from another run would change the picture.
$saved = @{}
Get-ChildItem Env: | Where-Object { $_.Name -match "^(NHL|REX)_" } | ForEach-Object { $saved[$_.Name] = $_.Value }
function Clear-GameEnv { Get-ChildItem Env: | Where-Object { $_.Name -match "^(NHL|REX)_" } | ForEach-Object { Remove-Item "Env:$($_.Name)" } }
# The extra officials are drawn by our own code from the game's state, which a replay does not have.
$common = @("NHL_FOUR_OFFICIALS=0")

function Invoke-Capture {
    New-Item -ItemType Directory -Force $traces | Out-Null
    foreach ($n in $names) { Remove-Item (Join-Path $traces "$n.xtr"), (Join-Path $traces "${n}_live.png") -Force -ErrorAction SilentlyContinue }
    $benchTag = "rt_traces"
    $run = Join-Path $repo "out\bench\$benchTag"
    if (Test-Path $run) { Remove-Item -Recurse -Force $run }
    # bench_playnow.ps1 takes its pad file only once the match is on. The menu is traced by a line put
    # behind its own: it waits 8 s there for the teams to load, and these lines run after that batch.
    $menu = Start-Job -ArgumentList (Join-Path $run "bench.log"), (Join-Path $run "pad.txt") -ScriptBlock {
        param($log, $pad)
        for ($i = 0; $i -lt 1200; $i++) {
            if ((Test-Path $log) -and (Select-String -Path $log -SimpleMatch "team-for-side native first called" -Quiet -ErrorAction SilentlyContinue)) {
                Start-Sleep -Seconds 3
                for ($try = 0; $try -lt 50; $try++) {
                    try { Add-Content -Path $pad -Value "trace team_select 2`r`nshot team_select_live" -ErrorAction Stop; return } catch { Start-Sleep -Milliseconds 100 }
                }
            }
            Start-Sleep -Milliseconds 300
        }
    }
    # 1x: the EDRAM contents are only saved without resolution scaling.
    $vars = @("NHL_VK_WINDOW=1280x720", "NHL_VK_FULLSCREEN=0", "NHL_VK_SS=1", "NHL_DET_STORYPIN=120",
              "NHL_TEST_EVENTS=300:goal:home", "NHL_VP6_FFMPEG=$Ffmpeg") + $common
    if ($Env) { $vars += $Env -split "," }
    $bench = @{ GameRoot = $GameRoot; Exe = $exePath; CpuVsCpu = $true; Seed = 1; FpsCap = 60; Seconds = 90; Tag = $benchTag
                PadMoves = (Join-Path $PSScriptRoot "trace_pad.txt"); Env = ($vars -join ",") }
    try { & (Join-Path $repo "tools\e2e\bench_playnow.ps1") @bench *> (Join-Path $traces "run.txt") }
    catch { Write-Host "the match failed: $_" }
    finally { Remove-Job $menu -Force }
    $missing = 0
    foreach ($n in $names) {
        $from = Join-Path $run "$n.xtr"
        if (Test-Path $from) { Move-Item $from $traces -Force } else { Write-Host "MISSING $n"; $missing++ }
        Copy-Item (Join-Path $run "${n}_live.png") $traces -Force -ErrorAction SilentlyContinue
    }
    $log = Join-Path $run "bench.log"
    if (Test-Path $log) {
        Copy-Item $log $traces -Force
        $lines = @(Select-String -Path $log -Pattern "\[dev-pad\] trace ")
        $lines | ForEach-Object { Write-Host ($_.Line -replace "^.*\[dev-pad\] ", "") }
        # A trace the game itself calls incomplete is no reference.
        $missing += @($lines | Where-Object { $_.Line -match "is incomplete" }).Count
    }
    Write-Host ("RESULT: {0} ({1})" -f $(if ($missing) { "FAIL" } else { "PASS" }), $traces)
    if ($missing) { return 1 } else { return 0 }
}

function Invoke-Replay {
    $files = @(Get-ChildItem $traces -Filter *.xtr -ErrorAction SilentlyContinue | Sort-Object Name)
    if (-not $files) { throw "no traces in $traces (run -Capture first)" }
    $out = Join-Path $repo "out\rendertest\replay_$Tag"
    if (Test-Path $out) { Remove-Item -Recurse -Force $out }
    $work = Join-Path $out "work"
    New-Item -ItemType Directory -Force (Join-Path $work "user"), (Join-Path $work "cache") | Out-Null
    $vars = @("NHL_VK_BACKEND=1", "NHL_VK_WINDOW=1280x720", "NHL_VK_FULLSCREEN=0", "NHL_VK_SS=$Scale",
              "NHL_HEADLESS=1", "NHL_MUTE=1", "NHL_NO_DISPLAY_AWAKE=1") + $common
    if ($Scale -eq "3") { $vars += "NHL_VK_SS_ALLOW_UNSAFE=1" }   # the game stops at 2x without it
    if ($Env) { $vars += $Env -split "," }
    foreach ($kv in $vars) { $k, $v = $kv -split "=", 2; Set-Item "Env:$k" $v }
    $failed = 0
    foreach ($f in $files) {
        $png = Join-Path $out "$($f.BaseName).png"
        $log = Join-Path $out "$($f.BaseName).log"
        $env:NHL_REPLAY_XTR = $f.FullName
        $env:NHL_REPLAY_OUT = $png
        $p = Start-Process -FilePath $exePath -WorkingDirectory $work -PassThru -ArgumentList @(
            "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$(Join-Path $work 'user')`"",
            "--cache_root", "`"$(Join-Path $work 'cache')`"", "--log_file", "`"$log`"")
        $null = $p.Handle   # without it the exit code is lost
        $why = ""
        if (-not $p.WaitForExit($TimeoutSec * 1000)) { $p.Kill(); $p.WaitForExit(); $why = "no end after $TimeoutSec s" }
        elseif ($p.ExitCode) { $why = "exit code $($p.ExitCode)" }
        elseif (-not (Test-Path $png)) { $why = "no picture" }
        elseif ($aa = Test-SceneAa $log) { $why = $aa -join "; " }
        if ($why) {
            $failed++
            Remove-Item $png -Force -ErrorAction SilentlyContinue
            Write-Host "FAIL $($f.BaseName): $why (see $log)"
        } else {
            # The same hash is the same picture, pixel for pixel: the PNG writer adds nothing of its own.
            Write-Host ("ok   {0}  {1}" -f $f.BaseName, (Get-FileHash $png -Algorithm SHA256).Hash.Substring(0, 16))
        }
    }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    Write-Host ("RESULT: {0} ({1} of {2} failed, {3})" -f $(if ($failed) { "FAIL" } else { "PASS" }), $failed, $files.Count, $out)
    if ($failed) { return 1 } else { return 0 }
}

$code = 1
try {
    Clear-GameEnv
    # The match runs like run.ps1's: these two are the caller's choice.
    if ($Capture) { foreach ($k in "NHL_HEADLESS", "NHL_MUTE") { if ($saved[$k]) { Set-Item "Env:$k" $saved[$k] } } }
    $code = if ($Capture) { Invoke-Capture } else { Invoke-Replay }
} finally {
    Clear-GameEnv
    foreach ($k in $saved.Keys) { Set-Item "Env:$k" $saved[$k] }
}
exit $code
