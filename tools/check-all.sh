#!/usr/bin/env bash
# The full round of checks, side by side: all host tests, all images, the Enhanced
# ACK's path in each image against the last pushed commit, and the emulator test when
# ESP-IDF's environment is loaded. Prints a line for each and fails if one does.
#   tools/check-all.sh [part] [commit to compare the ACK's path with]
# A part, for CI: --tests (the host tests), --images (the images and the ACK's path) or
# --compile (the images alone).
# The logs, the images and those of the other commit are in build/check.
# tools/check-no-firmware.sh is for the push itself and not part of this.
set -uo pipefail
cd "$(dirname "$0")/.."
root=$PWD out=$PWD/build/check start=$SECONDS
images=(
    "default"
    "model BRIDGE_MODEL=1"
    "psa0 RADIO_PSA=0"
    "homekit HOMEKIT=1"
    "none SERVER_MODE=none"
    "none-homekit SERVER_MODE=none HOMEKIT=1"
    "matter SERVER_MODE=none MATTER=1 BRIDGE_SEND=1"
)
part=all
case "${1:-}" in
    --tests | --images | --compile) part=${1#--}; shift ;;
    -*) echo "usage: $0 [--tests | --images | --compile] [commit]" >&2; exit 2 ;;
esac
for tool in arm-none-eabi-gcc cmake gawk xxd python3 openssl; do
    command -v "$tool" > /dev/null || { echo "check-all: $tool is missing"; exit 1; }
done
if [[ $# -gt 0 ]]; then
    base=$(git rev-parse --verify -q "$1^{commit}") || { echo "check-all: no commit $1"; exit 1; }
else
    # The newest commit on the remote, back along this branch and not one merged into it.
    first=$(git rev-list --first-parent HEAD --not --remotes | tail -n 1)
    base=$(git rev-parse "${first:-HEAD}${first:+^1}")
fi
mkdir -p "$out"
rm -f "$out"/*.result
# The images would all build this library at once and break each other's.
if ! make vendor/libopencm3/lib/libopencm3_stm32f4.a > "$out/libopencm3.log" 2>&1; then
    echo "check-all: libopencm3 does not build, see $out/libopencm3.log"
    exit 1
fi

say() { # <check> <passed or what went wrong>
    echo "$1: $2 ($((SECONDS - start)) s)"
    echo "$2" > "$out/$1.result"
}

build_images() { # <source> <folder>: false if one does not build
    local image name options pids=() pid bad=0
    for image in "${images[@]}"; do
        read -r name options <<< "$image"
        # shellcheck disable=SC2086
        make -C "$1" BUILD_DIR="$2/$name" $options > "$2/$name.log" 2>&1 &
        pids+=("$!")
    done
    for pid in "${pids[@]}"; do wait "$pid" || bad=1; done
    return $bad
}

# The other commit's images, built once: its files with this checkout's libraries.
base_images() {
    local dir=$out/base-$base src=$out/base-src image name
    [[ -e $dir/done ]] && return 0
    # A library that it did not have yet makes no difference to it.
    git diff --quiet --diff-filter=a "$base" -- vendor || { echo "vendor/ differs from $base" >&2; return 1; }
    rm -rf "$src" "$dir"
    mkdir -p "$src" "$dir"
    git archive "$base" | tar -x -C "$src" || return 1
    rm -rf "$src/vendor"
    ln -s "$root/vendor" "$src/vendor"
    [[ ! -e config/local.cmake ]] || ln -s "$root/config/local.cmake" "$src/config/local.cmake"
    build_images "$src" "$dir" && touch "$dir/done"
}

ack_paths() {
    local image name bad=0
    for image in "${images[@]}"; do
        name=${image%% *}
        tools/ack-path-diff.sh "$out/base-$base/$name/tado-bridge.elf" \
            "$out/images/$name/tado-bridge.elf" > "$out/ack-$name.log" 2>&1 || bad=1
    done
    return $bad
}

[[ $part != all && $part != tests ]] || {
    if make -j"$(nproc)" test > "$out/tests.log" 2>&1; then say tests passed
    else say tests "FAILED, see $out/tests.log"; fi
} &
[[ $part == tests ]] || {
    mkdir -p "$out/images"
    if ! build_images "$root" "$out/images"; then say images "FAILED, see $out/images"
    else
        say images passed
        if [[ $part == compile ]]; then :
        elif ! base_images 2> "$out/base.log"; then say ack-path "NOT COMPARED, see $out/base.log"
        elif ack_paths; then say ack-path "passed, the same as in ${base:0:7}"
        else say ack-path "DIFFERS from ${base:0:7}, see $out/ack-*.log"; fi
    fi
} &
if [[ $part != all ]]; then :
elif command -v idf.py > /dev/null && command -v qemu-system-xtensa > /dev/null; then
    {
        if boards/esp32s3/test_emulator.sh > "$out/emulator.log" 2>&1; then say emulator passed
        else say emulator "FAILED, see $out/emulator.log"; fi
    } &
else
    echo "emulator: LEFT OUT, as ESP-IDF's environment is not loaded"
fi
wait
need=(tests images)
[[ $part == all ]] || need=("${part/compile/images}")
for check in "${need[@]}"; do [[ -s $out/$check.result ]] || say "$check" "FAILED, no result"; done
if [[ -n $(grep -L '^passed' "$out"/*.result) ]]; then
    echo "check-all: FAILED after $((SECONDS - start)) s"
    exit 1
fi
echo "check-all: passed in $((SECONDS - start)) s"
