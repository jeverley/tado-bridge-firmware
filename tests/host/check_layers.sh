#!/bin/sh
# The layers of the bridge framework (docs/bridge-framework.md): the firmware
# includes only what is in bridge/include, the status page only the
# interface, the core never uses the parts above it, and the model never uses
# the coordinator. That the framework needs nothing of the firmware shows when
# it builds without src/ (Makefile, framework-neutral).
#   ./check_layers.sh [repository]
root="${1:-$(dirname "$0")/../..}"
fail=0
# refuse <why> <folder> <pattern of an include that is not allowed>
refuse() {
    [ -d "$2" ] || { echo "check_layers: no $2"; fail=1; return; }
    found=$(grep -rnE --include='*.[ch]' "^[[:space:]]*#[[:space:]]*include[[:space:]]*\"[^\"]*($3)" "$2")
    [ -z "$found" ] || { echo "check_layers: $1:"; echo "$found"; fail=1; }
}
inside='(model|messaging|coordinator|storage)/|bridge_(internal|crc32)\.h'
coordinator='coordinator/'
refuse "the firmware may use only bridge/include" "$root/src" "$inside|bridge/"
refuse "the status page may use only bridge/include" "$root/bridge/status" "$inside|config"
refuse "the config page may use only bridge/include" "$root/bridge/config" "$inside"
for part in model messaging storage; do
    refuse "$part may not use the coordinator" "$root/bridge/$part" "$coordinator"
done
refuse "the core may not use the parts above it" "$root/bridge/core" \
    '(model|messaging|coordinator|storage|status|config)/|(bridge|bridge_internal|bridge_crc32|status_page|config_page)\.h'
for part in model messaging storage coordinator; do
    refuse "$part may not use the pages, which an image may leave out" "$root/bridge/$part" \
        '(status|config)/|(status|config)_page\.h'
done
# Matter's stack knows no board, no operating system and not the network's code
# (docs/matter.md), so that another board can use it as it is. Of the framework it
# uses bridge.h, and bridge_apps.h for its place on the config page.
found=$(grep -rnE --include='*.[ch]' '^[[:space:]]*#[[:space:]]*include' "$root/matter" \
    | grep -vE '"(matter(_port)?|bridge(_apps)?|mt(_[a-z]+)?|mbedtls/[a-z0-9_]+)\.h"|<(std(bool|def|int)|string)\.h>')
[ -z "$found" ] || { echo "check_layers: matter/ may use only mbedTLS, matter_port.h, bridge.h and bridge_apps.h:"; echo "$found"; fail=1; }
# What an image has is chosen by which files are built (cmake/CMakeLists.txt),
# so the framework and the server's connection never ask.
found=$(grep -rnE --include='*.[ch]' '^[[:space:]]*#[[:space:]]*(el)?if.*(BRIDGE_MODEL|STATUS_PAGE([^_]|$))' \
    "$root/bridge" "$root/src/server")
[ -z "$found" ] || { echo "check_layers: a part may not ask which others are built:"; echo "$found"; fail=1; }
# Every message to a device passes the core's check that it is one of the home's.
found=$(grep -rn --include='*.[ch]' 'board_message_send(' "$root/bridge" "$root/src" \
    | grep -vE '/bridge/(core/relay\.c|include/board_interface\.h):|/src/board/devices\.c:')
[ -z "$found" ] || { echo "check_layers: only bridge/core may send to a device:"; echo "$found"; fail=1; }
# The server's connection (src/server) reaches the bridge through the
# framework's interfaces alone: not its radio, update task or board.
board='(board_interface|radio(_[a-z]+)?|link|csl(_[a-z]+)?|cc110l|mac|lowpan|txgate|network|pair|pair_found|devlist|identity|board|fault_led|fwupd_task|watchdog|build_id)\.h|board/'
found=$(grep -rnE --include='*.[ch]' "^[[:space:]]*#[[:space:]]*include[[:space:]]*\"($board)" "$root/src/server")
[ -z "$found" ] || { echo "check_layers: src/server may use the bridge only through the framework:"
    echo "$found"; fail=1; }
# The radio task's shared files know no chip (src/radio_chip.h): no register, buffer or pin.
# Of the driver they use the transmit functions with their guard (src/cc110l.h).
chip='radio_cc110l\.h|radio_gdo|gdo0_|cc110l_(reset|strobe|read|write|calibrate|set_pa|pa_|tx_feed|tx_abort|tx_done|ack_fire|take_)|(^|[^A-Z_])CC_[A-Z]'
shared='radio.c radio_rx.c radio_csl.c radio_pair.c radio_chip.h radio_internal.h'
for f in $shared; do
    [ -f "$root/src/$f" ] || { echo "check_layers: no src/$f"; fail=1; }
done
# shellcheck disable=SC2086
found=$(cd "$root/src" && grep -nE '[a-z]' $shared | grep -vE '^[^:]+:[0-9]+:[[:space:]]*(/\*|\*( |/|$)|//)' \
    | sed -E 's/CC_(TX|ACK|CAL)_[A-Z_]+//g' | grep -E "$chip")
[ -z "$found" ] || { echo "check_layers: the radio task's shared files may not know the chip:"
    echo "$found"; fail=1; }
# The factory reset, which no host test runs, clears a protocol's keys in every image, the network last.
order=$(sed -n '/^void factory_reset/,/^}/p' "$root/src/radio_flash.c" \
    | grep -oE 'bridge_clear\(true\)|bridge_protocol_storage_erase\(\)|network_factory_reset\(\)' | tr '\n' ' ')
[ "$order" = "bridge_clear(true) bridge_protocol_storage_erase() network_factory_reset() " ] \
    || { echo "check_layers: factory_reset() erases: $order"; fail=1; }
# The ESP-IDF component has every file of the framework.
for f in $(cd "$root/bridge" && find . -name '*.c' | sed 's|^\./||'); do
    grep -qE "(^|[ (])$f([ )]|\$)" "$root/bridge/CMakeLists.txt" \
        || { echo "check_layers: bridge/CMakeLists.txt leaves out $f"; fail=1; }
done
[ "$fail" = 0 ] && echo "check_layers: the layers hold"
exit "$fail"
