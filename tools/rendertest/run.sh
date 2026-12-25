#!/bin/bash
# run.ps1 for Linux: one unattended run of a scripted match for renderer work.
#   run.sh --tag <name> --game <game data> [--scale 1|1.5|2] [--window 1280x720] [--seconds 60] [--perf]
#          [--exe <path>] [--pad <file>] [--profile <dir>] [--slow <n>] [--env k=v]...
# Pictures at fixed ticks (ref_pad.txt) go to out/rendertest/<tag>; compare.py set compares two such
# folders, also with one made on Windows. --perf plays without a frame cap instead and writes
# frames.csv for frames.py. The anti-aliasing check of the .ps1 (scene_aa.ps1) is not here.
set -euo pipefail
repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
tag= scale=1 window=1280x720 seconds=60 perf= pad=$repo/tools/rendertest/ref_pad.txt pass=()
while [[ $# -gt 0 ]]; do
    case $1 in
        --tag) tag=$2; shift 2 ;;         --scale) scale=$2; shift 2 ;;
        --window) window=$2; shift 2 ;;   --seconds) seconds=$2; shift 2 ;;
        --perf) perf=1; shift ;;          --pad) pad=$(realpath "$2"); shift 2 ;;
        --game|--exe|--profile|--slow|--env|--cache) pass+=("$1" "$2"); shift 2 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
[[ $tag =~ ^[A-Za-z0-9._-]+$ && $tag != .* ]] || { echo "--tag <name> is missing or not a plain name" >&2; exit 2; }
out=$repo/out/rendertest/$tag from=$repo/out/bench/rt_$tag
mkdir -p "$out"
args=(--tag "rt_$tag" --seconds "$seconds" --seed 1 --env "NHL_VK_WINDOW=$window" --env NHL_VK_FULLSCREEN=0
      --env "NHL_VK_SS=$scale" --env NHL_DET_STORYPIN=120 --env NHL_TEST_EVENTS=300:goal:home)
ffmpeg=$(command -v ffmpeg || true)
[[ -z $ffmpeg ]] || args+=(--env "NHL_VP6_FFMPEG=$ffmpeg")
if [[ -n $perf ]]; then
    args+=(--fps-cap -1 --env "NHL_FRAME_CSV=$out/frames.csv" --env NHL_VK_NO_VSYNC=1)
else
    args+=(--fps-cap 60 --pad "$pad")
fi
code=0
"$repo/tools/e2e/bench_playnow.sh" "${args[@]}" "${pass[@]}" > "$out/run.txt" 2>&1 || code=$?
shopt -s nullglob
[[ ! -f $from/bench.log ]] || cp "$from/bench.log" "$out/"
[[ -n $perf ]] || for f in "$from"/*.png; do cp "$f" "$out/"; done
for f in "$from"/*.xtr; do mv "$f" "$out/"; done
tail -3 "$out/run.txt"
exit $code
