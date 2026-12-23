#!/usr/bin/env bash
# Host test: the TLVs of GET d/<IB>/config are only logged, never acted on
# (#59, owner decision 2026-12-09). In particular 0x016a, the stock
# bridge's RF channel, must never reach the radio or its channel (CLAUDE.md
# channel rules, docs/test-bench.md). The code is built so that this is
# structural (src/server/config_get.h "LOG ONLY"); this test pins that structure:
#   1. src/server/config_get.c and src/server/report.c, compiled alone, call nothing but
#      the functions listed below (the CoAP codec, the retransmission
#      schedule, the neighbour table, the C library): no radio, channel,
#      network, storage or task code. Nor do the modules they call (coap.c,
#      joiner_report.c, pair_request.c, members.c) call any radio, channel or network function.
#   2. Only src/server/report.h, src/server/report.c, src/server/config_get.c and src/server/session.c
#      include src/server/config_get.h.
#   3. In src/server/session.c the config's bytes (rep.cfg) are read only by
#      config_get_tlv_line(), and each line it gives goes to LOG() and
#      nowhere else.
# Usage: test_config_isolation.sh <scratch dir>
set -euo pipefail
T="$1"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
CC="${CC:-gcc}"
NM="${NM:-nm}"
rm -rf "$T"
mkdir -p "$T"
fails=0
checks=0
ok() { checks=$((checks + 1)); }
bad() { checks=$((checks + 1)); fails=$((fails + 1)); echo "FAIL test_config_isolation: $*"; }

obj() {
    local c="$ROOT/src/$1.c"
    [[ -f $c ]] || c="$ROOT/src/server/$1.c"
    [[ $1 == coap ]] && c="$ROOT/bridge/messaging/coap.c"
    "$CC" -std=c11 -O1 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -c -I"$ROOT/src" -I"$ROOT/bridge/include" -I"$ROOT/src/boot" \
        -I"$ROOT/tests/host" \
        -I"$ROOT/vendor/mbedtls/include" -DMBEDTLS_CONFIG_FILE='"mbedtls_host_config.h"' \
        -DRADIO_TX_ALLOWED=1 -DRADIO_NET_CHANNEL=16 -DRADIO_ALLOW_CH26=0 \
        -DSERVER_MODE_TADO=0 -DSERVER_MODE_NONE=0 \
        "$c" -o "$T/$1.o"
    "$NM" -u "$T/$1.o" | awk '{print $NF}' | sort -u >"$T/$1.u"
}

# 1. What each module may call. Compiler helpers (stack protector) are
# allowed; anything else not listed fails the test.
LIBC='^(memcpy|memcmp|memset|memmove|strlen|strchr|snprintf|__stack_chk_fail|__stack_chk_guard)$'
declare -A ALLOW=(
    [config_get]='^(coap_begin|coap_option|coap_next_option|coap_block|coap_block1_put)$'
    [report]='^(coap_begin|coap_option|coap_payload|coap_block1_put|tlv_put|config_get_begin|config_get_build|config_get_answer|joiner_report_tx_start|joiner_report_tx_due|joiner_report_tx_match|members_heard_neighbour|members_expire|members_neighbours)$'
)
for m in config_get report; do
    obj "$m"
    while read -r s; do
        [[ -z $s ]] && continue
        if [[ $s =~ $LIBC ]] || [[ $s =~ ${ALLOW[$m]} ]]; then
            ok
        else
            bad "src/server/$m.c calls $s, which is not on its list"
        fi
    done <"$T/$m.u"
done
# The modules they call: no radio, channel, network, storage or task code.
FORBIDDEN='^(radio_|cc110l_|txgate_|csl_|mac_|phy_|link_|network_|store_|etag_|mx25r_|spi1_|pair_(open|close|poll|start|beacon)|x[A-Z]|v[A-Z]|ul[A-Z])'
for m in coap joiner_report pair_request members; do
    obj "$m"
    if grep -E "$FORBIDDEN" "$T/$m.u" >"$T/hit.txt"; then
        bad "$m.c calls $(tr '\n' ' ' <"$T/hit.txt")"
    else
        ok
    fi
done

# 2. Who includes config_get.h.
inc=$(grep -rlE '#include "(server/)?config_get\.h"' "$ROOT"/src 2>/dev/null \
    | sed "s|$ROOT/||" | sort | tr '\n' ' ')
if [[ $inc == "src/server/config_get.c src/server/report.h src/server/session.c " ]]; then
    ok
else
    bad "config_get.h is included by: $inc(want src/server/config_get.c src/server/report.h src/server/session.c)"
fi
# report.h is the way in: who includes it. image_report.c fills struct report_fw.
inc=$(grep -rlE '#include "(server/)?report\.h"' "$ROOT"/src | sed "s|$ROOT/||" | sort | tr '\n' ' ')
if [[ $inc == "src/board/image_report.c src/server/report.c src/server/session.c " ]]; then
    ok
else
    bad "report.h is included by: $inc(want src/board/image_report.c src/server/report.c src/server/session.c)"
fi

# 3. session.c: rep.cfg only through config_get_tlv_line(), its lines only to LOG().
uses=$(grep -n 'rep\.cfg\|\.body\b\|config_get_tlv_line' "$ROOT/src/server/session.c" || true)
if [[ $(printf '%s\n' "$uses" | grep -c .) == 1 ]] \
    && printf '%s\n' "$uses" | grep -q 'while (config_get_tlv_line(&rep.cfg, &pos, tlv_text, sizeof tlv_text)) {'; then
    ok
else
    bad "src/server/session.c reads the config other than by one config_get_tlv_line() loop: $uses"
fi
n=$(grep -n 'while (config_get_tlv_line(&rep.cfg' "$ROOT/src/server/session.c" | cut -d: -f1)
body=$(sed -n "$((n + 1)),$((n + 2))p" "$ROOT/src/server/session.c" | tr -s ' ')
if [[ $body == ' LOG("session: config TLV %s", tlv_text);'$'\n'' }' ]]; then
    ok
else
    bad "the config_get_tlv_line() loop in src/server/session.c does more than LOG(): $body"
fi
if [[ $(grep -o '\btlv_text\b' "$ROOT/src/server/session.c" | wc -l) == 4 ]]; then
    ok # declared, filled (twice on the loop's line), logged: nothing else reads it
else
    bad "src/server/session.c uses tlv_text elsewhere: $(grep -n '\btlv_text\b' "$ROOT/src/server/session.c" | tr '\n' ' ')"
fi

echo "test_config_isolation: $checks checks, $fails failed"
[[ $fails == 0 ]]
