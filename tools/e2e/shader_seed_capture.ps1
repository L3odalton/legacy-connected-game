# Records the shader seed that ships beside the exe (shader_seed\, prepared before the game starts), without
# taking the focus. The files hold the game's shader microcode: they never go into git.
#
#   pwsh -File tools\e2e\shader_seed_capture.ps1 -GameRoot <game> -Out <folder> [-Exe <path>] [-From <older seed>]
#       [-Seconds 400] [-MenuMinutes 6] [-Only <session>,...]
#
# Sessions, all into one storage, so that each adds what the ones before did not draw:
#   high, default, low, very_low   the four graphics presets: a CPU-vs-CPU match with goals of both teams, a
#                                  penalty, replays, the intermissions, the end or overtime and shootout,
#                                  the pause menu and its instant replay
#   discrete                       Default with the render target passes of discrete GPUs
#   shootout                       a match on its way to the shootout as fast as it goes, not paused there
#   intro                          the pre-game show, not skipped
#   menus1, menus2                 the menu monkey through the front end (team and jersey selection, modes)
# Recorded with the paths of integrated GPUs (NHL_VK_CHEAPER_PASSES, NHL_VK_STATIC_TEXTURE_SIGNS), also on
# another GPU: the general shaders can be told from the ones for certain texture signs, not the other way around
# (VulkanPipelineCache::AdaptDescriptionToDevice). Record on AMD for the depth transfers of all vendors
# (VulkanRenderTargetCache::AppendPipelinesOfThisDevice). A new version of the storage formats needs a new seed: the game
# logs "seed is for a different version".
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$From = "",
    [string]$Profile = "out\bench\profile-template",
    [int]$Seconds = 400,
    [double]$MenuMinutes = 6,
    [string[]]$Only = @()
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
function Full([string]$p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $repo $p } }
$Exe = Full $Exe; $Out = Full $Out; $Profile = Full $Profile
$Only = @($Only -split "," | Where-Object { $_ })
$work = Join-Path $repo "out\seed-capture"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
$cache = "$work\cache"; $shareable = "$cache\shaders\shareable"
New-Item -ItemType Directory -Force "$work\exe", $shareable | Out-Null
Copy-Item $Exe, (Join-Path (Split-Path $Exe) "*.dll") "$work\exe"     # its own copy: no seed beside it, its own settings
$game = "$work\exe\nhllegacy.exe"
if ($From) { Copy-Item (Join-Path (Full $From) "454109EC.*") $shareable }

# kGraphicsPresets (shared/renderer/core/nhl_settings.h)
$presets = @{
    high     = "supersampling=2", "scene_resolution=100", "scene_msaa=1", "perf_hide=0", "player_models=0", "player_ssao=0", "player_self_shadows=0"
    default  = "supersampling=1", "scene_resolution=100", "scene_msaa=1", "perf_hide=0", "player_models=0", "player_ssao=0", "player_self_shadows=0"
    low      = "supersampling=1", "scene_resolution=100", "scene_msaa=0", "perf_hide=0", "player_models=0", "player_ssao=1", "player_self_shadows=1"
    very_low = "supersampling=1", "scene_resolution=75", "scene_msaa=0", "perf_hide=70", "player_models=1", "player_ssao=1", "player_self_shadows=1"
}
function Set-Preset([string]$name) {
    Set-Content "$work\exe\nhl_enhancements.ini" ($presets[$name] + @("ffx_effect=bilinear", "scene_aa=1", "shadow_softness=0", "anisotropic=5", "crowd=0", "fps_cap=60")) -Encoding ascii
}
function Get-Count([string]$file, [int]$header, [int]$record) {
    if (Test-Path $file) { ((Get-Item $file).Length - $header) / $record } else { 0 }
}
$env:NHL_HEADLESS = "1"; $env:NHL_MUTE = "1"; $env:NHL_NO_DISPLAY_AWAKE = "1"
$common = "NHL_VK_STATIC_TEXTURE_SIGNS=1,NHL_VK_WINDOW=1280x720,NHL_VK_FULLSCREEN=0,NHL_VP6_FFMPEG=$repo\tools\release\vendor\ffmpeg\ffmpeg.exe"
# Live-play ticks. A tie goes on to overtime and the shootout, a win ends with the three stars.
$tie = "200:goal:home;450:minor;560:penalty-whistle;800:goal:away;1250:end"
$win = "200:goal:away;450:minor;560:penalty-whistle;800:goal:away;1250:end"
$sessions = @(
    @{ name = "default";  preset = "default";  env = "NHL_VK_CHEAPER_PASSES=1,NHL_TEST_EVENTS=$tie" },
    @{ name = "high";     preset = "high";     env = "NHL_VK_CHEAPER_PASSES=1,NHL_TEST_EVENTS=$win" },
    @{ name = "low";      preset = "low";      env = "NHL_VK_CHEAPER_PASSES=1,NHL_TEST_EVENTS=$win" },
    @{ name = "very_low"; preset = "very_low"; env = "NHL_VK_CHEAPER_PASSES=1,NHL_TEST_EVENTS=$tie" },
    @{ name = "discrete"; preset = "default";  env = "NHL_VK_CHEAPER_PASSES=0,NHL_TEST_EVENTS=$win" },
    @{ name = "intro";    preset = "default";  env = "NHL_VK_CHEAPER_PASSES=1,NHL_TEST_EVENTS=200:goal:home"; intro = $true; seconds = 60 },
    @{ name = "shootout"; preset = "default";  env = "NHL_VK_CHEAPER_PASSES=1,NHL_TEST_EVENTS=30:goal:home;60:goal:away;200:end"; shootout = $true },
    @{ name = "menus1";   preset = "default";  monkey = 11 },
    @{ name = "menus2";   preset = "low";      monkey = 12 }
)
$pad = "$work\play.txt"
foreach ($s in $sessions) {
    if ($Only -and $Only -notcontains $s.name) { continue }
    Set-Preset $s.preset
    Write-Host "=== $($s.name)"
    if ($s.monkey) {
        $env:NHL_VK_STATIC_TEXTURE_SIGNS = "1"; $env:NHL_VK_CHEAPER_PASSES = "1"
        $dir = "$work\$($s.name)"; New-Item -ItemType Directory -Force $dir | Out-Null
        Copy-Item -Recurse $cache "$dir\cache"
        & pwsh -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "menu_monkey.ps1") -GameRoot $GameRoot -Exe $game -Profile $Profile `
            -Seed $s.monkey -Steps 100000 -Minutes $MenuMinutes -Out $dir | Select-Object -Last 6 | Write-Host
        Copy-Item "$dir\cache\shaders\shareable\*" $shareable -Force
        Remove-Item Env:NHL_VK_STATIC_TEXTURE_SIGNS, Env:NHL_VK_CHEAPER_PASSES
    } else {
        $n = if ($s.seconds) { $s.seconds } else { $Seconds }
        # The pause menu with its instant replay early in play. UP: it remembers the choice, and A must resume.
        $lines = @("wait 14000", "START", "wait 3000", "shot pause", "DOWN", "wait 800", "A", "wait 3000", "A", "wait 1000",
                   "RX 25000 2500", "RY 20000 1500", "RB", "wait 1500", "RB", "wait 1500", "shot instant_replay",
                   "B", "wait 2500", "UP", "wait 800", "A", "wait 3000", "shot play_1")
        # Play on its own until about the end of the first period. Then A goes on from a report, B leaves an instant
        # replay A may have opened, START begins the next period (or pauses play, which the next A ends).
        if ($s.shootout) { $lines = @("wait 5000") }
        for ($k = 2; $k -le $(if ($s.shootout) { 6 } else { 14 }); $k++) { $lines += "wait 10000", "shot play_$k" }
        for ($k = 15; $k -le 75; $k++) {
            $lines += "wait 1500", "A", "wait 3000", "B", "wait 1500"
            # The shootout's shots play on their own.
            if (-not $s.shootout -or $k -lt 30) { $lines += "START", "wait 1500" }
            if ($k % 2 -eq 0) { $lines += "shot play_$k" }
        }
        Set-Content $pad $lines -Encoding ascii
        # A process of its own: the bench sets environment variables that the next session must not see.
        $a = @("-GameRoot", $GameRoot, "-Exe", $game, "-CpuVsCpu", "-Seconds", $n, "-FpsCap", 60, "-Tag", "seed-$($s.name)", "-Cache", $cache,
               "-PadMoves", $pad, "-Env", "$common,$($s.env)")
        if ($s.intro) { $a += "-Intro" }
        & pwsh -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "bench_playnow.ps1") @a | Select-String "FAILED|fps avg|hitches|in gameplay" | Write-Host
    }
    Write-Host ("    descriptions {0}, shaders {1:N0} KB, transfers {2}" -f (Get-Count "$shareable\454109EC.fbo.vk.xpso" 12 68),
        ((Get-Item "$shareable\454109EC.xsh").Length / 1KB), (Get-Count "$shareable\454109EC.fbo.vk.xrtp" 24 8))
}
New-Item -ItemType Directory -Force $Out | Out-Null
Copy-Item "$shareable\454109EC.xsh", "$shareable\454109EC.fbo.vk.xpso", "$shareable\454109EC.fbo.vk.xrtp" $Out -Force
Get-ChildItem $Out | ForEach-Object { "{0,-24} {1,8} bytes" -f $_.Name, $_.Length }
