#!/bin/sh
# The layers of the local framework (docs/framework-library.md): the firmware
# includes only what is in framework/include, the status page only the
# interface, and the local model never uses the coordinator. That the
# framework needs nothing of the firmware shows when it builds without src/
# (Makefile, local-neutral).
#   ./check_layers.sh [repository]
root="${1:-$(dirname "$0")/../..}"
fail=0
# refuse <why> <folder> <pattern of an include that is not allowed>
refuse() {
    [ -d "$2" ] || { echo "check_layers: no $2"; fail=1; return; }
    found=$(grep -rnE --include='*.[ch]' "^[[:space:]]*#[[:space:]]*include[[:space:]]*\"[^\"]*($3)" "$2")
    [ -z "$found" ] || { echo "check_layers: $1:"; echo "$found"; fail=1; }
}
inside='(model|messaging|coordinator|storage)/|framework_(internal|crc32)\.h'
coordinator='coordinator/'
refuse "the firmware may use only framework/include" "$root/src" "$inside|framework/"
refuse "the status page may use only framework/include" "$root/framework/status" "$inside"
for part in model messaging storage; do
    refuse "$part may not use the coordinator" "$root/framework/$part" "$coordinator"
done
[ "$fail" = 0 ] && echo "check_layers: the layers hold"
exit "$fail"
