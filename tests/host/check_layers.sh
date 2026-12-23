#!/bin/sh
# The layers of the bridge framework (docs/bridge-framework.md): the firmware
# includes only what is in bridge/include, the status page only the
# interface, and the model never uses the coordinator. That the
# framework needs nothing of the firmware shows when it builds without src/
# (Makefile, framework-neutral).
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
refuse "the status page may use only bridge/include" "$root/bridge/status" "$inside"
for part in model messaging storage; do
    refuse "$part may not use the coordinator" "$root/bridge/$part" "$coordinator"
done
# The server's connection (src/server) reaches the bridge through
# server_port.h alone: not its radio, update task or board.
board='(radio(_[a-z]+)?|link|csl(_[a-z]+)?|cc110l|mac|lowpan|txgate|network|pair|pair_found|devlist|identity|board|fault_led|fwupd_task|watchdog|build_id|bridge_port)\.h|board/'
found=$(grep -rnE --include='*.[ch]' "^[[:space:]]*#[[:space:]]*include[[:space:]]*\"($board)" "$root/src/server")
[ -z "$found" ] || { echo "check_layers: src/server may use the bridge only through server_port.h:"
    echo "$found"; fail=1; }
[ "$fail" = 0 ] && echo "check_layers: the layers hold"
exit "$fail"
