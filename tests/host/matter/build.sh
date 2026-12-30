#!/bin/bash
# build.sh <out>: the Matter stack as a program on a tap interface (tap.c), what plays its record again, and
# the config page over it for a browser (../config_serve.c).
set -e
cd "$(dirname "$0")"
R=../../..
L=$R/vendor/lwip/src
M=$R/vendor/mbedtls
O=$1
mkdir -p "$O"
B=$R/bridge
sh $B/config/config_html.sh | gzip -9nc > "$O/config.html.gz" # for config_html.S
HOME_OF_ITS_OWN="node.c home.c $B/command.c $B/model/zone.c $B/model/device.c
    $B/coordinator/schedule.c $B/coordinator/manual.c $B/coordinator/time_zone.c
    $B/storage/schedule_store.c $B/storage/flash_pair.c $B/storage/flash_wipe.c"
FRAMEWORK="-DOWNER_ADDS=0 -Wno-unused-function -I.. ../board_sha256.c node.c $B/config/*.[cS] $B/messaging/exchange.c $B/model/device.c $B/model/zone.c $B/model/system.c
    $B/storage/snapshot.c $B/bridge.c $B/command.c $B/status/status_page.c $B/core/coap.c $B/coordinator/schedule.c $B/coordinator/manual.c
    $B/coordinator/time_zone.c $B/storage/flash_pair.c $B/storage/flash_wipe.c $B/storage/schedule_store.c $B/bridge_configure.c
    $B/coordinator/zone_config.c $B/coordinator/utc_clock.c"
pids=
for p in tap replay config_serve; do
case $p in config_serve) with="../$p.c $FRAMEWORK";; *) with="$p.c $HOME_OF_ITS_OWN";; esac
gcc -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -Wall -Wextra -Wno-address \
    -Wno-unused-parameter -DHOMEKIT=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=0 -DSERVER_MODE_NONE=1 \
    -DSERVER_MODE_TADO=0 -DMATTER=1 -DBRIDGE_COORDINATOR=1 -DBRIDGE_SEND=1 -DMBEDTLS_CONFIG_FILE='"node_mbedtls_config.h"' \
    -I. -I"$O" -I$R/bridge -I$R/bridge/include -I$R/src -I$R/src/matter -I$R/matter/include -I$L/include -I$M/include \
    $with $R/src/matter/matter_lwip.c $R/matter/*.c \
    $L/core/{init,def,inet_chksum,ip,mem,memp,netif,pbuf,stats,sys,tcp,tcp_in,tcp_out,timeouts,udp,dns}.c \
    $L/core/ipv4/{acd,dhcp,etharp,icmp,ip4,ip4_addr}.c $L/core/ipv6/{ethip6,icmp6,inet6,ip6,ip6_addr,mld6,nd6}.c \
    $L/netif/ethernet.c \
    $M/library/{aes,asn1parse,asn1write,bignum,bignum_core,bignum_mod,bignum_mod_raw,ccm,cipher,cipher_wrap,constant_time,ecdh,ecdsa,ecp,ecp_curves,ecp_curves_new,gcm,hkdf,md,oid,pkcs5,platform,platform_util,sha1,sha256,ctr_drbg}.c \
    -o "$O/$p" &
pids="$pids $!"
done
for pid in $pids; do wait "$pid"; done # and fails if one of them did
