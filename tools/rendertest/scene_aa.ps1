# Is the anti-aliasing that is set the one that ran? Dot-source it; one line per finding, none if all is well.
# The renderer logs "[scene-aa] active: <what ran> (set: <what is set>), scene at ..." at the game's
# filter pass, once and again when it changes. A build that no longer recognises the scene keeps
# drawing a good picture with the game's own filter, so only the log tells.
function Test-SceneAa([string]$Log, [switch]$Match) {
    $lines = @(Select-String -Path $Log -Pattern "\[scene-aa\] active: (.+?) \(set: (\w+)\)")
    if ($Match -and -not $lines) { return "scene anti-aliasing: the pass never ran" }
    $lines | Where-Object { $a = $_.Matches[0].Groups; $a[1].Value -ne $a[2].Value -and $a[2].Value -ne "original" } |
        ForEach-Object { "scene anti-aliasing: " + ($_.Line -replace "^.*\[scene-aa\] ", "") } | Select-Object -Unique
}
