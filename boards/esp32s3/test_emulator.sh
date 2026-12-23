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
# The computer's ports: the bridge's page, and the time server.
page_port=12180
time_port=12123 # as in sdkconfig.emulator
started=()
trap 'kill "${started[@]}" 2> /dev/null' EXIT

start() { # <name> <log> [options]: sets pid
    local name=$1 log=$2
    shift 2
    qemu-system-xtensa -nographic -machine esp32s3 -no-reboot \
        -drive "file=$out/$name.flash.bin,if=mtd,format=raw" "$@" > "$out/$log" 2>&1 < /dev/null &
    pid=$!
    started+=("$pid")
}
until_line() { # <log> <line>: 90 s at most, false if it did not come
    local i
    for ((i = 0; i < 180; i++)); do
        grep -qE "$2|Guru Meditation|abort\(\)" "$out/$1" && break
        kill -0 "$pid" 2> /dev/null || break
        sleep 0.5
    done
    grep -qE "$2" "$out/$1"
}
stop() {
    kill "$pid" 2> /dev/null
    wait "$pid" 2> /dev/null
}
run() { # <name> <log> <last line>
    start "$1" "$2"
    until_line "$2" "$3"
    stop
}
get() { # <path> <file>: the answer with its header
    curl --noproxy '*' -s -i --max-time 40 "http://127.0.0.1:$page_port$1" > "$out/$2"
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
framework_runs=$(jobs -p)
python3 "$here/emulator_time.py" $time_port > "$out/time.log" 2>&1 &
started+=("$!")
net=(-nic "user,model=open_eth,hostfwd=tcp:127.0.0.1:$page_port-:80")
start board first.log "${net[@]}"
until_line first.log 'all is set' || { echo "test_emulator: the board did not get far, see $out/first.log"; exit 1; }
get / page.txt
get /other other.txt
# A client that says nothing holds the page up for 20 s and no longer.
exec 3<> "/dev/tcp/127.0.0.1/$page_port"
sleep 0.5
get / after.txt
exec 3>&-
# What the framework learned is written after a minute (snapshot.h).
until_line first.log 'all is saved'
stop
start board second.log "${net[@]}"
until_line second.log 'all is set'
stop
# shellcheck disable=SC2086
wait $framework_runs
for c in 0 1; do
    want "framework_$c.log" "framework_test: passed"
done

want first.log "kept from the last run: value no, schedule no, zone no"
want first.log "the time is known (unix 1800000000)"
want first.log "sent to slot 3: code 2.05, 5 bytes"
want first.log "sent to slot 3: code 2.04, 0 bytes"
want first.log "time zone 0, schedule 0"
want first.log "pairing refused 1"
want first.log "all is saved"
want page.txt "HTTP/1.1 200"
want page.txt "Schedules: running"
want page.txt "3: valve, zone 1"
want after.txt "3: valve, zone 1"
want other.txt "HTTP/1.1 404"
want second.log "kept from the last run: value yes, schedule yes, zone yes"
for log in first.log second.log; do
    want $log "all is set"
    if grep -E 'Guru Meditation|abort\(\)|task_wdt|no usable partition' "$out/$log"; then
        fail=1
    fi
done
[ $fail = 0 ] && echo "test_emulator: passed"
exit $fail
