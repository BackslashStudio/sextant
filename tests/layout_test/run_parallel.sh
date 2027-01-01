#!/usr/bin/env bash
# Run from the output directory. Each worker needs its own files and GL state.
set -euo pipefail
bindir=$(cd "$(dirname "$1")" && pwd)
exe=$bindir/$(basename "$1")
names=$("$exe" --list-groups)
first=() second=() volume=()
while IFS= read -r name; do
    name=${name%$'\r'}
    # Volume alone takes about as long on llvmpipe as half the remaining groups.
    case "$name" in
        volume) volume+=("$name") ;;
        [a-m]*) first+=("$name") ;;
        *) second+=("$name") ;;
    esac
done <<< "$names"

run() {
    local dir=$1
    shift
    mkdir -p "$dir"
    cd "$dir"
    if (( $# == 0 )); then echo "empty test partition: $dir" >&2; return 1; fi
    "$exe" "$@" > layout_test.txt 2>&1
}
echo "Running layout_test: volume, a-m and n-z in parallel"
run volume "${volume[@]}" & v=$!
run a-m "${first[@]}" & a=$!
run n-z "${second[@]}" & b=$!
status=0
for pid in "$v" "$a" "$b"; do
    wait "$pid" || status=$?
done
for dir in volume a-m n-z; do
    echo "[$dir]"
    cat "$dir/layout_test.txt"
    if [[ -n ${SEXTANT_POISON_GL:-} ]] && ! grep -q '^poisoned: [1-9]' "$dir/layout_test.txt"; then
        echo "FAIL: no poisoned allocations in $dir"
        status=1
    fi
done
echo "Parallel wall time: ${SECONDS} s"
if (( status != 0 )); then
    echo "layout_test worker failed (exit $status)"
    exit "$status"
fi
awk '/^[0-9]+ checks, / { checks += $1; failures += $3; workers++ }
     END { print checks " checks, " failures " failures"; exit (workers != 3 || failures != 0) }' \
    volume/layout_test.txt a-m/layout_test.txt n-z/layout_test.txt
