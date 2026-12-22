#!/bin/sh
# The layers of the local framework (src/local/local.h): what shows it includes
# only its interface, and the local model never uses the coordinator.
#   ./check_layers.sh [src]
src="${1:-$(dirname "$0")/../../src}"
fail=0
# refuse <why> <files> <pattern of an include that is not allowed>
refuse() {
    [ -d "$2" ] || { echo "check_layers: no $2"; fail=1; return; }
    found=$(grep -rnE --include='*.[ch]' "^[[:space:]]*#[[:space:]]*include[[:space:]]*\"[^\"]*($3)" "$2")
    [ -z "$found" ] || { echo "check_layers: $1:"; echo "$found"; fail=1; }
}
for user in homekit status; do
    refuse "src/$user may include only local/local.h of src/local" "$src/$user" \
        'model/|coordinator/|local_[a-z]+\.h|zone_[a-z]+\.h|coord_[a-z_]+\.h|schedule_store\.h'
done
refuse "the local model may not use the coordinator" "$src/local/model" \
    'coordinator/|coord_[a-z_]+\.h|schedule_store\.h'
[ "$fail" = 0 ] && echo "check_layers: HomeKit and the status page use local.h alone, the local model no coordinator"
exit "$fail"
