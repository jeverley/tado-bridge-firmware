#!/bin/bash
# measure.sh <out> <record>: the stack and heap that a record of tap.c takes on
# a Cortex-M4, with the compiler's options of the bridge. Needs qemu-system-arm.
set -e
cd "$(dirname "$0")"
R=../../..
L=$R/vendor/lwip/src
M=$R/vendor/mbedtls
mkdir -p "$1"
arm-none-eabi-gcc --specs=nano.specs --specs=rdimon.specs -std=gnu11 -mthumb -mcpu=cortex-m4 -mfloat-abi=hard \
    -mfpu=fpv4-sp-d16 -Os -flto=auto -ffunction-sections -fdata-sections -fno-common -Wl,--gc-sections \
    -nostartfiles -T m4.ld -w -DHOMEKIT=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=0 -DSERVER_MODE_NONE=1 \
    -DSERVER_MODE_TADO=0 -DMATTER=1 -DBRIDGE_COORDINATOR=1 -DMBEDTLS_CONFIG_FILE='"tado_mbedtls_config.h"' \
    -I. -I$R/bridge -I$R/bridge/include -I$R/src -I$R/src/matter -I$R/matter -I$R/matter/include -I$L/include -I$M/include \
    -x assembler <(printf '.section .rodata\n.global record\n.global record_end\nrecord: .incbin "%s"\nrecord_end: .byte 0\n' "$(realpath "$2")") -x none \
    m4_start.c replay_m4.c node.c home.c $R/bridge/model/{zone,device}.c \
    $R/bridge/coordinator/{schedule,time_zone}.c $R/bridge/storage/{schedule_store,flash_pair,flash_wipe}.c \
    $R/src/matter/matter_lwip.c $R/matter/*.c \
    $L/core/{init,def,inet_chksum,ip,mem,memp,netif,pbuf,stats,sys,tcp,tcp_in,tcp_out,timeouts,udp,dns}.c \
    $L/core/ipv4/{acd,dhcp,etharp,icmp,ip4,ip4_addr}.c $L/core/ipv6/{ethip6,icmp6,inet6,ip6,ip6_addr,mld6,nd6}.c \
    $L/netif/ethernet.c \
    $M/library/{aes,asn1parse,asn1write,bignum,bignum_core,bignum_mod,bignum_mod_raw,ccm,cipher,cipher_wrap,constant_time,ecdh,ecdsa,ecp,ecp_curves,ecp_curves_new,gcm,hkdf,md,oid,pkcs5,platform,platform_util,sha1,sha256,ctr_drbg}.c \
    -o "$1/m4.elf"
timeout 100 qemu-system-arm -M mps2-an386 -nographic -monitor none -serial none \
    -semihosting-config enable=on,target=native -kernel "$1/m4.elf"
