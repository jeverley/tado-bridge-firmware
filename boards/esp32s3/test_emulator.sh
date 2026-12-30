#!/bin/bash
# Builds and runs this board in Espressif's emulator (QEMU): the framework's own
# test on the ESP32-S3's processor, with a server and without; the board itself
# with pretend devices, started twice on the same flash; and the radio's code on a
# pretend chip, with made-up frames on its air. Needs ESP-IDF's environment, with
# its qemu-xtensa tool, and a C compiler for the computer.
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
radio_page_port=12181
listen_page_port=12182
update_page_port=12183
heard_page_port=12184
time_port=12123 # as in sdkconfig.emulator
started=()
trap 'kill "${started[@]}" 2> /dev/null' EXIT

# The emulated clock counts instructions and skips the time in which the board only waits
# (-icount), so the minute until the framework saves is still a minute for the board.
start() { # <name> <log> [options]: sets pid
    local name=$1 log=$2
    shift 2
    : > "$out/$log" # now, or until_line may still see the last run's
    qemu-system-xtensa -nographic -machine esp32s3 -no-reboot -icount shift=5,sleep=off \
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
ends() { # it restarts, and the emulator ends with that: 30 s at most
    local i
    for ((i = 0; i < 60; i++)); do
        kill -0 "$pid" 2> /dev/null || break
        sleep 0.5
    done
    stop
}
run() { # <name> <log> <last line>
    start "$1" "$2"
    until_line "$2" "$3"
    stop
}
get() { # <path> <file> [port]: the answer with its header
    curl --noproxy '*' -s -i --max-time 40 "http://127.0.0.1:${3:-$page_port}$1" > "$out/$2"
}
want() { # <log> <text>
    grep -qF -- "$2" "$out/$1" || { echo "test_emulator: $1 has no \"$2\""; fail=1; }
}

src=$here/../../src
crypto=$here/../../vendor/mbedtls
# The radio's partition with the records of a made-up home.
records() { # <name>
    local offset
    offset=$(sed -n 's/^radio,.* \(0x[0-9a-f]*\), *0x8000$/\1/p' "$here/partitions.csv")
    cc -std=gnu11 -Wall -Wextra -Werror -DRADIO_TX_ALLOWED=0 -DRADIO_NET_CHANNEL=26 \
        -DMBEDTLS_CONFIG_FILE='"mbedtls_host_config.h"' \
        -I"$src" -I"$crypto/include" -I"$here/../../tests/host" \
        "$here/devices/radio/pretend_records.c" "$src/store.c" "$crypto/library/platform_util.c" \
        -o "$out/pretend_records" \
        && "$out/pretend_records" "$out/records.bin" \
        && dd if="$out/records.bin" of="$out/$1.flash.bin" bs=4096 seek=$((offset / 4096)) \
            conv=notrunc status=none \
        || { echo "test_emulator: no records for $1"; exit 1; }
}

builds=()
build board "$here" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.emulator;sdkconfig.pretend_devices" &
builds+=("$!")
build radio "$here" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.emulator;sdkconfig.pretend_chip;sdkconfig.pretend_setup" &
builds+=("$!")
build listen "$here" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.emulator;sdkconfig.pretend_chip;sdkconfig.pretend_network" &
builds+=("$!")
for c in 0 1; do
    build "framework_$c" "$here/framework_test" -DCOORDINATOR=$c &
    builds+=("$!")
done
for b in "${builds[@]}"; do
    wait "$b" || exit 1
done
records radio
cp "$out/board.flash.bin" "$out/update.flash.bin"
cp "$out/listen.flash.bin" "$out/heard.flash.bin"

for c in 0 1; do
    run "framework_$c" "framework_$c.log" 'framework_test: ' &
done
{
    # The first start asks for the Wi-Fi details, and the second has them.
    radio_net=(-nic "user,model=open_eth,hostfwd=tcp:127.0.0.1:$radio_page_port-:80")
    start radio setup.log "${radio_net[@]}"
    until_line setup.log 'network: address'
    get / setup_form.txt $radio_page_port
    get /api/status setup_other.txt $radio_page_port
    save() { # <file> <form> [options]
        local file=$1 form=$2
        shift 2
        curl --noproxy '*' -s -i --max-time 40 -d "$form" "$@" "http://127.0.0.1:$radio_page_port/save" > "$out/$file"
    }
    save setup_short.txt 'name=A+home&password=short'
    save setup_site.txt 'name=A+home&password=SECRETword' -H 'Origin: http://evil.example'
    save setup_saved.txt 'name=A+home&password=SECRETword'
    until_line setup.log 'setup: ends with a restart'
    stop
    start radio radio.log "${radio_net[@]}"
    until_line radio.log 'air: all is received'
    get /api/status radio_status.txt $radio_page_port
    stop
} &
{
    # Three starts on one flash: it learns the key, it has the key and is turned off, it is off.
    listen_net=(-nic "user,model=open_eth,hostfwd=tcp:127.0.0.1:$listen_page_port-:80")
    start listen listen_1.log "${listen_net[@]}"
    until_line listen_1.log 'network: all is heard'
    get /api/listener listen_state.txt $listen_page_port
    get /api/log listen_lines.txt $listen_page_port
    get /api/log/0 listen_log.txt $listen_page_port
    get /api/status listen_status.txt $listen_page_port
    # As the page does it: one connection for all. Then one for each, in turn.
    url=http://127.0.0.1:$listen_page_port/api
    curl --noproxy '*' -s --max-time 40 -H 'X-Config-Key: none' -w '\n%{http_code} %{num_connects}\n' \
        "$url/status" "$url/listener" "$url/log/0" "$url/log" "$url/listener" > "$out/listen_kept.txt"
    get /api/status listen_after.txt $listen_page_port
    stop
    run listen listen_2.log 'restarts, as it was turned off'
    run listen listen_3.log 'radio: RX on channel'
} &
{
    # An update from the config page (main/update.c). Each start is on the flash of the one before.
    update_net=(-nic "user,model=open_eth,hostfwd=tcp:127.0.0.1:$update_page_port-:80")
    update_alone=(-nic hubport,hubid=1,model=open_eth) # nobody else is there
    send() { # <log of the board> <file> [wrong]
        until_line "$1" 'network: address'
        timeout 200 python3 "$here/emulator_update.py" $update_page_port "$out/board/bridge-emulator.update" ${3:-} \
            > "$out/$2" 2>&1
        until_line "$1" 'update: block .*whole: restarting'
        ends
    }
    start update update_1.log "${update_net[@]}"
    send update_1.log update_sent_1.txt wrong
    # On trial and without a network: the power goes, and the old image is back.
    start update update_2.log "${update_alone[@]}"
    until_line update_2.log 'on trial'
    stop
    start update update_3.log "${update_net[@]}"
    send update_3.log update_sent_3.txt
    # The same, with the power on: it gives up by itself.
    start update update_4.log "${update_alone[@]}"
    until_line update_4.log 'going back to the old one'
    ends
    start update update_5.log "${update_net[@]}"
    send update_5.log update_sent_5.txt
    # With its network it is kept.
    start update update_6.log "${update_net[@]}"
    until_line update_6.log 'the new image is kept'
    stop
    run update update_7.log 'update: emulator runs'
} &
{
    # A board that listens is updated too.
    heard_net=(-nic "user,model=open_eth,hostfwd=tcp:127.0.0.1:$heard_page_port-:80")
    start heard heard_1.log "${heard_net[@]}"
    until_line heard_1.log 'network: address'
    timeout 200 python3 "$here/emulator_update.py" $heard_page_port "$out/listen/bridge-emulator.update" \
        > "$out/heard_sent.txt" 2>&1
    until_line heard_1.log 'network: all is heard'
    until_line heard_1.log 'update: block .*whole: restarting'
    ends
    run heard heard_2.log 'update: emulator runs'
} &
side_runs=$(jobs -p)
python3 "$here/emulator_time.py" $time_port > "$out/time.log" 2>&1 &
started+=("$!")
net=(-nic "user,model=open_eth,hostfwd=tcp:127.0.0.1:$page_port-:80")
start board first.log "${net[@]}"
until_line first.log 'all is set' || { echo "test_emulator: the board did not get far, see $out/first.log"; exit 1; }
get / page.txt
get /other other.txt
get /api/status status.txt
curl --noproxy '*' -s --max-time 40 -X POST -H 'X-Config-Key: none' \
    "http://127.0.0.1:$page_port/api/unlock" > "$out/unlock.txt"
# A client that says nothing gives way.
exec 3<> "/dev/tcp/127.0.0.1/$page_port"
sleep 0.5
get /api/status after.txt
exec 3>&-
# What the framework learned is written after a minute (snapshot.h).
until_line first.log 'all is saved'
stop
start board second.log "${net[@]}"
until_line second.log 'all is set'
stop
# shellcheck disable=SC2086
wait $side_runs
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
grep -qE "memory: [1-9][0-9]* bytes free, lowest [1-9][0-9]*, largest piece [1-9]" "$out/first.log" \
    || { echo "test_emulator: first.log does not say how much memory is free"; fail=1; }
want page.txt "HTTP/1.1 200"
want status.txt '"schedules":"running"'
want after.txt '"schedules":"running"'
want other.txt "HTTP/1.1 404"
want page.txt "frame-ancestors 'none'"
want page.txt "Content-Encoding: gzip"
sed '1,/^\r$/d' "$out/page.txt" | gzip -dc > "$out/page.html"
sh "$here/../../bridge/config/config_html.sh" | cmp - "$out/page.html" || fail=1
want unlock.txt '{"state":"waiting","key":"'
# Three frames of ours, of them one twice, one spoilt, one for another bridge, one
# with another key. Nothing may be sent.
want radio.log "link: identity set"
want radio.log "radio: RX on channel 16 (866324156 Hz), PATABLE"
want radio.log "switched off (receive-only image)"
want radio.log "air: taken 2, again 1, bad crc 1, not for us 1, wrong key 1, bytes lost 0"
want radio.log "wake train seq 04: 10 frames (10 crc ok)"
want radio.log "air: pairing refused 1"
want radio.log "air: channel 16, transmit commands 0, bytes to send 0, misuse 0"
want radio.log "air: device 0 is a valve, in zone 1"
want setup_form.txt '<option value="A home"><option value="&quot;&gt;&lt;script&gt;">'
want setup_other.txt "HTTP/1.1 404"
want setup_short.txt "HTTP/1.1 400"
want setup_site.txt "HTTP/1.1 400"
want setup_saved.txt "HTTP/1.1 200"
want setup.log "Wi-Fi details saved"
grep -q SECRETword "$out"/setup*.txt "$out/setup.log" "$out/radio.log" && { echo "test_emulator: the password shows"; fail=1; }
want radio_status.txt '"devices":1'
# The listener: the pairing, a message, its long answer in parts, and one with another key.
want listen_1.log "log and no key"
want listen_1.log "key found, saved"
want listen_1.log "network: messages 3, wrong key 1, lost 0"
want listen_2.log "log and a key"
want listen_2.log "network: messages 2, wrong key 1, lost 0"
for log in listen_1.log listen_2.log; do
    want $log "listener: receives on channel 26, and has no way to send"
    want $log "network: channel 26, transmit commands 0, bytes to send 0, misuse 0, bytes lost 0"
done
# It has no network, so it is on the channel of a new one.
want listen_3.log "radio: RX on channel 26"
grep -q 'listener: receives' "$out/listen_3.log" && { echo "test_emulator: it still listens"; fail=1; }
want listen_state.txt '{"key":"in_use","receiving":true,"messages":3,"repeats":0,"damaged":0,"foreign":1,"incomplete":0,"lost":0,"heard_s":'
want listen_status.txt '"updates":true,"listening":true'
want listen_after.txt '"listening":true'
[ "$(grep -a '^200 [01]$' "$out/listen_kept.txt" | tr '\n' ' ')" = "200 1 200 0 200 0 200 0 200 0 " ] \
    || { echo "test_emulator: the page's connection is not kept"; fail=1; }
want listen_log.txt "X-Log-At: "
want heard_sent.txt "good: sent"
want heard_1.log "network: messages 3, wrong key 1, lost 0"
want heard_2.log "update: emulator runs from ota_1, on trial"
# Three messages, the last one joined from its parts.
for f in listen_log.txt listen_lines.txt; do
    sed '1,/^\r$/d' "$out/$f" > "$out/$f.lines"
    want $f.lines "bridge > device-3f21  CON POST d/pair"
    want $f.lines "valve-3f21 > bridge  CON PUT d/VA1234567890/sen  mid=0002 tok=0a  012d=0869 025e[4]"
    want $f.lines "bridge > valve-3f21  ACK 2.05  mid=0002 tok=0a  5000=0000"
    [ "$(wc -l < "$out/$f.lines")" = 3 ] || { echo "test_emulator: $f has not 3 messages"; fail=1; }
    grep -q "incomplete" "$out/$f.lines" && { echo "test_emulator: a part of $f is missing"; fail=1; }
done
# The made-up network's key and a secret value: in no log and on no page, as text or in hex.
if grep -liE "somebody|736f6d65626f6479|SECR|53454352" "$out"/listen_[123].log "$out"/listen_*.txt; then
    echo "test_emulator: a secret shows"
    fail=1
fi
want update_sent_1.txt 'locked: block 0 of'
want update_sent_1.txt '403 {"state":"locked"}'
want update_sent_1.txt 'this is not an update file for this bridge'
want update_sent_1.txt 'this update file is for another board'
want update_sent_1.txt 'with a gap: block 6 of'
want update_sent_1.txt 'the image was damaged on the way'
for n in 1 3 5; do
    want update_sent_$n.txt "good: sent"
    grep -qE 'update: emulator runs from ota_0.?$|update: emulator runs from ota_0.\[' "$out/update_$n.log" \
        || { echo "test_emulator: update_$n.log is not the old image"; fail=1; }
done
want update_2.log "update: emulator runs from ota_1, on trial"
want update_4.log "update: emulator runs from ota_1, on trial"
want update_4.log "going back to the old one"
want update_6.log "update: emulator runs from ota_1, on trial"
want update_6.log "the new image is kept"
want update_7.log "update: emulator runs from ota_1"
grep -q "on trial" "$out/update_7.log" && { echo "test_emulator: the kept image is still on trial"; fail=1; }
want second.log "kept from the last run: value yes, schedule yes, zone yes"
want first.log "all is set"
want second.log "all is set"
for log in first.log second.log setup.log radio.log listen_1.log listen_2.log listen_3.log update_1.log update_2.log update_3.log update_4.log update_5.log update_6.log update_7.log heard_1.log heard_2.log; do
    if grep -E 'Guru Meditation|abort\(\)|task_wdt|no usable partition' "$out/$log"; then
        fail=1
    fi
done
[ $fail = 0 ] && echo "test_emulator: passed"
exit $fail
