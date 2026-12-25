# CPU time of the GPU command thread per frame, from GPU traces, without the game.
#   cpu.ps1 [-Exe <a>,<b>] [-Traces open_play,replay] [-Runs 3] [-Passes 200] [-Cpu 10] [-Env "k=v,k=v"]
# Replays each trace (traces.ps1 -Capture records them) -Passes times in one process and takes that
# thread's own CPU time, so waiting for the GPU does not count. With several builds the runs are
# interleaved: a CPU that gets warm or busy then hits all of them alike. Shown is the smallest run
# 10th percentile (medians swing with what else the PC does) of every build and trace, and the hash of the last picture, which must not change.
param(
    [string[]]$Exe = @("out\build\win-amd64-vk-opt\nhllegacy.exe"),
    [string[]]$Traces = @("open_play", "opening_faceoff", "goal_banner", "replay"),
    [int]$Runs = 3,
    [int]$Passes = 200,
    [int]$Cpu = 10,             # logical CPU for the thread, -1 for any
    [string]$Scale = "1",
    [string]$Env = "",
    [string]$ExtraArgs = "",    # game flags, e.g. "--vulkan_device=1" for another GPU
    [string]$GameRoot = "C:\Code\XBOXrecomp\work\install\NHL Legacy\xbox\game",
    [switch]$Keep               # keeps the logs and pictures in out\rendertest\cpu
)
$ErrorActionPreference = "Stop"
$Exe = @($Exe -split ","); $Traces = @($Traces -split ",")   # pwsh -File hands a list over as one string
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo "out\rendertest\cpu"
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Force "$out\work\user", "$out\work\cache" | Out-Null
$saved = @{}
Get-ChildItem Env: | Where-Object { $_.Name -match "^(NHL|REX)_" } | ForEach-Object { $saved[$_.Name] = $_.Value; Remove-Item "Env:$($_.Name)" }
$vars = @("NHL_VK_BACKEND=1", "NHL_VK_WINDOW=1280x720", "NHL_VK_FULLSCREEN=0", "NHL_VK_SS=$Scale", "NHL_HEADLESS=1",
          "NHL_MUTE=1", "NHL_NO_DISPLAY_AWAKE=1", "NHL_FOUR_OFFICIALS=0", "NHL_REPLAY_BENCH=$Passes")
if ($Cpu -ge 0) { $vars += "NHL_REPLAY_BENCH_CPU=$Cpu" }
if ($Env) { $vars += $Env -split "," }
$rows = @()
try {
    foreach ($kv in $vars) { $k, $v = $kv -split "=", 2; Set-Item "Env:$k" $v }
    foreach ($run in 1..$Runs) { foreach ($t in $Traces) { foreach ($i in 0..($Exe.Count - 1)) {
        $e = if ([IO.Path]::IsPathRooted($Exe[$i])) { $Exe[$i] } else { Join-Path $repo $Exe[$i] }
        $log = "$out\${t}_${i}_$run.log"; $png = "$out\${t}_${i}_$run.png"
        $env:NHL_REPLAY_XTR = Join-Path $repo "out\rendertest\traces\$t.xtr"
        $env:NHL_REPLAY_OUT = $png
        $p = Start-Process $e -WorkingDirectory "$out\work" -PassThru -ArgumentList (@("--game_data_root", "`"$GameRoot`"",
            "--user_data_root", "`"$out\work\user`"", "--cache_root", "`"$out\work\cache`"", "--log_file", "`"$log`"") + @($ExtraArgs -split " " | Where-Object { $_ }))
        $null = $p.Handle
        if (-not $p.WaitForExit(300000)) { $p.Kill(); $p.WaitForExit() }
        $m = Select-String -Path $log -Pattern "\[nhl-bench\].*draws/frame=(\d+).*CPU ms/frame: min=([\d.]+) p10=([\d.]+) median=([\d.]+).*process CPU ms/frame=([\d.]+) \| wall ms/frame median=([\d.]+)" | Select-Object -Last 1
        if (-not $m) { Write-Host "FAIL $t build $i run $run (see $log)"; $Keep = $true; continue }
        $g = $m.Matches[0].Groups
        $rows += [pscustomobject]@{ trace = $t; build = $i; draws = [int]$g[1].Value; min = [double]$g[2].Value; p10 = [double]$g[3].Value; median = [double]$g[4].Value
            process = [double]$g[5].Value; wall = [double]$g[6].Value
            hash = if (Test-Path $png) { (Get-FileHash $png -Algorithm SHA256).Hash.Substring(0, 16) } else { "-" } }
    } } }
} finally {
    Get-ChildItem Env: | Where-Object { $_.Name -match "^(NHL|REX)_" } | ForEach-Object { Remove-Item "Env:$($_.Name)" }
    foreach ($k in $saved.Keys) { Set-Item "Env:$k" $saved[$k] }
}
$rows | Group-Object trace, build | ForEach-Object {
    $r = $_.Group; $md = @($r.p10 | Sort-Object)
    "{0,-16} build {1}  draws {2,5}  CPU ms/frame {3:N3} (runs {4})  median {5:N3}  process {6:N2}  wall {7:N2}  picture {8}" -f $r[0].trace, $r[0].build, $r[0].draws,
        $md[0], (($md | ForEach-Object { "{0:N3}" -f $_ }) -join " "), ($r.median | Measure-Object -Minimum).Minimum, ($r.process | Measure-Object -Minimum).Minimum,
        ($r.wall | Measure-Object -Minimum).Minimum, (($r.hash | Sort-Object -Unique) -join " ")
}
if (-not $Keep) { Remove-Item -Recurse -Force $out }
