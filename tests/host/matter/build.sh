#!/bin/bash
# build.sh <out>: the Matter stack as a program on a tap interface (tap.c), and what plays its record again.
set -e
cd "$(dirname "$0")"
R=../../..
L=$R/vendor/lwip/src
M=$R/vendor/mbedtls
O=$1
mkdir -p "$O"
for p in tap replay; do
gcc -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -Wall -Wextra -Wno-address \
    -Wno-unused-parameter -DHOMEKIT=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=0 -DSERVER_MODE_NONE=1 \
    -DSERVER_MODE_TADO=0 -DMATTER=1 -DBRIDGE_COORDINATOR=1 -DMBEDTLS_CONFIG_FILE='"node_mbedtls_config.h"' \
    -I. -I$R/bridge -I$R/bridge/include -I$R/src -I$R/src/matter -I$R/matter/include -I$L/include -I$M/include \
    $p.c node.c home.c $R/bridge/model/{zone,device}.c $R/src/matter/matter_lwip.c $R/matter/*.c \
    $L/core/{init,def,inet_chksum,ip,mem,memp,netif,pbuf,stats,sys,tcp,tcp_in,tcp_out,timeouts,udp,dns}.c \
    $L/core/ipv4/{acd,dhcp,etharp,icmp,ip4,ip4_addr}.c $L/core/ipv6/{ethip6,icmp6,inet6,ip6,ip6_addr,mld6,nd6}.c \
    $L/netif/ethernet.c \
    $M/library/{aes,asn1parse,asn1write,bignum,bignum_core,bignum_mod,bignum_mod_raw,ccm,cipher,cipher_wrap,constant_time,ecdh,ecdsa,ecp,ecp_curves,ecp_curves_new,gcm,hkdf,md,oid,pkcs5,platform,platform_util,sha1,sha256,ctr_drbg}.c \
    -o "$O/$p" &
done
wait
