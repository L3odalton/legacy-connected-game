# One unattended run of a scripted match for renderer work: reference pictures and frame times.
#   run.ps1 -Tag <name> [-Scale 1|1.5|2] [-Window 1280x720] [-Seconds 60] [-Perf] [-FreshCache] [-Exe <path>] [-Env "k=v,k=v"]
#           [-Pad <file>]
# Pictures: the same match (seed 1, CPU against CPU) with a goal on demand, shots at fixed ticks
# (ref_pad.txt), written to out\rendertest\<Tag>\. -Perf plays without a frame cap instead and
# writes frames.csv; frames.py reads it. -Pad runs another dev-pad script than ref_pad.txt; the GPU
# traces it records are kept too (seq_pad.txt: long ones, for what builds up over frames).
# Fails too when another anti-aliasing ran than the one that is set (scene_aa.ps1).
param(
    [Parameter(Mandatory = $true)][string]$Tag,
    [string]$Scale = "1",
    [string]$Window = "1280x720",
    [int]$Seconds = 60,
    [switch]$Perf,
    [switch]$FreshCache,
    # With -Perf: leave V-Sync on, as a default install has it.
    [switch]$VSync,
    [string]$Exe = "",
    [string]$GameRoot = "C:\Code\XBOXrecomp\work\install\NHL Legacy\xbox\game",
    [string]$Ffmpeg = "",
    [string]$Pad = "",
    [string]$Env = ""
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $Ffmpeg) { $Ffmpeg = Join-Path $repo "tools\release\vendor\ffmpeg\ffmpeg.exe" }
$out = Join-Path $repo "out\rendertest\$Tag"
New-Item -ItemType Directory -Force $out | Out-Null
$vars = @("NHL_VK_WINDOW=$Window", "NHL_VK_FULLSCREEN=0", "NHL_VK_SS=$Scale", "NHL_DET_STORYPIN=120",
          "NHL_TEST_EVENTS=300:goal:home", "NHL_VP6_FFMPEG=$Ffmpeg")
$bench = @{ GameRoot = $GameRoot; CpuVsCpu = $true; Seed = 1; Seconds = $Seconds; Tag = "rt_$Tag" }
if ($Exe) { $bench.Exe = $Exe }
if ($FreshCache) { $bench.FreshCache = $true }
if ($Perf) {
    $vars += "NHL_FRAME_CSV=$(Join-Path $out 'frames.csv')"
    $bench.FpsCap = -1
    # V-Sync would hold the run at the refresh rate and hide the frame times being measured.
    if (-not $VSync) { $vars += "NHL_VK_NO_VSYNC=1" }
} else {
    $bench.FpsCap = 60
    $bench.PadMoves = if ($Pad) { (Resolve-Path $Pad).Path } else { Join-Path $PSScriptRoot "ref_pad.txt" }
}
if ($Env) { $vars += $Env -split "," }
$bench.Env = $vars -join ","
# bench_playnow.ps1 puts the variables into this process: put the caller's back afterwards, or this run's
# switches would still be on in the next run from the same shell.
$saved = @{}
$ours = { $_.Name -match "^(NHL|REX)_" }
Get-ChildItem Env: | Where-Object $ours | ForEach-Object { $saved[$_.Name] = $_.Value }
try {
    & (Join-Path $repo "tools\e2e\bench_playnow.ps1") @bench *> (Join-Path $out "run.txt")
    $code = $LASTEXITCODE
} finally {
    Get-ChildItem Env: | Where-Object $ours | ForEach-Object { Remove-Item "Env:$($_.Name)" }
    foreach ($k in $saved.Keys) { Set-Item "Env:$k" $saved[$k] }
}
$from = Join-Path $repo "out\bench\rt_$Tag"
Copy-Item (Join-Path $from "bench.log") $out -Force -ErrorAction SilentlyContinue
if (-not $Perf) { Get-ChildItem $from -Filter *.png | Copy-Item -Destination $out -Force }
Get-ChildItem $from -Filter *.xtr -ErrorAction SilentlyContinue | Move-Item -Destination $out -Force
Get-Content (Join-Path $out "run.txt") -Tail 3
. (Join-Path $PSScriptRoot "scene_aa.ps1")
if ($aa = Test-SceneAa (Join-Path $out "bench.log") -Match) { $aa | ForEach-Object { Write-Host "FAIL $_" }; $code = 1 }
exit $code
