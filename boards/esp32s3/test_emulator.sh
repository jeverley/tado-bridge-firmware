#!/bin/bash
# Builds and runs this board in Espressif's emulator (QEMU): the framework's own
# test on the ESP32-S3's processor, with a server and without, then the board
# itself with pretend devices, started twice on the same flash. Needs ESP-IDF's
# environment, with its qemu-xtensa tool.
#   ./test_emulator.sh [build folder]
set -u
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/build/emulator}
mkdir -p "$out" || exit 1
out=$(cd "$out" && pwd)
fail=0

build() { # <name> <project> [options]
    local name=$1 project=$2
    shift 2
    if ! idf.py -C "$project" -B "$out/$name" -DSDKCONFIG="$out/$name.sdkconfig" "$@" build \
        > "$out/$name.build.log" 2>&1; then
        echo "test_emulator: $name does not build, see $out/$name.build.log"
        exit 1
    fi
    (cd "$out/$name" && python -m esptool --chip esp32s3 merge_bin --fill-flash-size 8MB \
        -o "$out/$name.flash.bin" @flash_args) > "$out/$name.merge.log" 2>&1 \
        || { echo "test_emulator: $name makes no flash image, see $out/$name.merge.log"; exit 1; }
}
# Runs until the line is there, 90 s at most.
run() { # <name> <log> <last line>
    local pid i
    : > "$out/$2"
    qemu-system-xtensa -nographic -machine esp32s3 -no-reboot \
        -drive "file=$out/$1.flash.bin,if=mtd,format=raw" > "$out/$2" 2>&1 < /dev/null &
    pid=$!
    for ((i = 0; i < 180; i++)); do
        grep -qE "$3|Guru Meditation|abort\(\)" "$out/$2" && break
        kill -0 "$pid" 2> /dev/null || break
        sleep 0.5
    done
    kill "$pid" 2> /dev/null
    wait "$pid" 2> /dev/null
}
want() { # <log> <text>
    grep -qF -- "$2" "$out/$1" || { echo "test_emulator: $1 has no \"$2\""; fail=1; }
}

build board "$here" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.emulator"
for c in 0 1; do
    build "framework_$c" "$here/framework_test" -DCOORDINATOR=$c
done

for c in 0 1; do
    run "framework_$c" "framework_$c.log" 'framework_test: ' &
done
# What the framework learned is written after a minute (snapshot.h).
run board first.log 'all is saved'
run board second.log 'the page ends'
wait
for c in 0 1; do
    want "framework_$c.log" "framework_test: passed"
done

want first.log "kept from the last run: value no, schedule no, zone no"
want first.log "clock 1"
want first.log "sent to slot 3: code 2.05, 5 bytes"
want first.log "sent to slot 3: code 2.04, 0 bytes"
want first.log "time zone 0, schedule 0"
want first.log "pairing refused 1"
want first.log "all is saved"
want second.log "kept from the last run: value yes, schedule yes, zone yes"
for log in first.log second.log; do
    want $log "the page ends"
    if grep -E 'Guru Meditation|abort\(\)|task_wdt|no usable partition' "$out/$log"; then
        fail=1
    fi
done
[ $fail = 0 ] && echo "test_emulator: passed"
exit $fail
