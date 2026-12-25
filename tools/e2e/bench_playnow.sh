#!/bin/bash
# bench_playnow.ps1's fast path for Linux: boots a build, drives the menus with the scripted pad
# (NHL_DEV_PAD) into a CPU-against-CPU Play Now match, lets it play and prints the frame rates. Every
# step waits for the game's state; the seed makes every run the same match. The .ps1 explains the route.
#
# Usage: tools/e2e/bench_playnow.sh --game <game data> [options]
#   --exe <path>       default out/build/linux-amd64-release/nhllegacy
#   --profile <dir>    user data to start from (default out/bench/profile-template); the match needs one
#                      that has been through the first-run menus
#   --menu             only to the main menu, from an empty profile: walks the first-run menus
#   --seconds <n>      of play to measure (20)      --seed <n>       of the match (1)
#   --fps-cap <n>      -1 = none (default)          --tag <name>     folder under out/bench
#   --pad <file>       dev pad commands during the measured play
#   --cache <dir>      pipeline cache (default out/bench/cache-warm)
#   --audio            the sound into audio.raw (SDL's disk driver) and its level checked; else muted
#   --slow <n>         all time limits times n, for software rendering
#   --env <k=v>        a variable for the game, as often as needed
# Without DISPLAY and WAYLAND_DISPLAY it runs under Xvfb.
set -euo pipefail
repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
exe=$repo/out/build/linux-amd64-release/nhllegacy profile= game= menu= seconds=20 seed=1 cap=-1 tag=$(date +%Y%m%d-%H%M%S)
padfile= cache=$repo/out/bench/cache-warm audio= slow=1 vars=()
while [[ $# -gt 0 ]]; do
    case $1 in
        --game) game=$2; shift 2 ;;       --exe) exe=$(realpath "$2"); shift 2 ;;
        --profile) profile=$2; shift 2 ;; --menu) menu=1; shift ;;
        --seconds) seconds=$2; shift 2 ;; --seed) seed=$2; shift 2 ;;
        --fps-cap) cap=$2; shift 2 ;;     --tag) tag=$2; shift 2 ;;
        --pad) padfile=$2; shift 2 ;;     --cache) cache=$2; shift 2 ;;
        --audio) audio=1; shift ;;        --slow) slow=$2; shift 2 ;;
        --env) vars+=("$2"); shift 2 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
die() { echo "[bench] $*" >&2; exit 2; }
[[ -f $game/default.xex ]] || die "--game: no default.xex in '$game'"
[[ -x $exe ]] || die "build not found: $exe"
[[ $tag =~ ^[A-Za-z0-9._-]+$ && $tag != .* ]] || die "--tag: letters, digits, dot, dash and underscore only"
[[ -z $padfile || -f $padfile ]] || die "no such file: $padfile"
if [[ -z $menu ]]; then
    profile=${profile:-$repo/out/bench/profile-template}
    [[ -d $profile ]] || die "the match needs a profile ($profile)"
fi

run=$repo/out/bench/$tag
rm -rf "${run:?}"
mkdir -p "$run" "$cache"
if [[ -n $profile ]]; then cp -r "$profile" "$run/user"; else mkdir "$run/user"; fi
# English remembered (shared/app/language.cpp): no language picker, which waits for a press.
[[ -f $run/user/language.txt ]] || echo 0 > "$run/user/language.txt"
pad=$run/pad.txt log=$run/bench.log pid= xvfb=
: > "$log"

finish() {
    if [[ -n $pid ]]; then kill -KILL "$pid" 2>/dev/null || true; fi
    if [[ -n $xvfb ]]; then kill "$xvfb" 2>/dev/null || true; fi
    pid= xvfb=
}
trap finish EXIT
if [[ -z ${DISPLAY:-}${WAYLAND_DISPLAY:-} ]]; then
    exec 9<> <(:)
    Xvfb -displayfd 9 -screen 0 1920x1080x24 -nolisten tcp 2> "$run/xvfb.log" & xvfb=$!
    read -r -t 20 -u 9 n || die "Xvfb did not start, see $run/xvfb.log"
    export DISPLAY=:$n
fi

export NHL_VK_BACKEND=1 NHL_FPS_CAP=$cap NHL_DEV_PAD=$pad
if [[ -n $audio ]]; then
    export NHL_MUTE=0 SDL_AUDIO_DRIVER=disk SDL_AUDIO_DISK_OUTPUT_FILE=$run/audio.raw
else
    # Not the computer's sound output, so that a run neither plays there nor depends on it.
    export NHL_MUTE=1 SDL_AUDIO_DRIVER=disk SDL_AUDIO_DISK_OUTPUT_FILE=/dev/null
fi
if [[ -z $menu ]]; then
    export NHL_PROBE=1 NHL_DET_TICKCLOCK=1 NHL_DET_RNGSEED=$seed NHL_DEV_BENCHSEED=$seed NHL_DET_CAMGATE=1
fi
for kv in "${vars[@]}"; do export "${kv?}"; done
cd "$run"
"$exe" --game_data_root "$game" --user_data_root "$run/user" --cache_root "$cache" --log_file "$log" > "$run/out.txt" 2>&1 &
pid=$!
echo "[bench] running $tag (pid $pid)"

# The game renames the file away before it reads it, so appending to it is safe.
pads() { printf '%s\n' "$@" >> "$pad"; }
alive() { kill -0 "$pid" 2>/dev/null; }
seen() { grep -qF -- "$1" "$log"; }
draws() { grep -o 'draws/frame=[0-9]*' "$log" | tail -1 | cut -d= -f2 || true; }
drawn() { local n; n=$(draws); (( ${n:-0} >= $1 )); }
# The probe's digest row of a tick ends in ",<live>". The last line can be half written.
live() { local f=("$run"/probe_digest_*.csv); [[ -f ${f[0]} && $(tail -2 "${f[0]}" | head -1 | tr -d '\r') == *,1 ]]; }
failed() {
    if alive; then pads "shot 99_stuck"; sleep 3; else wait "$pid" && true; echo "[bench] the game ended with $?"; fi
    echo "[bench] FAILED: $1 (see 99_stuck.png, bench.log and out.txt in $run)"
    exit 1
}
# until_ <what> <seconds> <button or ""> <every s> <condition...>: presses the button until it holds.
until_() {
    local what=$1 end=$((SECONDS + $2 * slow)) button=$3 every=$4 next=0
    shift 4
    until "$@"; do
        alive && (( SECONDS <= end )) || failed "no $what"
        if [[ -n $button ]] && (( SECONDS >= next )); then pads "$button"; next=$((SECONDS + every)); fi
        sleep .5
    done
    printf '[bench] %4d s  %s\n' "$SECONDS" "$what"
}

# The title shows early but takes START only once the game has loaded.
until_ "title" 120 "" 0 drawn 55
if [[ -n $menu ]]; then
    # Gamer type, gameplay style, controller settings, favorite team, tutorial. The marks say when
    # the pad is through; the pictures say where it got to.
    # The number of draws does not tell the title from these menus: START until the game has surely loaded.
    for ((i = 0; i < 20; i++)); do pads "wait 4000" "START"; done
    pads "wait 8000" "shot first_1"
    for i in 2 3 4 5 6; do pads "wait $((8000 * slow))" "A" "wait 2000" "shot first_$i"; done
    pads "wait 8000" "shot main_menu" "mark menu"
    until_ "the first-run menus" $((80 + 8 + 5 * 12 + 60)) "" 0 seen "mark menu"
    drawn 85 || echo "[bench] only $(draws) draws a frame: check main_menu.png, the main menu has 85 and more"
else
    until_ "main menu" 120 START 3 drawn 85
    until_ "team selection" 80 A 2 seen "team-for-side native first called"
    # The teams appear before their files are loaded; then the pad goes to the middle.
    pads "wait $((8000 * slow))" LEFT "wait 900" LEFT "wait 900" RIGHT "wait 1200" "shot teams" A "wait 1800" "shot confirm" "mark check-sides"
    until_ "side selection" 30 "" 0 seen "mark check-sides"
    ! seen "team-for-side setter first called" || failed "the prompt that no side was chosen (teams.png, confirm.png)"
    pads UP "wait 500" A
    until_ "neutral controller" 15 "" 0 seen "team-for-side setter first called"
    until_ "match loading" 120 A 2 seen "tick clock re-based"
    until_ "past the lineups" 120 START 2 seen "runs from the first A tick"
    # On fixed ticks, so that every run is the same; the opening faceoff of seed 1 comes at tick 332.
    pads "tick 90 A" "tick 135 A" "tick 180 A"
    until_ "live play" 150 "" 0 live
    ticks0=$(awk '{ print $14 + $15 }' "/proc/$pid/stat")
    pads "shot 04_gameplay" "mark ingame"
    if [[ -n $padfile ]]; then { tr -d '\r' < "$padfile"; echo; } | grep -v '^[[:space:]]*$' >> "$pad"; else pads "wait $((seconds * 1000))"; fi
    pads "shot 05_end" "mark done"
    t0=$SECONDS
    until_ "end of the measured play" $((seconds + 60)) "" 0 seen "[dev-pad] mark done"
    awk -v a="$ticks0" -v hz="$(getconf CLK_TCK)" -v s=$((SECONDS - t0)) '{ c = ($14 + $15 - a) / hz; printf "game CPU: %.1f s over %d s = %.2f cores\n", c, s, s ? c / s : 0 }' "/proc/$pid/stat"
fi
sleep 1     # the last picture
kill -TERM "$pid"
for ((i = 0; i < 40; i++)); do alive || break; sleep .25; done
finish
code=0
echo "[bench] log: $log"
if [[ -z $menu ]]; then
    python3 "$repo/tools/analysis/bench_fps.py" "$log" --after-mark ingame || code=1
    python3 "$repo/tools/analysis/probe_ticks.py" "$log" || code=1
    digest=("$run"/probe_digest_*.csv)
    if [[ -f ${digest[0]} ]]; then python3 "$repo/tools/analysis/bench_pair.py" "${digest[0]}" --ticks $((seconds * 30)) || code=1; fi
fi
if [[ -n $audio ]]; then python3 "$repo/tools/e2e/audio_level.py" "$run/audio.raw" --wav "$run/audio.wav" || code=1; fi
echo "[bench] whole run $SECONDS s"
exit $code
