# CPU time per thread of a running process, sampled once a second from outside.
# For programs that do not write our [THR] line (comparison with other ports).
#   threadcpu.ps1 -Name nhllegacy -Secs 120 [-Out file.csv]
param([string]$Name = "nhllegacy", [int]$Secs = 120, [string]$Out = "")
$p = Get-Process -Name $Name -ErrorAction Stop | Sort-Object WorkingSet64 -Descending | Select-Object -First 1
"process $($p.ProcessName) pid $($p.Id), $Secs s"
function Snap { $h = @{}; (Get-Process -Id $p.Id).Threads | ForEach-Object { try { $h[$_.Id] = $_.TotalProcessorTime.TotalMilliseconds } catch {} }; $h }
$prev = Snap; $t0 = Get-Date; $tp = $t0; $rows = @(); $sum = @{}
for ($i = 0; $i -lt $Secs; $i++) {
    Start-Sleep -Milliseconds 1000
    if ((Get-Process -Id $p.Id -ErrorAction SilentlyContinue) -eq $null) { "process ended"; break }
    $now = Snap; $tn = Get-Date; $dt = ($tn - $tp).TotalMilliseconds; $tp = $tn
    $tot = 0.0
    foreach ($k in $now.Keys) { if ($prev.ContainsKey($k)) { $d = 100.0 * ($now[$k] - $prev[$k]) / $dt; $tot += $d; $sum[$k] = [double]$sum[$k] + $d } }
    $rows += [pscustomobject]@{ t = [int]($tn - $t0).TotalSeconds; total = [math]::Round($tot); threads = $now.Count }
    $prev = $now
}
$n = [math]::Max(1, $rows.Count)
$s = $rows.total | Sort-Object
"cpu % total: median $($s[[int]($s.Count/2)]), p95 $($s[[int]($s.Count*0.95)]), max $($s[-1]); threads $($rows[-1].threads)"
"busiest threads (average % of one core):"
$sum.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 12 | ForEach-Object { "  tid {0,6}  {1,5:N0}" -f $_.Key, ($_.Value / $n) }
$busy = ($sum.Values | Where-Object { $_ / $n -ge 5 }).Count
"threads at 5 % or more: $busy"
if ($Out) { $rows | Export-Csv -NoTypeInformation $Out; "per second: $Out" }
