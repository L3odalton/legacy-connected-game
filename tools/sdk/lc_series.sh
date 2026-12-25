#!/bin/bash
# Our own SDK changes: rexglue-lc-NN-<topic>.patch, one per topic, applied last and in this order.
#
#   lc_series.sh check          applies every patch setup_sdk.ps1 lists to the pin and compares the
#                               result with the SDK's working tree. Must say IDENTICAL.
#   lc_series.sh save <NN>      puts what the working tree has on top of the patches into topic NN
#                               (and moves the later topics over it), then checks.
#   lc_series.sh open <dir>     a clone of the SDK with the series as commits: refs/lc/base is the pin
#                               plus the patches before ours, branch lc-series has a commit per topic.
#   lc_series.sh base <dir>     refs/lc/newbase in that clone: the same base from today's
#                               setup_sdk.ps1 and patches (after a new pin).
#   lc_series.sh export <dir> [<base>]   writes the patch files from <base>..lc-series
#                               (default refs/lc/base). A new topic also needs its line in setup_sdk.ps1.
#
# SDK=<dir> takes another SDK checkout than third_party/rexglue-sdk. Its index and files are never
# written. How to take a new upstream version: documentation/build-and-sdk.md, "Our own patches".
# Header of a patch: the commit message, whose last line names the file, then "---".
set -euo pipefail
R=$(cd "$(dirname "$0")/../.." && pwd); P=$R/tools/sdk; SDK=${SDK:-$R/third_party/rexglue-sdk}
SETUP=$R/tools/build/setup_sdk.ps1
PIN=$(grep -oP '\$Pin = "\K[0-9a-f]{40}' "$SETUP")
FIRST=$(grep -oP '^\$patch = .*\\\Krexglue-[a-z0-9-]*\.patch' "$SETUP")
LIST=$(echo "$FIRST"; sed -n '/^\$patches = /,/))\r*$/p' "$SETUP" | grep -o 'rexglue-[a-z0-9-]*\.patch')
OURS=$(grep '^rexglue-lc-' <<<"$LIST"); BEFORE=$(grep -v '^rexglue-lc-' <<<"$LIST")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
die() { echo "$*" >&2; exit 1; }
# git in repository $D, with an index of its own.
D=$SDK
g() { GIT_INDEX_FILE=$(cygpath -m "$T/index" 2>/dev/null || echo "$T/index") git -C "$D" "$@"; }
apply() { g apply --cached --ignore-whitespace --whitespace=nowarn "$P/$1" || die "$1 does not apply"; }
commit() { GIT_AUTHOR_NAME=series GIT_AUTHOR_EMAIL=series@localhost GIT_COMMITTER_NAME=series \
  GIT_COMMITTER_EMAIL=series@localhost g commit-tree "$@"; }
base_commit() {
  g read-tree "$PIN"
  for p in $BEFORE; do apply "$p"; done
  commit "$(g write-tree)" -p "$PIN" -m "pin and the patches before ours"
}
# The series as commits on top of commit $1; prints them, oldest first.
series_commits() {
  local parent=$1; g read-tree "$parent"
  for p in $OURS; do
    apply "$p"
    sed '/^---$/,$d' "$P/$p" > "$T/message"
    [ "$(tail -n 1 "$T/message")" = "Patch: $p" ] || die "$p: the header does not end with 'Patch: $p'"
    parent=$(commit "$(g write-tree)" -p "$parent" -F - < "$T/message"); echo "$parent"
  done
}
write_patch() { # <commit>
  local name; name=$(g log -1 --format=%B "$1" | grep -oP '^Patch: \Krexglue-lc-[a-z0-9-]*\.patch$') ||
    die "commit $1 has no 'Patch: <file>' line"
  { g log -1 --format=%B "$1" | sed -e :a -e '/^\n*$/{$d;N;ba' -e '}'; echo ---
    g diff --no-ext-diff --no-renames --ignore-submodules --stat=110 "$1^" "$1"; echo
    g diff --no-ext-diff --no-renames --ignore-submodules --binary --abbrev=12 "$1^" "$1"
  } > "$T/patch"
  cmp -s "$T/patch" "$P/$name" || { cp "$T/patch" "$P/$name"; echo "wrote $name"; }
}
# The tree of the SDK's working files, given the tree the patches make.
working_tree() {
  g read-tree "$1"; g update-index -q --refresh > /dev/null 2>&1 || true
  # Shaders are copied by step 2b of setup_sdk.ps1, not patched.
  { g diff-files --name-only --ignore-submodules
    g ls-files -o --exclude-standard -- include src cmake resources thirdparty | while read -r f; do
      [ -e "$P/shaders-1_5x/generated/$(basename "$f")" ] || { echo "new file $f" >&2; echo "$f"; }
    done; } | sort -u > "$T/changed"
  while read -r f; do
    if [ -e "$D/$f" ]; then
      g update-index --add --cacheinfo "100644,$(g hash-object -w --no-filters -- "$f"),$f"
    else g update-index --force-remove -- "$f"; fi
  done < "$T/changed"
  g write-tree
}
check() {
  local base last want; base=$(base_commit); last=$(series_commits "$base" | tail -n 1); want=$(working_tree "$last")
  echo "working tree $want, all patches $(g rev-parse "$last^{tree}")"
  g diff --quiet "$last" "$want" || { g diff --stat "$last" "$want"; die "DIFFERENT"; }
  echo IDENTICAL
}

case ${1:-} in
check) check ;;
save)
  topic=${2:?topic number, for example 05}; base=$(base_commit)
  series_commits "$base" > "$T/commits"; mapfile -t commits < "$T/commits"
  last=${commits[-1]}; want=$(working_tree "$last")
  [ "$want" != "$(g rev-parse "$last^{tree}")" ] || { echo "nothing to save"; exit; }
  extra=$(commit "$want" -p "$last" -m extra)
  parent=$base; found=; new=()
  for c in "${commits[@]}"; do
    tree=$(g merge-tree --write-tree --merge-base="$c^" "$parent" "$c") || die "$(g log -1 --format=%s "$c"): does not go over the change. Use a later topic, or open/export."
    if g log -1 --format=%B "$c" | grep -q "^Patch: rexglue-lc-$topic-"; then
      found=1
      tree=$(g merge-tree --write-tree --merge-base="$last" "$(commit "$tree" -p "$parent" -m x)" "$extra") ||
        die "The change needs a later topic than $topic. Use that one, or open/export."
    fi
    parent=$(g log -1 --format=%B "$c" | commit "$tree" -p "$parent" -F -); new+=("$parent")
  done
  [ -n "$found" ] || die "no topic $topic"
  g diff --quiet "$parent" "$want" || die "The series would not give the working tree. Nothing written; use open/export."
  for c in "${new[@]}"; do write_patch "$c"; done
  check ;;
open|base)
  dir=${2:?directory}
  if [ "$1" = open ]; then
    [ ! -e "$dir" ] || die "$dir exists"
    git clone -q --no-checkout "$SDK" "$dir"
    # The files have mixed line endings; git must take them as they are.
    git -C "$dir" config core.autocrlf false; echo '* -text' > "$dir/.git/info/attributes"
  fi
  D=$dir; g cat-file -e "$PIN^{commit}" 2>/dev/null || g fetch -q "$SDK" "$PIN"
  c=$(base_commit)
  if [ "$1" = open ]; then
    g update-ref refs/lc/base "$c"
    g update-ref refs/heads/lc-series "$(series_commits "$c" | tail -n 1)"
    git -C "$dir" checkout -q lc-series
    git -C "$dir" log --oneline refs/lc/base..lc-series
  else g update-ref refs/lc/newbase "$c"; echo "refs/lc/newbase $c"; fi ;;
export)
  D=${2:?directory}
  for c in $(g rev-list --reverse "${3:-refs/lc/base}..lc-series"); do write_patch "$c"; done ;;
*) sed -n '2,20p' "$0"; exit 1 ;;
esac
