#!/bin/bash
# run.sh <folder of setup.sh> all | <run>...: Matter against real controllers, each run with a Linux of
# its own, as many side by side as there are processors (JOBS=1: one after the other). The README beside
# this folder says what each run is for.
#
# It builds the programs from this checkout first. What a run leaves is in <folder>/out/<run>: pair.txt
# (each check, with the seconds), node.txt (the bridge), server.txt, net.pcap and record, for
# ../replay.c. A run is ok if its script came to the end and found nothing MISSING or WRONG.
set -eu
W=$(cd "$1" && pwd)
shift
H=$(cd "$(dirname "$0")" && pwd)
# The longest first, so that it is not left alone at the end.
RUNS="five_apps pairing schedules devices_ha devices_sdk page groups five_weeks full_home"
[ $# -gt 0 ] || { echo "runs: all, or $RUNS"; exit 2; }
[ "$1" = all ] && set -- $RUNS
for run; do
    case " $RUNS " in *" $run "*) ;; *) echo "no run $run: $RUNS"; exit 2 ;; esac
done
bash "$H/../build.sh" "$W/bin"
one() { # <run>
    local run=$1 O=$W/out/$1 P=$W/out/$1/pair.txt from good bad what=FAIL
    mkdir -p "$O"
    find "$O" -maxdepth 1 -type f -delete # what node compiled stays, in cc/
    cat > "$O/start.sh" << EOF
export W='$W' H='$H' PATH='$PATH' NODE_PATH='$(npm root -g)'
export PLAYWRIGHT_BROWSERS_PATH='${PLAYWRIGHT_BROWSERS_PATH:-}'
[ -n "\$PLAYWRIGHT_BROWSERS_PATH" ] || unset PLAYWRIGHT_BROWSERS_PATH
. '$H/guest.sh' $run
EOF
    from=$(date +%s)
    # Its 3 GB are a limit: it takes what the run needs.
    timeout 900 "$W/vm/linux" mem=3G root=/dev/root rootfstype=hostfs rootflags=/ ro init="$H/init" \
        OUT="$O" uml_dir="$O/uml" con=null con0=null,fd:1 quiet panic=1 > "$O/vm.log" 2>&1 < /dev/null || true
    touch "$P"
    good=$(grep -acE '^## [0-9.]+ OK ' "$P") || true
    bad=$(grep -acE '^## [0-9.]+ (MISSING|WRONG|FAILED)|NO SERVER' "$P") || true
    if [ "$bad" = 0 ] && grep -aqE '^## [0-9.]+ ALL DONE' "$P"; then what=ok; fi
    echo "$what $run: $good checks ok, $bad not, $(($(date +%s) - from)) s"
    echo $what > "$O/result"
    [ $what = ok ] || grep -aE '^## [0-9.]+ (MISSING|WRONG|FAILED)|NO SERVER' "$P" | cut -c1-200 | head -5 || true
}
places=${JOBS:-$(nproc)}
for run; do
    if [ "$places" = 0 ]; then
        wait -n || true
        places=1
    fi
    one "$run" &
    places=$((places - 1))
done
wait
for run; do
    [ "$(cat "$W/out/$run/result")" = ok ] || exit 1
done
