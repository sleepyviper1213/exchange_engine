#!/usr/bin/env bash
# Fuzz each harness for a fixed time.
#
#     cmake --workflow --preset linux-clang-fuzz
#     scripts/fuzz.sh [seconds per harness, default 60]
#
# New inputs go to fuzz-corpus/<harness>/; the checked-in corpus in
# fuzz/corpus/ is only read. A crashing input is written to fuzz-crashes/ and
# the script fails after every harness has had its turn. Copy the input into
# fuzz/corpus/<harness>/ once fixed: from then on ctest replays it.
set -uo pipefail
cd "$(dirname "$0")/.."

seconds="${1:-60}"
preset=linux-clang-fuzz
bin_dir="build/$preset/fuzz/Debug"
crashes="fuzz-crashes"
mkdir -p "$crashes"

export ASAN_OPTIONS="abort_on_error=1:strict_string_checks=1:detect_stack_use_after_return=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"

failed=0
found=0
for binary in "$bin_dir"/fuzz_*; do
    [ -x "$binary" ] || continue
    found=1
    name="${binary##*/fuzz_}"
    mkdir -p "fuzz-corpus/$name"
    seeds=()
    [ -d "fuzz/corpus/$name" ] && seeds+=("fuzz/corpus/$name")
    echo "::group::$name for ${seconds}s"
    "$binary" "fuzz-corpus/$name" ${seeds[@]+"${seeds[@]}"} \
        -max_total_time="$seconds" \
        -timeout=10 \
        -rss_limit_mb=2048 \
        -print_final_stats=1 \
        -artifact_prefix="$crashes/$name-" || failed=1
    echo "::endgroup::"
done

# Shrink each grown corpus to the inputs that still add coverage, or the cache
# the CI job saves would only ever get bigger.
if [ "$failed" -eq 0 ]; then
    for binary in "$bin_dir"/fuzz_*; do
        [ -x "$binary" ] || continue
        name="${binary##*/fuzz_}"
        rm -rf "fuzz-corpus-min/$name"
        mkdir -p "fuzz-corpus-min/$name"
        "$binary" -merge=1 "fuzz-corpus-min/$name" "fuzz-corpus/$name" >/dev/null &&
            rm -rf "fuzz-corpus/$name" &&
            mv "fuzz-corpus-min/$name" "fuzz-corpus/$name"
    done
    rm -rf fuzz-corpus-min
fi

if [ "$found" -eq 0 ]; then
    echo "error: no harness in $bin_dir. Build first: cmake --workflow --preset $preset" >&2
    exit 1
fi
exit "$failed"
