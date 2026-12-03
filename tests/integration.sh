#!/usr/bin/env bash
# Run against a built executable, using local Git repositories for all network operations.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd -P)
host=$(uname -s)
windows=false
case "$host" in MINGW*|MSYS*) windows=true ;; esac

native_path() {
    if $windows; then cygpath -am -- "$1"; else printf '%s\n' "$1"; fi
}

glc=${1:-${GLC_TEST_EXECUTABLE:-}}
if [[ -z $glc ]]; then
    shopt -s nullglob
    case "$host" in
        MINGW*|MSYS*) builds=("$root"/build/*-windows-*/glc.exe) ;;
        Linux)        builds=("$root"/build/*-linux-*/glc) ;;
        Darwin)       builds=("$root"/build/*-apple-*/glc) ;;
        *)            builds=("$root"/build/*/glc) ;;
    esac
    if [[ ${#builds[@]} != 1 ]]; then
        printf 'Found %d builds for %s. Build GLC and pass its executable path to this script.\n' "${#builds[@]}" "$host" >&2
        exit 2
    fi
    glc=${builds[0]}
fi
if $windows; then glc=$(cygpath -u -- "$glc"); fi
glc=$(cd "$(dirname "$glc")" && pwd -P)/$(basename "$glc")
[[ -x $glc ]] || { echo "Build GLC first. Executable missing at $glc" >&2; exit 1; }

parent=$(cd "${TMPDIR:-/tmp}" && pwd -P)
scratch=$(mktemp -d "$parent/glc-tests.XXXXXXXX")
# Only the unique directory created by this run belongs to the test suite.
[[ $(dirname "$scratch") == "$parent" && $(basename "$scratch") == glc-tests.* ]] || exit 1
trap 'rm -rf -- "$scratch"' EXIT
mkdir "$scratch/clones"
export TMPDIR="$(native_path "$scratch/clones")" TEMP="$(native_path "$scratch/clones")" TMP="$(native_path "$scratch/clones")"
export GIT_CONFIG_GLOBAL="$(native_path "$scratch/gitconfig")" GIT_CONFIG_NOSYSTEM=1 GIT_TERMINAL_PROMPT=0
export LC_MESSAGES=C LANGUAGE=C COLUMNS=80
git config --global user.name 'GLC Test'
git config --global user.email glc@example.org
git config --global core.autocrlf false
git config --global commit.gpgSign false
git config --global init.defaultBranch main

out="$scratch/stdout"
err="$scratch/stderr"
expected="$scratch/expected"
passed=0

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
pass() { passed=$((passed + 1)); printf 'ok - %s\n' "$*"; }

capture() {
    local want=$1 status=0
    shift
    "$@" >"$out.raw" 2>"$err.raw" || status=$?
    LC_ALL=C sed $'s/\r$//' "$out.raw" >"$out"
    LC_ALL=C sed $'s/\r$//' "$err.raw" >"$err"
    if [[ $status != "$want" ]]; then
        cat "$out" "$err" >&2
        fail "expected exit $want, got $status from $*"
    fi
}

run() { local want=$1; shift; capture "$want" "$glc" "$@"; }
quiet() { run 0 "$@"; [[ ! -s $err ]] || { cat "$err" >&2; fail 'unexpected stderr'; }; }
contains() { LC_ALL=C grep -aFq -- "$2" "$1" || { cat "$1" >&2; fail "missing $2"; }; }
summary() { printf 'Total tracked files: %s\nTotal lines: %s\n' "$1" "$2"; }
expect_count() { summary "$1" "$2" >"$expected"; diff -u "$expected" "$out"; }
row() { printf '%-16s %8s %8s %10s %8s\n' "$@"; }

file_url() {
    local path
    path=$(native_path "$1")
    path=${path//%/%25}
    path=${path// /%20}
    path=${path//#/%23}
    path=${path//\?/%3F}
    if $windows; then printf 'file:///%s\n' "$path"; else printf 'file://%s\n' "$path"; fi
}

repo() { git init -q "$1"; cd "$1"; }
commit() { git add -A && git commit -qm "$1"; }
clean_clones() {
    local children
    shopt -s nullglob dotglob
    children=("$scratch/clones"/*)
    [[ ${#children[@]} == 0 ]] || fail "temporary checkout left in $scratch/clones"
}

repo "$scratch/work tree"
quiet -t
expect_count 0 0
: >.profile
printf 'staged\n' >a.TXT
printf '\r\n\n' >b.txt
printf '\377\r' >c.bin
for ((i = 0; i < 1005; i++)); do printf '\n'; done >d.MD
git add -A
# The CR and LF land in different 64 KiB read blocks.
printf '%65535s\r\n\rlast' '' >a.TXT
printf 'untracked\n' >extra.txt
quiet --types
{
    summary 5 1011
    printf '\n'
    row Extension Files 'File %' Lines 'Line %'
    row .txt 2 '40.0%' 5 '0.5%'
    row '(no extension)' 1 '20.0%' 0 '0.0%'
    row .bin 1 '20.0%' 1 '0.1%'
    row .md 1 '20.0%' 1,005 '99.4%'
} >"$expected"
diff -u "$expected" "$out"
quiet -t -- .
diff -u "$expected" "$out"
pass 'working-tree edits, mixed newlines, invalid content, extension order and percentages'

repo "$scratch/skips"
touch .empty "can't-read.dat" gone.TXT
git add -A
rm -- "can't-read.dat" gone.TXT
mkdir "can't-read.dat"
run 0 -t
contains "$out" 'Total tracked files: 3'
contains "$out" 'Total lines: 0'
contains "$out" 'Tracked files skipped: 2'
contains "$out" '0.0%'
contains "$err" "Skipping \"can't-read.dat\":"
contains "$err" "Skipping 'gone.TXT': No such file or directory"
pass 'missing and unreadable tracked files still contribute to file totals'

repo "$scratch/unmerged"
printf 'working\ncopy' >conflicted.txt
blob=$(printf 'base\n' | git hash-object -w --stdin)
for stage in 1 2 3; do printf '100644 %s %s\tconflicted.txt\n' "$blob" "$stage"; done | git update-index --index-info
quiet
expect_count 1 2
pass 'unmerged index stages count one working-tree file'

repo "$scratch/unicode"
printf 'a' >"one.İ"
printf 'b' >"two.i̇"
printf 'c' >"three.ΟΣ"
git add -A
quiet -t
contains "$out" '.i̇'
contains "$out" '.ος'
LC_ALL=C grep -aEq '^[.]i̇ +2 +66[.]7% +2 +66[.]7%$' "$out" || fail 'Unicode case grouping'
pass 'Unicode extension grouping and contextual lowercase'

for width in 48 80 100; do
    COLUMNS=$width quiet --help
    contains "$out" 'usage: glc'
    contains "$out" '--keep DIR'
    contains "$out" '--pull'
    awk -v width="$width" 'length > width {exit 1}' "$out" || fail 'help exceeds terminal width'
done
usage_error() {
    local message=$1
    shift
    run 2 "$@"
    [[ ! -s $out ]] || fail 'unexpected output for usage error'
    contains "$err" 'usage: glc'
    contains "$err" "$message"
}
usage_error 'unrecognized arguments' --unknown
usage_error 'expected one argument' --keep
usage_error 'not allowed with argument' --keep keep --pull
usage_error '--keep requires a Git URL' --keep=dir .
usage_error '--pull requires a local checkout' --pull 'git@[::1]:owner/repo'
usage_error 'folder does not exist' -- -missing
usage_error 'ignored explicit argument' --types=yes
pass 'help layout, option validation, SSH URLs and exit code 2'

cd "$scratch"
run 1 .
contains "$err" 'git ls-files failed'
[[ ! -s $out ]] || fail 'non-repository produced a report'
# Keep toolchain DLLs on PATH for builds that use dynamic linking.
IFS=: read -ra path_dirs <<< "$PATH"
git_free="$scratch"
for dir in "${path_dirs[@]}"; do
    if [[ -n $dir && ! -f $dir/git && ! -f $dir/git.exe ]]; then git_free+=":$dir"; fi
done
capture 1 env PATH="$git_free" "$glc" .
contains "$err" 'Cannot access repository'
[[ ! -s $out ]] || fail 'missing Git produced a report'
pass 'missing Git and non-repositories return exit code 1'

origin="$scratch/origin with spaces"
repo "$origin"
printf 'first\n' >tracked.txt
commit first
printf 'second\n' >tracked.txt
commit second
printf 'uncommitted\nedits\n' >tracked.txt
url=$(file_url "$origin")
cd "$scratch"
quiet "$url"
expect_count 1 1
clean_clones
run 1 "$(file_url "$scratch/missing.git")"
contains "$err" 'git clone failed'
[[ ! -s $out ]] || fail 'failed clone produced a report'
clean_clones
pass 'one-off clones count committed content and clean up on success and failure'

saved="$scratch/saved clone"
mkdir "$saved"
quiet --keep "$saved" "$url"
expect_count 1 1
[[ $(git -C "$saved" rev-list --count HEAD) == 1 ]] || fail 'clone was not shallow'
cd "$origin"
printf 'new\nupstream' >tracked.txt
commit upstream
quiet "$saved"
expect_count 1 1
quiet "$saved" --pull
expect_count 1 2
[[ $(git -C "$saved" rev-parse HEAD) == "$(git rev-parse HEAD)" ]] || fail 'pull missed upstream HEAD'
mkdir "$scratch/occupied"
printf 'keep me' >"$scratch/occupied/existing"
run 1 "$url" --keep "$scratch/occupied"
contains "$err" 'git clone failed'
[[ ! -s $out && $(cat "$scratch/occupied/existing") == 'keep me' && ! -e $scratch/occupied/.git ]] || fail 'occupied destination changed'
pass 'retained shallow clones, fast-forward updates and occupied destinations'

cd "$saved"
printf 'local\n' >tracked.txt
commit local
head_before=$(git rev-parse HEAD)
cd "$origin"
printf 'diverged\n' >tracked.txt
commit diverged
run 1 --pull "$saved"
contains "$err" 'git pull failed'
[[ ! -s $out && $(git -C "$saved" rev-parse HEAD) == "$head_before" && $(cat "$saved/tracked.txt") == local ]] || fail 'failed pull changed the local checkout'
pass 'divergent pulls preserve the checkout and skip counting'

repo "$scratch/links"
printf 'inside\n' >inside.txt
printf 'outside\n%.0s' {1..5} >"$scratch/outside.txt"
git add inside.txt
for link in in out; do
    if [[ $link == in ]]; then target=inside.txt; else target=$(native_path "$scratch/outside.txt"); fi
    blob=$(printf '%s' "$target" | git hash-object -w --stdin)
    git update-index --add --cacheinfo "120000,$blob,$link.txt"
done
git commit -qm links
run 0 --keep "$scratch/links copy" "$(file_url "$PWD")"
if [[ -L $scratch/links\ copy/out.txt ]]; then
    contains "$out" 'Total lines: 2'
    contains "$out" 'Tracked files skipped: 1'
    contains "$err" 'path does not resolve inside the checkout'
    quiet "$scratch/links copy"
    expect_count 3 7
else
    expect_count 3 3
fi
[[ -s $scratch/outside.txt ]] || fail 'outside file changed'
pass 'checkout symlinks and unrestricted local scans'

cc=${CC:-cc}
if $windows; then
    "$cc" -std=c11 -Wall -Wextra -Werror -municode "$root/tests/terminal_windows.c" -o "$scratch/terminal.exe"
    repo "$scratch/console"
    printf 'slow.* filter=glc-delay\n' >.gitattributes
    printf 'one\n' >slow.é
    commit console
    # Git's checkout filter waits until the test has observed two animation frames.
    export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=filter.glc-delay.smudge
    export GLC_TEST_GATE="$(native_path "$scratch/continue")"
    export GIT_CONFIG_VALUE_0='i=0; while test ! -f "$GLC_TEST_GATE" && test "$i" -lt 200; do sleep 0.05; i=$((i+1)); done; cat'
    "$scratch/terminal.exe" "$(native_path "$glc")" "$(file_url "$PWD")" "$(native_path "$PWD")" "$(native_path "$scratch/report")"
    LC_ALL=C sed $'s/\r$//' "$scratch/report" >"$out"
    expect_count 2 2
    pass 'Windows console animation, cleanup and Unicode output'
else
    repo "$scratch/"$'native-\xff'
    raw=$'bad-\xff.T\xfe'
    control=$'control\'\n\t\\\x01.txt'
    literal=$'actual-\xf3\xb0\x83\xbf.\xf3\xb0\x84\x80'
    for name in "$raw" "$control" "$literal"; do printf 'one\nlast' >"$name"; done
    git add -A
    quiet -t
    contains "$out" $'.t\xfe'
    contains "$out" $'.\xf3\xb0\x84\x80'
    rm -- "$raw" "$control"
    run 0 -t .
    contains "$out" 'Tracked files skipped: 2'
    contains "$err" '\udcff'
    contains "$err" '\n\t\\\x01'
    usage_error '\udcff' "$PWD/$raw"
    pass 'raw POSIX filenames and escaped diagnostics'

    "$cc" -std=c11 -Wall -Wextra -Werror "$root/tests/terminal_posix.c" -o "$scratch/terminal"
    repo "$scratch/terminal repo"
    "$scratch/terminal" "$glc" >"$out" 2>"$err"
    expect_count 0 0
    [[ ! -s $err ]] || fail 'quick scan rendered an animation'
    printf 'first\n' >a.txt
    touch b.txt
    git add -A
    rm -- b.txt
    mkfifo b.txt
    "$scratch/terminal" "$glc" 'Counting lines (1/2 files)' b.txt >"$out" 2>"$err"
    expect_count 2 2
    inspect_frames() {
        LC_ALL=C awk -v RS='\r' -v label="$1" -v ending="$2" '
            index($0, label) {if (length > 47) exit 1; if ($0 != last) frames++; last=$0; next}
            /^ +$/ {if (frames >= 2) cleared=1; next}
            length && $0 != "\n" {if (!cleared || $0 != ending) exit 1; found=1}
            END {if (frames < 2 || !cleared || (length(ending) && !found)) exit 1}
        ' "$err" || { cat "$err" >&2; fail 'unexpected terminal frames'; }
    }
    inspect_frames 'Counting lines (1/2 files)' ''
    pass 'quick terminal scans and live per-file progress with erasure'

    mkdir "$scratch/fake-bin"
    cat >"$scratch/fake-bin/git" <<'GIT'
#!/bin/sh
read -r line < "$GLC_TEST_GATE"
echo 'delayed failure' >&2
exit 1
GIT
    chmod +x "$scratch/fake-bin/git"
    mkfifo "$scratch/gate"
    status=0
    PATH="$scratch/fake-bin:$PATH" GLC_TEST_GATE="$scratch/gate" "$scratch/terminal" "$glc" 'Listing tracked files' "$scratch/gate" >"$out" 2>"$err" || status=$?
    [[ $status == 1 && ! -s $out ]] || fail 'slow Git failure returned the wrong status or stdout'
    inspect_frames 'Listing tracked files' 'git ls-files failed: delayed failure'
    pass 'live progress clears before a Git error'
fi
clean_clones
printf '%d integration checks passed\n' "$passed"
