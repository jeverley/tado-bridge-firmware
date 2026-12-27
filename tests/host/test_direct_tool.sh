#!/usr/bin/env bash
# Whole updates with no server: the real tool (tools/update/upload.py direct)
# against the bridge's own code on a local port (test_coord_update --serve),
# with the flash and bootloader models. A good image is kept; one with
# another key, one that crashes and an unsigned try are not.
# Usage: test_direct_tool.sh <test_coord_update program> <scratch dir>
set -euo pipefail
PROG="$(realpath "$1")"
T="$2"
TOOL="$(dirname "$0")/../../tools/update/upload.py"
rm -rf "$T"
mkdir -p "$T"
fails=0
checks=0
ok() { checks=$((checks + 1)); }
bad() { checks=$((checks + 1)); fails=$((fails + 1)); echo "FAIL test_direct_tool: $*"; }
expect() { if eval "$1"; then ok; else bad "$1"; fi; }
up() { python3 -I "$TOOL" "$@"; }

# RFC 6979 A.2.5: the tool's own signatures.
expect "python3 - '$TOOL' <<'PY'
import importlib.util, sys
s = importlib.util.spec_from_file_location('upload', sys.argv[1])
u = importlib.util.module_from_spec(s)
sys.dont_write_bytecode = True
s.loader.exec_module(u)
h = bytes.fromhex
a = h('c9afa9d845ba75166b5c215767b1d6934e50c3db36e89b127b8a622b120f6721')
assert u.ecdsa(a) == h('60fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb6'
                       '7903fe1008b8bc99a41ae9e95628bc64f2f1b20c2d7e9f5177a3c294d4462299')
assert u.ecdsa(a, b'sample') == h(
    'efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716'
    'f7cb1c942d657c41d436c7a1b6e29f65f3e900dbb9aff4064dc4ab2f843acda8')
assert u.ecdsa(a, b'test') == h(
    'f1abb023518351cd71d881567b1ea663ed3efcf6c5132b354f28d3b0b7d38367'
    '019f4113742a2b14bd25926b49c649155f267e60d3814b4c0cc84250e46f0083')
PY"

# The key: made once, readable by its owner alone, never replaced.
expect "up keygen --key '$T/k1' >'$T/k1.txt'"
PUB=$(sed -n 's/^UPDATE_KEY=//p' "$T/k1.txt")
expect "[[ $PUB =~ ^[0-9a-f]{128}\$ && \$(stat -c %a '$T/k1') == 600 ]]"
expect "up keygen --key '$T/k1' | grep -q 'UPDATE_KEY=$PUB'"
expect "up keygen --key '$T/k2' >'$T/k2.txt'"
PUB2=$(sed -n 's/^UPDATE_KEY=//p' "$T/k2.txt")
expect "[[ $PUB2 != $PUB ]]"
# What the build asks of an UPDATE_KEY: one wrong digit is found.
expect "up check-key $PUB && up check-key $PUB2"
expect "! up check-key ${PUB:0:127}$([[ ${PUB: -1} == 0 ]] && echo 1 || echo 0) 2>/dev/null"
expect "! up check-key ${PUB:0:126} 2>/dev/null"
expect "! up check-key $(printf '00%.0s' {1..64}) 2>/dev/null"
# The curve's own point, a real key whose private half everyone knows.
printf '%064x\n' 1 >"$T/one" && chmod 600 "$T/one"
ONE=$(up keygen --key "$T/one" | sed -n 's/^UPDATE_KEY=//p')
expect "[[ ${#ONE} == 128 ]]"
expect "! up check-key $ONE 2>/dev/null"

# image FILE SEED KEY [CRASH]: the key as bytes for the model and as text for
# the tool, as an image holds it.
image() {
    "$PROG" --write-image "$1" "$2" 40000
    python3 -I - "$@" <<'PY'
import sys
b = bytearray(open(sys.argv[1], "rb").read())
b[0x400:0x440] = bytes.fromhex(sys.argv[3])
b[0x440:0x445] = sys.argv[4].encode() if len(sys.argv) > 4 else b"start"
b[0x500:0x580] = sys.argv[3].encode()
open(sys.argv[1], "wb").write(b)
PY
}
image "$T/a.bin" 1 "$PUB"
image "$T/b.bin" 2 "$PUB"
image "$T/other.bin" 3 "$PUB2"
image "$T/crash.bin" 4 "$PUB" CRASH

# bridge NAME SPEED: started again each time it restarts, until killed.
bridge() {
    ( trap 'kill $! 2>/dev/null; exit 0' TERM
      while :; do
          "$PROG" --serve "$T/a.bin" "$T/$1.port" "$2" >>"$T/$1.bridge" 2>&1 &
          rc=0; wait $! || rc=$?
          [[ $rc == 10 ]] || { echo "bridge ended: $rc" >>"$T/$1.bridge"; exit 1; }
      done ) &
    eval "PID_$1=$!"
    for _ in $(seq 100); do [[ -s $T/$1.port ]] && break; sleep 0.1; done
    eval "PORT_$1=$(cat "$T/$1.port")"
}
trap 'kill $(jobs -p) 2>/dev/null || true' EXIT
direct() { up direct --key "$T/k1" --port "$1" --poll-s 0.2 --watch-s 50 "${@:2}" 127.0.0.1; }

bridge good 30
bridge other 300
bridge crash 30

# Refused before anything is written: the wrong key, an image with another
# key without --other-key, and a server that is no bridge.
expect "! up direct-status --key '$T/k2' --port $PORT_good 127.0.0.1 2>'$T/e1'"
expect "grep -q 'signature does not match' '$T/e1'"
expect "! direct $PORT_good '$T/other.bin' 2>'$T/e2'"
expect "grep -q 'not built with this key' '$T/e2'"
expect "up direct-status --key '$T/k1' --port $PORT_good 127.0.0.1 | grep -q ' boot none .* xfer idle'"

# Side by side: the good one kept; the crashing one back out after its
# starts; the one with another key back out after its time on trial.
direct "$PORT_good" "$T/b.bin" >"$T/good.txt" 2>&1 & g=$!
direct "$PORT_crash" "$T/crash.bin" >"$T/crash.txt" 2>&1 & c=$!
direct "$PORT_other" --other-key "$T/other.bin" >"$T/other.txt" 2>&1 & o=$!
if wait $g; then ok; else bad "good image: $(cat "$T/good.txt")"; fi
expect "grep -q '^kept: ' '$T/good.txt'"
if wait $c; then bad "a crashing image was kept"; else ok; fi
expect "grep -q 'not kept: .* boot rolled_back ' '$T/crash.txt'"
if wait $o; then ok; else bad "other key: $(cat "$T/other.txt")"; fi
for _ in $(seq 200); do
    grep -q 'boot state rolled_back' "$T/other.bridge" && break
    sleep 0.1
done
expect "up direct-status --key '$T/k1' --port $PORT_other 127.0.0.1 | grep -q ' boot rolled_back '"
expect "[[ \$(grep -c 'not confirmed within 10 min' '$T/other.bridge') == 3 ]]"
# And the kept one takes the next update; the script is stopped once the
# image is sent, and --watch-only takes over.
python3 -I "$TOOL" direct --key "$T/k1" --port "$PORT_good" --poll-s 60 "$T/a.bin" 127.0.0.1 \
    >"$T/again.txt" 2>&1 & a=$!
for _ in $(seq 100); do
    [[ $(grep -c 'boot state testing' "$T/good.bridge") == 2 ]] && break
    sleep 0.1
done
kill $a
wait $a 2>/dev/null || true
expect "direct $PORT_good --watch-only '$T/a.bin' >'$T/watch.txt' 2>&1"
expect "grep -q '^kept: ' '$T/watch.txt' && ! grep -q '^  block' '$T/watch.txt'"
expect "! grep -q 'bridge ended\\|FAIL\\|ERROR' '$T'/*.bridge"
for p in $PID_good $PID_other $PID_crash; do kill "$p" 2>/dev/null || true; done

echo "test_direct_tool: $checks checks, $fails failed"
[[ $fails == 0 ]]
