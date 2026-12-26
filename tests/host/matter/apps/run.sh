#!/bin/bash
# run.sh <folder of setup.sh> all | <run>...: Matter against real controllers, in a virtual machine,
# one run after the other. The README beside this folder says what each run is for.
#
# It builds the programs from this checkout first. What a run leaves is in <folder>/out/<run>: pair.txt
# (each check, with the seconds), node.txt (the bridge), server.txt, net.pcap and record, for
# ../replay.c. A run is ok if its script came to the end and found nothing MISSING or WRONG.
set -eu
W=$(cd "$1" && pwd)
shift
H=$(cd "$(dirname "$0")" && pwd)
RUNS="devices_sdk groups devices_ha full_home five_apps five_weeks page schedules"
[ $# -gt 0 ] || { echo "runs: all, or $RUNS"; exit 2; }
[ "$1" = all ] && set -- $RUNS
for run; do
    case " $RUNS " in *" $run "*) ;; *) echo "no run $run: $RUNS"; exit 2 ;; esac
done
bash "$H/../build.sh" "$W/bin"
failed=0
for run; do
    O=$W/out/$run
    mkdir -p "$O"
    find "$O" -maxdepth 1 -type f -delete # what node compiled stays, in cc/
    cat > "$O/start.sh" << EOF
export W='$W' H='$H' PATH='$PATH' NODE_PATH='$(npm root -g)'
export PLAYWRIGHT_BROWSERS_PATH='${PLAYWRIGHT_BROWSERS_PATH:-}'
[ -n "\$PLAYWRIGHT_BROWSERS_PATH" ] || unset PLAYWRIGHT_BROWSERS_PATH
. '$H/guest.sh' $run
EOF
    from=$(date +%s)
    timeout 900 qemu-system-x86_64 -accel tcg,thread=multi,tb-size=1024 -cpu max -smp 4 -m 4096 -nographic \
        -no-reboot -net none -kernel "$W/vm/vmlinuz" -initrd "$W/vm/initrd.gz" \
        -append "console=ttyS0 quiet mitigations=off tsc=reliable panic=1" \
        -fsdev local,id=h,path=/,security_model=none,readonly=on,multidevs=remap \
        -device virtio-9p-pci,fsdev=h,mount_tag=host -fsdev local,id=o,path="$O",security_model=none \
        -device virtio-9p-pci,fsdev=o,mount_tag=out -object rng-random,id=r,filename=/dev/urandom \
        -device virtio-rng-pci,rng=r > "$O/vm.log" 2>&1 < /dev/null || true
    P=$O/pair.txt
    touch "$P"
    good=$(grep -acE '^## [0-9.]+ OK ' "$P") || true
    bad=$(grep -acE '^## [0-9.]+ (MISSING|WRONG|FAILED)|NO SERVER' "$P") || true
    if [ "$bad" = 0 ] && grep -aqE '^## [0-9.]+ ALL DONE' "$P"; then
        what=ok
    else
        what=FAIL
        failed=1
    fi
    echo "$what $run: $good checks ok, $bad not, $(($(date +%s) - from)) s"
    [ $what = ok ] || grep -aE '^## [0-9.]+ (MISSING|WRONG|FAILED)|NO SERVER' "$P" | cut -c1-200 | head -5 || true
done
exit $failed
