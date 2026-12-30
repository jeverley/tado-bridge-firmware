#!/bin/bash
# Builds test_matter_random.c for libFuzzer, which looks for new paths by itself:
#   make -C tests/host && bash tests/host/matter/fuzz.sh <folder>
#   mkdir corpus seeds; SEEDS=seeds <folder>/fuzz -runs=0 corpus
#   ASAN_OPTIONS=detect_leaks=0 <folder>/fuzz -max_len=4000 -max_total_time=900 corpus seeds
# It needs clang with its compiler-rt, and the objects that the tests have built.
set -eu
O=$(mkdir -p "$1" && cd "$1" && pwd)
cd "$(dirname "$0")/.."
flags=(-std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DMATTER=1
    -DBRIDGE_COORDINATOR=1 -DBRIDGE_SEND=1 -I../../bridge/include -I../../bridge -I. -I../../src -I../../matter
    -I../../matter/include -I../../vendor/mbedtls/include
    '-DMBEDTLS_CONFIG_FILE="tado_mbedtls_config.h"' -Wno-everything)
for f in ../../matter/*.c; do
    clang "${flags[@]}" -fsanitize=fuzzer-no-link -c "$f" -o "$O/$(basename "$f" .c).s.o"
done
ld -r -o "$O/stack.O" "$O"/*.s.o
# The test puts the stack's memory back before each input, so it is in two sections of its
# own. clang makes one for each variable.
objdump -h "$O/stack.O" | awk '
    $2 ~ /^\.bss/ { print "--rename-section " $2 "=mt_zero,alloc,load,data,contents" }
    $2 ~ /^\.data(\.|$)/ && $2 !~ /^\.data\.rel\.ro/ { print "--rename-section " $2 "=mt_data" }
' | sort -u > "$O/sections"
# shellcheck disable=SC2046
objcopy $(cat "$O/sections") "$O/stack.O"
clang "${flags[@]}" -fsanitize=fuzzer -DLIBFUZZER test_matter_random.c matter/home.c \
    ../../bridge/model/{zone,device}.c ../../bridge/coordinator/{schedule,manual,time_zone}.c ../../bridge/command.c \
    ../../bridge/storage/{schedule_store,flash_pair,flash_wipe}.c "$O/stack.O" \
    $(ls ../../build/host-tests-psa/matter/*.o | grep -v stack.o) -o "$O/fuzz"
