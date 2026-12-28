#!/usr/bin/env bash
# Host test of the radio's build options, at the three layers that check them (the
# C headers, the Makefile and CMake): the channel of a new network
# (RADIO_NET_CHANNEL, src/txgate.h), 26 by default and 10 to 27, the channels the
# limits on time on air are made for; the access mode (RADIO_PSA) and the Frame
# Pending follow-ups (RADIO_FP_COALESCE), both on by default on every channel.
# Nothing here builds an image: the compiler runs -fsyntax-only, make runs
# -n on `clean`, and CMake stops before project() for a refused value.
# Usage: test_channel_build.sh <scratch dir>
set -euo pipefail
T="$1"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
CC="${CC:-gcc}"
rm -rf "$T"
mkdir -p "$T"
fails=0
checks=0
ok() { checks=$((checks + 1)); }
bad() { checks=$((checks + 1)); fails=$((fails + 1)); echo "FAIL test_channel_build: $*"; }

# cc <expect: pass|fail> <grep pattern or ""> <file> <defines...>
cc() {
    local want="$1" pat="$2" file="$3"
    shift 3
    local rc=0
    "$CC" -std=c11 -fsyntax-only -Wall -Wextra -Werror -Wundef -I"$ROOT/src" \
        -I"$ROOT/tests/host" -I"$ROOT/vendor/mbedtls/include" \
        -DMBEDTLS_CONFIG_FILE='"mbedtls_host_config.h"' -DRADIO_TX_ALLOWED=1 \
        "$@" "$ROOT/src/$file" >"$T/cc.txt" 2>&1 || rc=$?
    if [[ $want == pass && $rc == 0 ]] || [[ $want == fail && $rc != 0 ]]; then
        if [[ -n $pat ]] && ! grep -q -- "$pat" "$T/cc.txt"; then
            bad "cc $file $*: no '$pat' in: $(head -c 400 "$T/cc.txt")"
        else
            ok
        fi
    else
        bad "cc $file $*: expected $want, rc $rc: $(head -c 400 "$T/cc.txt")"
    fi
}

# The gate itself, and the store (also compiled into the bootloader).
for f in txgate.c store.c; do
    for ch in 10 16 26 27; do
        cc pass "" "$f" -DRADIO_NET_CHANNEL=$ch
    done
    for ch in 9 28 50; do
        cc fail "must be 10-27" "$f" -DRADIO_NET_CHANNEL=$ch
    done
    cc fail "RADIO_NET_CHANNEL comes from the build" "$f"
done

# Polite spectrum access (src/psa.h, #80) and Frame Pending coalescing (src/csl.h,
# #76): a source that includes them needs the definitions.
cc pass "" airtime.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=0
cc pass "" airtime.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=1
cc fail "RADIO_PSA comes from the build" airtime.c -DRADIO_NET_CHANNEL=26
cc fail "RADIO_PSA must be 0 or 1" airtime.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=2
cc pass "" csl.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=1 -DRADIO_FP_COALESCE=0
cc pass "" csl.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=1 -DRADIO_FP_COALESCE=1
cc pass "" csl.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=0 -DRADIO_FP_COALESCE=1
cc fail "RADIO_FP_COALESCE comes from the build" csl.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=1
cc fail "RADIO_FP_COALESCE must be 0 or 1" csl.c -DRADIO_NET_CHANNEL=26 -DRADIO_PSA=1 -DRADIO_FP_COALESCE=2

# The Makefile. Without the caller's make variables (`make test RADIO_PSA=1`
# passes its own down, in MAKEFLAGS and the environment): each check names what
# it builds.
run_make() {
    env -u MAKEFLAGS -u MFLAGS -u MAKELEVEL -u RADIO_PSA -u RADIO_NET_CHANNEL -u RADIO_FP_COALESCE \
        make --no-print-directory -C "$ROOT" clean BUILD_DIR="$T/build" "$@" >"$T/mk.txt" 2>&1
}
mkbad() { # <pattern> <variables>: refused at parse time, before anything runs
    local pat="$1"
    shift
    if ! run_make -n "$@" && grep -q -- "$pat" "$T/mk.txt"; then
        ok
    else
        bad "make $*: expected a refusal with '$pat': $(head -c 400 "$T/mk.txt")"
    fi
}
mkbad "RADIO_PSA must be 0 or 1" RADIO_PSA=on
mkbad "RADIO_FP_COALESCE must be 0 or 1" RADIO_FP_COALESCE=on
# What a build would use: the stamp in the build directory's name, read from
# make's database.
mkis() { # <stamp part> <variables>
    local want="$1"
    shift
    if run_make -pn "$@" && grep -q -- "^DEVICE_STAMP := .*-$want-" "$T/mk.txt"; then
        ok
    else
        bad "make $*: expected stamp $want: $(grep -- '^DEVICE_STAMP' "$T/mk.txt" | head -c 400)"
    fi
}
mkis ch26-psa1-fp1
mkis ch16-psa1-fp1 RADIO_NET_CHANNEL=16
mkis ch26-psa0-fp1 RADIO_PSA=0
mkis ch26-psa1-fp0 RADIO_FP_COALESCE=0

# CMake. The configure's "Radio:" lines name what it chose (printed before
# anything later can stop it, so its result does not matter there); a refused
# value stops it before project(), so no toolchain is needed.
run_cmake() {
    rm -rf "$T/cmake"
    cmake -S "$ROOT/cmake" -B "$T/cmake" "$@" >"$T/cm.txt" 2>&1
}
cmis() { # <pattern> <cmake args>
    local pat="$1"
    shift
    run_cmake "$@" || true
    if grep -q -- "$pat" "$T/cm.txt"; then
        ok
    else
        bad "cmake $*: no '$pat' in: $(head -c 600 "$T/cm.txt")"
    fi
}
cmbad() { # <pattern> <cmake args>
    local pat="$1"
    shift
    if ! run_cmake "$@" && grep -q -- "$pat" "$T/cm.txt"; then
        ok
    else
        bad "cmake $*: expected a refusal with '$pat': $(head -c 600 "$T/cm.txt")"
    fi
}
cmis "a new network is on channel 26;"
cmis "a new network is on channel 16;" -DRADIO_NET_CHANNEL=16
cmis "POLITE SPECTRUM ACCESS (RADIO_PSA=ON)"
cmis "(RADIO_PSA=OFF)" -DRADIO_PSA=OFF
cmis "frame pending follow-ups on (RADIO_FP_COALESCE=ON)"
cmis "frame pending follow-ups on (RADIO_FP_COALESCE=ON)" -DRADIO_PSA=OFF
cmis "frame pending follow-ups off (RADIO_FP_COALESCE=OFF)" -DRADIO_FP_COALESCE=OFF
for ch in 9 28 50 016 x; do
    cmbad "must be 10-27" -DRADIO_NET_CHANNEL=$ch
done
cmbad "RADIO_PSA 'maybe' must be ON or OFF" -DRADIO_PSA=maybe
cmbad "RADIO_FP_COALESCE 'maybe' must be ON or OFF" -DRADIO_FP_COALESCE=maybe
rm -rf "$T/cmake"

echo "test_channel_build: $checks checks, $fails failed"
[[ $fails == 0 ]]
