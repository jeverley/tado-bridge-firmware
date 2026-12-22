#!/bin/sh
# The layers of the local framework (docs/framework-library.md): what shows it
# includes only its interface, the local model never uses the coordinator, the
# firmware goes through framework.h, and the framework needs nothing of the
# firmware but the CoAP codec and CRC-32.
#   ./check_layers.sh [src]
src="${1:-$(dirname "$0")/../../src}"
fail=0
# refuse <why> <files> <pattern of an include that is not allowed>
refuse() {
    [ -d "$2" ] || { echo "check_layers: no $2"; fail=1; return; }
    found=$(grep -rnE --include='*.[ch]' "^[[:space:]]*#[[:space:]]*include[[:space:]]*\"[^\"]*($3)" "$2")
    [ -z "$found" ] || { echo "check_layers: $1:"; echo "$found"; fail=1; }
}
refuse "src/status may include only local/local.h of src/local" "$src/status" \
    'model/|coordinator/|local_[a-z]+\.h|zone_[a-z]+\.h|coord_[a-z_]+\.h|schedule_store\.h'
refuse "the local model may not use the coordinator" "$src/local/model" \
    'coordinator/|coord_[a-z_]+\.h|schedule_store\.h'
# The firmware outside src/local (src/homekit is a protocol and has local.h
# alone). coord_update* is the firmware's own, though it lies in src/local.
found=$(grep -rnE --include='*.[ch]' '^[[:space:]]*#[[:space:]]*include[[:space:]]*"[^"]*local/' "$src" \
    | grep -vE "^$src/(local|status)/" \
    | grep -vE '"local/(local|framework|framework_port|coordinator/coord_update[a-z_]*)\.h"')
[ -z "$found" ] || { echo "check_layers: the firmware may use only local.h, framework.h and framework_port.h:"; echo "$found"; fail=1; }
# The framework's own files: all of src/local but the bridge's, and the page.
own='/(local_port|port_flash|no_protocol|coord_port|coord_sntp|coord_update[a-z_]*)\.[ch]:'
found=$(grep -rnE --include='*.[ch]' '^[[:space:]]*#[[:space:]]*include[[:space:]]*"' \
    "$src/local" "$src/status/status_page.c" "$src/status/status_page.h" \
    | grep -vE "$own" \
    | grep -vE '"(coap|crc32)\.h"|"local/[a-z_/]+\.h"' \
    | grep -vE '"(framework|framework_port|framework_internal|local|status_page|devices|schedule_store|local_(kvs|keep|learn)|zone_[a-z]+|coord_(answer|clock|schedule|tz|zones))\.h"')
[ -z "$found" ] || { echo "check_layers: the framework may use nothing of the firmware's:"; echo "$found"; fail=1; }
found=$(grep -rnE --include='*.[ch]' '(port_flash|no_protocol|coord_(port|sntp|update[a-z_]*)|local_protocol)\.h"' "$src/local" | grep -vE "$own")
[ -z "$found" ] || { echo "check_layers: the framework may not use the bridge's files beside it:"; echo "$found"; fail=1; }
[ "$fail" = 0 ] && echo "check_layers: the layers hold"
exit "$fail"
