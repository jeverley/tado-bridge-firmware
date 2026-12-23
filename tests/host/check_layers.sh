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
[ "$fail" = 0 ] && echo "check_layers: the layers hold"
exit "$fail"
