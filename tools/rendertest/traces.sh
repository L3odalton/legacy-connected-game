#!/bin/bash
# The -Replay half of traces.ps1 for the native Linux build: draws every GPU trace again.
# Traces are recorded on Windows; compare.py compares two replays.
#
# Usage: tools/rendertest/traces.sh --tag <name> --game <game folder> [--traces <folder with *.xtr>]
#            [--exe <path>] [--scale 1|1.5|2|3] [--timeout <s, one replay>] [KEY=VALUE ...]
#   tools/rendertest/compare.py set <replay folder a> <replay folder b>
# Without a display it runs under Xvfb. VK_ICD_FILENAMES picks the driver, such as
# /usr/share/vulkan/icd.d/lvp_icd.json for Mesa's software one.
# Writes out/rendertest/replay_<tag>/<trace>.png and .log, replacing an earlier replay of that tag.
set -euo pipefail

repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
tag= traces=$repo/out/rendertest/traces game= scale=1 limit=900
exe=$repo/out/build/linux-amd64-release/nhllegacy
extra=()
while [[ $# -gt 0 ]]; do
    case $1 in
        --tag) tag=$2; shift 2 ;;
        --traces) traces=$2; shift 2 ;;
        --game) game=$2; shift 2 ;;
        --exe) exe=$2; shift 2 ;;
        --scale) scale=$2; shift 2 ;;
        --timeout) limit=$2; shift 2 ;;
        *=*) extra+=("$1"); shift ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
[[ $tag =~ ^[A-Za-z0-9_-]+$ ]] || { echo "--tag needs a name of letters, digits, _ and -" >&2; exit 2; }
[[ -d $game ]] || { echo "--game needs the game folder" >&2; exit 2; }
[[ -x $exe ]] || { echo "build not found: $exe" >&2; exit 2; }
exe=$(realpath "$exe")
game=$(realpath "$game")
shopt -s nullglob
files=("$(realpath "$traces")"/*.xtr)
[[ ${#files[@]} -gt 0 ]] || { echo "no traces in $traces" >&2; exit 2; }

if [[ -z ${DISPLAY:-} ]]; then
    exec {ready}<> <(:)
    Xvfb -displayfd "$ready" -screen 0 1920x1080x24 -nolisten tcp &> /dev/null &
    xvfb=$!
    trap 'kill "$xvfb" 2> /dev/null || true' EXIT
    read -r -t 20 -u "$ready" number || { echo "Xvfb did not start" >&2; exit 1; }
    export DISPLAY=:$number
fi

out=$repo/out/rendertest/replay_$tag
rm -rf "${out:?}"
mkdir -p "$out/work/user" "$out/work/cache"
# Only what is set here reaches the game: a variable left over would change the picture.
for name in $(compgen -e | grep -E '^(NHL|REX)_' || true); do unset "$name"; done
export NHL_VK_BACKEND=1 NHL_VK_WINDOW=1280x720 NHL_VK_FULLSCREEN=0 NHL_VK_SS=$scale NHL_MUTE=1 NHL_FOUR_OFFICIALS=0
if [[ $scale = 3 ]]; then export NHL_VK_SS_ALLOW_UNSAFE=1; fi
for pair in "${extra[@]}"; do export "${pair?}"; done

failed=0
for file in "${files[@]}"; do
    name=$(basename "$file" .xtr)
    code=0
    (cd "$out/work" && NHL_REPLAY_XTR=$file NHL_REPLAY_OUT=$out/$name.png \
        timeout -k 5 "$limit" "$exe" --game_data_root "$game" --user_data_root "$out/work/user" \
        --cache_root "$out/work/cache" --log_file "$out/$name.log" &> "$out/$name.out") || code=$?
    why=
    if [[ $code = 124 || $code = 137 ]]; then why="no end after $limit s"
    elif [[ $code != 0 ]]; then why="exit code $code"
    elif [[ ! -f $out/$name.png ]]; then why="no picture"; fi
    if [[ -n $why ]]; then
        failed=$((failed + 1))
        rm -f "${out:?}/${name:?}.png"
        echo "FAIL $name: $why (see $out/$name.log)"
    else
        echo "ok   $name  $(sha256sum "$out/$name.png" | cut -c1-16)"
    fi
done
echo "RESULT: $([[ $failed = 0 ]] && echo PASS || echo FAIL) ($failed of ${#files[@]} failed, $out)"
[[ $failed = 0 ]]
