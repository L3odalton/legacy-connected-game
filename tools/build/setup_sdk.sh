#!/bin/bash
# Fetch, pin and patch the ReXGlue SDK for a Linux build: tools/build/setup_sdk.ps1 for bash.
# The pin and the patch list are read from setup_sdk.ps1, so both systems build the same SDK;
# rexglue-lc-linux.patch (Linux only code) goes on top. Safe to run again: it writes only files
# whose content changes and refuses to overwrite local edits.
#
# Usage: tools/build/setup_sdk.sh [--sdk-dir <dir>] [--seed <SDK checkout>]
#   --sdk-dir  where to put the SDK source (default third_party/rexglue-sdk)
#   --seed     take the git objects from this existing checkout (submodules included)
#              instead of the network
set -euo pipefail

repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
sdk=$repo/third_party/rexglue-sdk
seed=
while [[ $# -gt 0 ]]; do
    case $1 in
        --sdk-dir) sdk=$2; shift 2 ;;
        --seed) seed=$2; shift 2 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
[[ $sdk = /* ]] || sdk=$PWD/$sdk

die() { echo "[sdk] $*" >&2; exit 1; }

# The .ps1 is checked out with CRLF.
ps1=$(tr -d '\r' < "$repo/tools/build/setup_sdk.ps1")
pin=$(sed -nE 's/.*\$Pin = "([0-9a-f]{40})".*/\1/p' <<< "$ps1" | head -1)
[[ -n $pin ]] || die "no pin found in setup_sdk.ps1"
title_patch=$(sed -nE 's/^\$patch = .*tools\\sdk\\([^"]+\.patch).*/\1/p' <<< "$ps1")
mapfile -t patches < <(sed -n '/^\$patches = @(/,/\.patch"))[[:space:]]*$/p' <<< "$ps1" |
                       grep -v '^[[:space:]]*#' | sed -nE 's/.*tools\\sdk\\([^"]+\.patch).*/\1/p')
[[ -n $title_patch && ${#patches[@]} -gt 0 ]] || die "no patch list found in setup_sdk.ps1"
patches=("$title_patch" "${patches[@]}")
[[ -f $repo/tools/sdk/rexglue-lc-linux.patch ]] && patches+=(rexglue-lc-linux.patch)

# fetch <checkout> <seed checkout> <commit> <remote>: one commit, without its history.
fetch() {
    git -C "$1" cat-file -e "$3^{commit}" 2>/dev/null && return
    if [[ -n $2 ]]; then
        git -C "$1" fetch -q --depth 1 --upload-pack="git -c uploadpack.allowAnySHA1InWant=true upload-pack" \
            "file://$(realpath "$2")" "$3"
    else
        git -C "$1" fetch -q --depth 1 "$4" "$3"
    fi
}

# 1. Pin. Line endings follow the SDK's own .gitattributes (LF); a user's autocrlf must not
#    turn the tree into something the patches do not match.
upstream=https://github.com/rexglue/rexglue-sdk
if [[ ! -e $sdk/.git ]]; then
    echo "[sdk] creating $sdk"
    git init -q "$sdk"
    git -C "$sdk" remote add origin "$upstream"
    git -C "$sdk" config core.autocrlf false
fi
fetch "$sdk" "$seed" "$pin" origin
if [[ $(git -C "$sdk" rev-parse -q --verify HEAD || true) != "$pin" ]]; then
    git -C "$sdk" checkout -q --detach "$pin"
fi
echo "[sdk] pin $pin"
# The SDK takes its version from the tags in its history, which this checkout does not have. The pin
# is 31 commits after v0.8.0, which the SDK calls 0.8.1 (generated/rexglue.cmake asks for that).
if ! git -C "$sdk" describe --tags --match 'v[0-9]*' > /dev/null 2>&1; then
    git -C "$sdk" tag v0.8.1 "$pin"
fi

# Submodules, one level: the nested ones (benchmark, googletest, munit) serve only their tests.
git -C "$sdk" config -f .gitmodules --get-regexp '^submodule\..*\.path$' | while read -r key path; do
    name=${key#submodule.}; name=${name%.path}
    want=$(git -C "$sdk" ls-tree "$pin" -- "$path" | awk '$2 == "commit" { print $3 }')
    [[ -n $want ]] || continue
    dir=$sdk/$path
    if [[ ! -e $dir/.git ]]; then
        git init -q "$dir"
        git -C "$dir" remote add origin "$(git -C "$sdk" config -f .gitmodules "submodule.$name.url")"
        git -C "$dir" config core.autocrlf false
    fi
    if [[ $(git -C "$dir" rev-parse -q --verify HEAD || true) != "$want" ]]; then
        fetch "$dir" "${seed:+$seed/$path}" "$want" origin
        git -C "$dir" checkout -q --detach "$want"
        echo "[sdk] $path $want"
    fi
done

# 2. Patches, applied in a scratch index (see setup_sdk.ps1 for why); only files that differ
#    from the patched tree are written, so a rebuild stays incremental. CR is dropped from the
#    patches: the SDK's text files are LF, and a CRLF checkout of a patch would add CR lines.
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
export GIT_INDEX_FILE=$scratch/index
git -C "$sdk" read-tree "$pin"
trees=("$(git -C "$sdk" write-tree)")
for p in "${patches[@]}"; do
    tr -d '\r' < "$repo/tools/sdk/$p" > "$scratch/patch"
    git -C "$sdk" apply --cached --ignore-whitespace --whitespace=nowarn "$scratch/patch" ||
        die "$p does not apply to $pin plus the patches listed before it."
    trees+=("$(git -C "$sdk" write-tree)")
done
# What the last run left there is known too: a patch may have changed since.
last=$sdk/.git/lc-patched-tree
[[ -f $last ]] && trees+=("$(< "$last")")
patched=$(git -C "$sdk" write-tree)
git -C "$sdk" update-index -q --refresh > /dev/null 2>&1 || true
mapfile -t stale < <(git -C "$sdk" diff-files --name-only --ignore-submodules)
if [[ ${#stale[@]} -eq 0 ]]; then
    echo "[sdk] all ${#patches[@]} patches already applied - OK"
else
    # Overwrite only files that hold the pin's or some patch step's content.
    for f in "${stale[@]}"; do
        [[ -e $sdk/$f ]] || continue
        have=$(git -C "$sdk" hash-object -- "$f")
        known=
        for t in "${trees[@]}"; do
            if [[ $(git -C "$sdk" rev-parse -q --verify "$t:$f" || true) == "$have" ]]; then known=1; break; fi
        done
        [[ -n $known ]] || die "$f has changes that are not from the patches. Keep them elsewhere, or discard them with: git -C '$sdk' checkout -- '$f'"
    done
    printf '%s\0' "${stale[@]}" | git -C "$sdk" checkout-index -f -z --stdin
    # A file that only a removed patch created is in no index any more: nothing to do here.
    echo "[sdk] ${#patches[@]} patches applied, ${#stale[@]} files written"
fi
unset GIT_INDEX_FILE
echo "$patched" > "$last"

# 2b. Precompiled shaders, untracked in the SDK tree.
for h in "$repo"/tools/sdk/shaders-1_5x/generated/*.h; do
    dest=$sdk/src/graphics/shaders/vulkan_spirv/$(basename "$h")
    cmp -s "$h" "$dest" || cp "$h" "$dest"
done

# 2c. Patches inside the SDL3 submodule.
for p in sdl3-audio-device-fixes.patch; do
    tr -d '\r' < "$repo/tools/sdk/$p" > "$scratch/patch"
    if git -C "$sdk/thirdparty/sdl3" apply --reverse --check --ignore-whitespace "$scratch/patch" 2> /dev/null; then
        echo "[sdk] SDL3: $p already applied - OK"
    else
        git -C "$sdk/thirdparty/sdl3" apply --ignore-whitespace --whitespace=nowarn "$scratch/patch" || die "$p does not apply to thirdparty/sdl3"
        echo "[sdk] SDL3: applied $p"
    fi
done

# Steps 3 and 4 of setup_sdk.ps1 are not needed: git makes real symlinks here, and plume and
# XenosRecomp belong to the Direct3D 12 experiments, which the Linux build leaves out.
echo "[sdk] ready at $sdk"
