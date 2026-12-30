#!/bin/bash
# The parts of the bridge framework that an image chooses
# (docs/bridge-interfaces.md "Choosing them"): each is compiled as in an image,
# and what it leaves for others to provide is held against what it may use.
# The core needs the board alone, so an image without the model links. Nothing
# needs the status page.
#   ./check_parts.sh <scratch dir> [repository]
set -euo pipefail
T="$1"
FW="$(cd "${2:-$(dirname "$0")/../..}" && pwd)/bridge"
mkdir -p "$T"
sh "$FW/config/config_html.sh" | gzip -9nc > "$T/config.html.gz" # for config_html.S
fail=0
bad() { echo "check_parts: $*"; fail=1; }
# part <name> <coordinator> <files>: one object of them, and what it still needs
part() {
    local name="$1" c="$2" o=() f
    shift 2
    for f in "$@"; do
        "${CC:-gcc}" -std=c11 -O1 -fno-stack-protector -DBRIDGE_COORDINATOR="$c" -DBRIDGE_SEND=0 \
            -DBRIDGE_RECORDS="$([ "$name" = records ] && echo 1 || echo 0)" -DSERVER_MODE_NONE="$c" -DSERVER_MODE_TADO=0 -I"$FW/include" -I"$FW" -I"$T" \
            -c "$FW/$f" -o "$T/$name-${f//\//_}.o"
        o+=("$T/$name-${f//\//_}.o")
    done
    "${CC:-gcc}" -r -nostdlib "${o[@]}" -o "$T/$name.o"
    nm -u "$T/$name.o" | awk '{print $2}' | sort -u >"$T/$name.needs"
}
libc='^(_.*|mem[a-z]+|str[a-z]+|v?snprintf|abort)$'
# others <name>: what it needs beyond the board and the C library
others() { grep -vE "$libc|^board_" "$T/$1.needs" || true; }
# board <name> <number>: how many of the board's functions it needs
board() {
    local n
    n=$(grep -c '^board_' "$T/$1.needs" || true)
    [ "$n" = "$2" ] || bad "$1 needs $n functions of the board, not $2 (docs/bridge-interfaces.md)"
}
core="core/coap.c core/members.c core/relay.c core/manage.c"
model="bridge_network.c command.c bridge.c bridge_configure.c model/device_slot.c model/device.c
    model/zone.c model/system.c messaging/exchange.c storage/snapshot.c storage/kvs.c storage/flash_wipe.c"
coordinator="coordinator/request.c coordinator/zone_config.c coordinator/time_zone.c
    coordinator/schedule.c coordinator/manual.c coordinator/utc_clock.c storage/flash_pair.c storage/schedule_store.c"
# With a server, and with none.
part core 0 $core core/uplink_hold.c
part model 0 $core core/uplink_hold.c $model
part page 0 $core core/uplink_hold.c $model status/status_page.c
part none 1 $core $model $coordinator
part records 1 $core $model $coordinator storage/records.c
part config 1 $core $model $coordinator config/config_access.c config/config_change.c \
    config/config_edit.c config/config_html.S config/config_json.c \
    config/config_lock.c config/config_page.c config/config_schedule.c config/config_state.c config/config_status.c
for p in core model page none records config; do
    x=$(others $p)
    [ -z "$x" ] || bad "$p needs more than the board:" $x
done
board core 24
board model 35
board page 35
board none 30
board records 31
board config 31
[ "$fail" = 0 ] && echo "check_parts: each choice of parts needs the board alone"
exit "$fail"
