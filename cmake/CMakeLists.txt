cmake_minimum_required(VERSION 3.13) # target_link_options

################################################################################
# Customize
if(NOT DEFINED BINARY)
    set(BINARY tado-bridge)
endif()
message("Project name: ${BINARY}")

# Repo root, so __FILE__ is repo-relative (no home path in the binary)
get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(FREERTOS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/FreeRTOS-Kernel")
set(OPENCM3_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/libopencm3")
set(LWIP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/lwip")
set(MBEDTLS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/mbedtls")

# Server mode (P8.1 stage 1, #45; docs/direct-cloud-plan.md, owner decision:
# a build option, no storage format change): `tanoclo` (default), the
# self-hosted server (since #93 from the server record in flash, with
# NET_SERVER_HOST:NET_SERVER_PORT below as the fallback), or `tado`,
# tado's cloud directly: wss://ingress.tado.com:443/hw/v2, values confirmed
# by stage 0 (direct-cloud-plan.md, "Stage 0 result, rerun with the stock
# login"). A tado build needs tado's root CA as SERVER_CA_PEM, checked
# below. Passed to every application source as SERVER_MODE_TADO=0 or 1
# (src/server_mode.h). `none` is no server at all: the bridge runs its
# network itself (docs/coordinator.md, SERVER_MODE_NONE=1), which needs
# BRIDGE_MODEL=1. From the top-level Makefile: `make SERVER_MODE=tado
# SERVER_CA_PEM=<root>` (docs/build.md "Build options").
set(SERVER_MODE "tanoclo" CACHE STRING "Server: tanoclo (default), tado (tado's cloud directly) or none")
set_property(CACHE SERVER_MODE PROPERTY STRINGS tanoclo tado none)
if(SERVER_MODE STREQUAL "tanoclo")
    set(SERVER_MODE_TADO_DEF 0)
    set(SERVER_MODE_NONE_DEF 0)
elseif(SERVER_MODE STREQUAL "tado")
    set(SERVER_MODE_TADO_DEF 1)
    set(SERVER_MODE_NONE_DEF 0)
elseif(SERVER_MODE STREQUAL "none")
    set(SERVER_MODE_TADO_DEF 0)
    set(SERVER_MODE_NONE_DEF 1)
else()
    message(FATAL_ERROR "SERVER_MODE '${SERVER_MODE}' must be tanoclo, tado or none")
endif()

# SERVER_MODE=none: the public time server, asked when the router names none
# (DHCP option 42) or its own does not answer.
set(NTP_SERVER "pool.ntp.org" CACHE STRING "Time server with SERVER_MODE=none")

# SERVER_MODE=none: the owner's public key, 128 hex digits, which signs the
# bridge's updates (src/update_direct/coord_update.h); `upload.py keygen` makes
# it. Without one the image can only be replaced with the debug probe.
set(UPDATE_KEY "" CACHE STRING "Public key for updates with SERVER_MODE=none (128 hex digits)")
string(TOLOWER "${UPDATE_KEY}" UPDATE_KEY_LC)
if(NOT UPDATE_KEY STREQUAL "")
    if(NOT SERVER_MODE_NONE_DEF)
        message(FATAL_ERROR "UPDATE_KEY is only for SERVER_MODE=none: other images are updated through their server")
    endif()
    string(LENGTH "${UPDATE_KEY}" UPDATE_KEY_LEN)
    if(NOT UPDATE_KEY_LEN EQUAL 128 OR NOT UPDATE_KEY_LC MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "UPDATE_KEY must be the 128 hex digits that tools/update/upload.py keygen prints")
    endif()
    # A mistyped key would build an image that takes no update: a wrong
    # digit gives a point off the curve, which this finds.
    find_program(PYTHON3 python3)
    if(NOT PYTHON3)
        message(FATAL_ERROR "UPDATE_KEY needs python3 to check it (tools/update/upload.py check-key)")
    endif()
    execute_process(COMMAND ${PYTHON3} ${CMAKE_CURRENT_LIST_DIR}/../tools/update/upload.py check-key ${UPDATE_KEY_LC}
        RESULT_VARIABLE UPDATE_KEY_RC ERROR_VARIABLE UPDATE_KEY_ERR OUTPUT_QUIET)
    if(NOT UPDATE_KEY_RC EQUAL 0)
        message(FATAL_ERROR "UPDATE_KEY was refused: ${UPDATE_KEY_ERR}")
    endif()
endif()

# Server host name or address the firmware resolves and connects to
# (docs/server-api.md "Transport") when the external flash holds no server
# record (#93, src/server/server_cfg.h; tools/server/provision.sh writes one): a
# fallback for bench builds, as is SERVER_CA_PEM below. A valid record
# replaces host, port and CA. The bench server is 10.42.0.1
# (docs/test-bench.md "Bench network"). The server certificate must carry
# this name or address in its subjectAltName (src/server/tls.c). Fixed in tado
# mode (below), which never reads the record.
set(NET_SERVER_HOST "10.42.0.1" CACHE STRING "tanoclo server host name or IPv4 address")
# tanoclo's TLS WebSocket port (tanoclo/ws-server/lib/config.js:47)
set(NET_SERVER_PORT 988 CACHE STRING "tanoclo WebSocket TLS port")
if(SERVER_MODE_TADO_DEF)
    # The cache values are tanoclo's; tado mode has its own, so a host or
    # port set for tanoclo stops the configure rather than being dropped.
    if(NOT NET_SERVER_HOST STREQUAL "10.42.0.1" OR NOT NET_SERVER_PORT STREQUAL "988")
        message(FATAL_ERROR "SERVER_MODE=tado fixes the server to ingress.tado.com:443; "
            "NET_SERVER_HOST and NET_SERVER_PORT are for tanoclo mode only "
            "(here ${NET_SERVER_HOST}:${NET_SERVER_PORT})")
    endif()
    # Stage 0 [V]: TLS on 443 (988 does not answer), the leaf's
    # subjectAltName is DNS:ingress.tado.com, SNI not needed
    # (docs/server-api.md "Tado cloud, serial-only login (#44)").
    set(NET_SERVER_HOST "ingress.tado.com")
    set(NET_SERVER_PORT 443)
    message("Server: tado cloud directly, wss://${NET_SERVER_HOST}:${NET_SERVER_PORT}/hw/v2 (SERVER_MODE=tado)")
elseif(SERVER_MODE_NONE_DEF)
    message("Server: none, the bridge answers its devices itself; time from ${NTP_SERVER} (SERVER_MODE=none)")
    if(UPDATE_KEY STREQUAL "")
        message(WARNING "no UPDATE_KEY: this image takes no update over the network, only the debug probe can replace it")
    endif()
else()
    message("Server: tanoclo, from the server record in flash; without one ${NET_SERVER_HOST}:${NET_SERVER_PORT} (SERVER_MODE=tanoclo)")
endif()
# The image descriptor's fw_version (src/image_desc.c, #24): informational,
# carried into the update slot header and shown by tools/update/upload.py;
# two builds that differ only in it are two images with two ids. From the
# top-level Makefile: `make FW_VERSION=n`.
set(FW_VERSION 0 CACHE STRING "Firmware version in the image descriptor (u32)")
if(NOT FW_VERSION MATCHES "^[0-9]+$" OR FW_VERSION GREATER 4294967295)
    message(FATAL_ERROR "FW_VERSION must be a number 0..4294967295, not '${FW_VERSION}'")
endif()

################################################################################
# Radio transmitter (owner decision 2026-11-17, docs/README.md "Project
# decisions"): ON by default, so the committed build transmits on the test
# channel, within the transmit gate (src/txgate.h), the airtime budget and
# the PATABLE cap (src/cc110l.c). OFF builds a receive-only image: the
# transmit functions refuse and STX, SFTX and the TX FIFO panic. Passed to
# every source as RADIO_TX_ALLOWED=1 or 0; src/cc110l.h stops a build
# without it. From the top-level Makefile: `make RADIO_TX_ALLOWED=0`.
option(RADIO_TX_ALLOWED "Build the radio transmitter in (test channel only); OFF for a receive-only image" ON)
string(TOUPPER "${RADIO_TX_ALLOWED}" tx_allowed)
if(tx_allowed MATCHES "^(1|ON|TRUE|YES)$")
    set(RADIO_TX_ALLOWED_DEF 1)
    message("Radio: transmitter ON (RADIO_TX_ALLOWED=1, test channel only)")
elseif(tx_allowed MATCHES "^(0|OFF|FALSE|NO)$")
    set(RADIO_TX_ALLOWED_DEF 0)
    message("Radio: receive-only build (RADIO_TX_ALLOWED=0)")
else()
    message(FATAL_ERROR "RADIO_TX_ALLOWED '${RADIO_TX_ALLOWED}' must be ON or OFF (1 or 0)")
endif()

################################################################################
# Network channel (stage P7.1, docs/prototype-plan.md; src/txgate.h): the
# one channel the image receives and transmits on, and the only one its
# network record may hold. Default 16, the test channel (owner decision
# 2026-11-17). It must be at least 5 channels from the protected channel 26
# (docs/test-bench.md rule 2), or 26 itself with the second opt-in
# RADIO_ALLOW_CH26=ON, so that no one-word slip builds a channel-26 image.
# Channel 26 stays under the hard rule of CLAUDE.md; its P7.1 exception
# (owner, 2026-11-20) allows a transmitter there only in an image built with
# this opt-in, with a fw-reviewer "safe to flash" verdict for it, under the
# abort rules of docs/bench-radio.md "P7.1 channel 26, plan". Checked again
# in src/txgate.h. From the top-level
# Makefile: `make RADIO_NET_CHANNEL=n` (and RADIO_ALLOW_CH26=1 for 26).
# Before project(), so a refused value stops the configure at once.
set(RADIO_NET_CHANNEL 16 CACHE STRING "Network channel 0-49 (default 16, the test channel)")
option(RADIO_ALLOW_CH26 "Allow RADIO_NET_CHANNEL 26, the protected channel (stage P7.1 only)" OFF)
string(TOUPPER "${RADIO_ALLOW_CH26}" allow26)
if(allow26 MATCHES "^(1|ON|TRUE|YES)$")
    set(RADIO_ALLOW_CH26_DEF 1)
elseif(allow26 MATCHES "^(0|OFF|FALSE|NO)$")
    set(RADIO_ALLOW_CH26_DEF 0)
else()
    message(FATAL_ERROR "RADIO_ALLOW_CH26 '${RADIO_ALLOW_CH26}' must be ON or OFF (1 or 0)")
endif()
if(NOT RADIO_NET_CHANNEL MATCHES "^(0|[1-9][0-9]?)$" OR RADIO_NET_CHANNEL GREATER 49)
    message(FATAL_ERROR "RADIO_NET_CHANNEL must be a channel of the plan, 0-49, not '${RADIO_NET_CHANNEL}'")
endif()
if(RADIO_NET_CHANNEL EQUAL 26)
    if(NOT RADIO_ALLOW_CH26_DEF)
        message(FATAL_ERROR "RADIO_NET_CHANNEL=26 is the protected channel, the owner's stock "
            "tado network (CLAUDE.md hard rule, docs/test-bench.md \"The other tado network\"). "
            "Only its P7.1 exception allows a transmitter there: an image built with "
            "RADIO_ALLOW_CH26=ON as well, a fw-reviewer \"safe to flash\" verdict for it, and "
            "the abort rules of docs/bench-radio.md \"P7.1 channel 26, plan\".")
    endif()
    message("Radio: network channel 26, THE PROTECTED CHANNEL (RADIO_ALLOW_CH26=ON, stage P7.1)")
else()
    if(RADIO_ALLOW_CH26_DEF)
        message(FATAL_ERROR "RADIO_ALLOW_CH26=ON is for RADIO_NET_CHANNEL=26 only, not ${RADIO_NET_CHANNEL}")
    endif()
    math(EXPR ch_dist "${RADIO_NET_CHANNEL} - 26")
    if(ch_dist GREATER -5 AND ch_dist LESS 5)
        message(FATAL_ERROR "RADIO_NET_CHANNEL ${RADIO_NET_CHANNEL} is within 5 channels (1 MHz) of "
            "the protected channel 26 (docs/test-bench.md rule 2)")
    endif()
    message("Radio: network channel ${RADIO_NET_CHANNEL}")
endif()

################################################################################
# Radio access mode (stage S4, #80; docs/polite-access-plan.md, src/psa.h):
# ON builds polite spectrum access, 90 s per hour with Toff 100 ms, Ton 1 s,
# trains charged by span and a listen before the Enhanced ACK; OFF keeps the
# 1 % duty cycle, 30 s per hour. ON by default (owner decision 2026-12-16,
# #87), but OFF by default in a channel-26 build, and an explicit ON there is
# refused (CLAUDE.md hard rules; checked again in src/psa.h). Passed to every
# application source as RADIO_PSA=0 or 1. From the top-level Makefile:
# `make RADIO_PSA=0`.
if(RADIO_NET_CHANNEL EQUAL 26)
    set(radio_psa_default OFF)
else()
    set(radio_psa_default ON)
endif()
option(RADIO_PSA "Polite spectrum access (90 s/h, Toff, Ton, ACK listen) instead of the 1 % duty cycle" ${radio_psa_default})
string(TOUPPER "${RADIO_PSA}" psa_on)
if(psa_on MATCHES "^(1|ON|TRUE|YES)$")
    set(RADIO_PSA_DEF 1)
elseif(psa_on MATCHES "^(0|OFF|FALSE|NO)$")
    set(RADIO_PSA_DEF 0)
else()
    message(FATAL_ERROR "RADIO_PSA '${RADIO_PSA}' must be ON or OFF (1 or 0)")
endif()
if(RADIO_PSA_DEF AND RADIO_NET_CHANNEL EQUAL 26)
    message(FATAL_ERROR "RADIO_PSA=ON is not for a channel-26 build: the protected channel's rules do not change (CLAUDE.md hard rules)")
endif()
if(RADIO_PSA_DEF)
    message("Radio: POLITE SPECTRUM ACCESS (RADIO_PSA=ON): 90 s per hour, Toff 100 ms, Ton 1 s, listen before the Enhanced ACK")
else()
    message("Radio: 1 % duty cycle, 30 s per hour (RADIO_PSA=OFF)")
endif()

################################################################################
# Frame Pending follow-ups (#76, stage S3-5; docs/frame-pending-trial.md,
# docs/polite-access-plan.md C4, src/csl.h): ON sends a device's next queued
# frame right after its Enhanced ACK to a frame with Frame Pending, without a
# wake-up train; OFF sends every frame behind a train. ON by default (owner
# decision 2026-12-19, #76), but OFF by default in a channel-26 build, and an
# explicit ON there is refused (CLAUDE.md hard rules; checked again in
# src/csl.h). Passed to every application source as RADIO_FP_COALESCE=0 or 1.
# From the top-level Makefile: `make RADIO_FP_COALESCE=0`.
if(RADIO_NET_CHANNEL EQUAL 26)
    set(radio_fp_default OFF)
else()
    set(radio_fp_default ON)
endif()
option(RADIO_FP_COALESCE "Frame Pending follow-ups: a device's next frame without a train" ${radio_fp_default})
string(TOUPPER "${RADIO_FP_COALESCE}" fp_on)
if(fp_on MATCHES "^(1|ON|TRUE|YES)$")
    set(RADIO_FP_COALESCE_DEF 1)
elseif(fp_on MATCHES "^(0|OFF|FALSE|NO)$")
    set(RADIO_FP_COALESCE_DEF 0)
else()
    message(FATAL_ERROR "RADIO_FP_COALESCE '${RADIO_FP_COALESCE}' must be ON or OFF (1 or 0)")
endif()
if(RADIO_FP_COALESCE_DEF AND RADIO_NET_CHANNEL EQUAL 26)
    message(FATAL_ERROR "RADIO_FP_COALESCE=ON is not for a channel-26 build: the protected channel's behaviour does not change (CLAUDE.md hard rules)")
endif()
if(RADIO_FP_COALESCE_DEF)
    message("Radio: frame pending follow-ups on (RADIO_FP_COALESCE=ON)")
else()
    message("Radio: frame pending follow-ups off (RADIO_FP_COALESCE=OFF)")
endif()

################################################################################
# Provisioning (#15): the trust anchor for the server certificate and the
# pairing target. Since #93 the tanoclo trust anchor is the server record's
# CA (tools/server/provision.sh); SERVER_CA_PEM is used only when the flash
# holds no record (bench builds), and the release image has none. Device values must not enter git (CLAUDE.md), so they
# come from config/local.cmake, which is gitignored; template:
# config/local.cmake.example. Written to <build>/generated/provision.h.
# The bridge's serial and EUI-64 are no longer build values: since #21 they
# come from the identity record in external flash (docs/design.md
# "Persistent storage"), written by tools/identity/provision.sh.
set(LOCAL_CONFIG "${REPO_ROOT}/config/local.cmake")
# SERVER_CA_PEM given on the command line (`cmake -DSERVER_CA_PEM=...`,
# `make SERVER_CA_PEM=...`) wins over a set() in config/local.cmake, so a
# tado build can name tado's root without editing that file.
# An empty value counts as not given.
get_property(ca_cli CACHE SERVER_CA_PEM PROPERTY VALUE)
set(ca_from_cli OFF)
if(NOT "${ca_cli}" STREQUAL "")
    set(ca_from_cli ON)
endif()
if(EXISTS ${LOCAL_CONFIG})
    include(${LOCAL_CONFIG})
    message("Provisioning: config/local.cmake")
else()
    message("Provisioning: no config/local.cmake; the firmware connects only with a server record in flash (tools/server/provision.sh)")
endif()
if(ca_from_cli)
    set(SERVER_CA_PEM "${ca_cli}")
    message("Provisioning: SERVER_CA_PEM from the command line")
endif()
if(DEFINED BRIDGE_SERIAL OR DEFINED BRIDGE_EUI64)
    message(WARNING "BRIDGE_SERIAL and BRIDGE_EUI64 in config/local.cmake are no longer used: "
        "the firmware reads serial and EUI-64 from the identity record in flash (#21, "
        "tools/identity/provision.sh). Remove them from config/local.cmake.")
endif()
set(PROVISION "/* Generated by cmake/CMakeLists.txt from config/local.cmake. Do not commit. */\n")
string(APPEND PROVISION "#ifndef PROVISION_H\n#define PROVISION_H\n")
# Pairing (#19, #62): since #62 (owner decision 2026-12-10) a window of a
# channel-16 build pairs any tado device, so PAIR_TARGET_EUI64 no longer
# names anything there: it is ignored, with a warning, and the image is the
# same with or without it. A channel-26 build (stage P7.1) pairs and sends
# unicast to its named device only (src/txgate.h rule 6), so it needs the
# name: its EUI-64 in stored order (00 1b c5 first, as the identity record
# holds the bridge's own). The firmware refuses a name equal to its own
# EUI-64 (pairing_open() in src/radio_pair.c). Device value: never into git
# (CLAUDE.md, docs/test-bench.md rule 7).
if(DEFINED PAIR_TARGET_EUI64)
    string(TOLOWER "${PAIR_TARGET_EUI64}" peui)
    string(REGEX REPLACE "[: -]" "" peui "${peui}")
    if(NOT peui MATCHES "^001bc5[0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]$")
        message(FATAL_ERROR "PAIR_TARGET_EUI64 must be 8 bytes in hex starting 00 1b c5, in stored order (the Beacon Request's source bytes reversed)")
    endif()
    if(RADIO_NET_CHANNEL EQUAL 26)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " peui "${peui}")
        string(APPEND PROVISION "#define PROVISION_PAIR_EUI64 {${peui}}\n")
        message("Provisioning: pairing target set (PAIR_TARGET_EUI64), channel-26 build: named device only")
    else()
        message(WARNING "PAIR_TARGET_EUI64 in config/local.cmake is ignored: a channel-${RADIO_NET_CHANNEL} "
            "build pairs any tado device in a window (#62); the name is for channel-26 builds only. "
            "Remove it from config/local.cmake to silence this.")
    endif()
endif()
# A channel-26 build (stage P7.1) sends unicast to the pairing target only
# (src/txgate.h rule 6): without one it is refused here, before project(),
# and again by src/txgate.c and src/radio_pair.c (#error).
if(RADIO_NET_CHANNEL EQUAL 26 AND NOT DEFINED PAIR_TARGET_EUI64)
    message(FATAL_ERROR "RADIO_NET_CHANNEL=26 needs PAIR_TARGET_EUI64 in config/local.cmake: "
        "a channel-26 image pairs and sends unicast to that named spare device only (src/txgate.h rule 6)")
endif()
# Tado mode pins tado's root CA (CN=tado RootCA, P-256, valid 2019-2039),
# not the leaf (valid only to 2027-03-05) or the intermediate ("tado Ingress
# IntermediateCA"), which the cloud sends itself (direct-cloud-plan.md,
# "Stage 0 result, rerun with the stock login"). The certificate is not in
# git: it comes from the owner's own P0 backup (CLAUDE.md, docs/build.md
# "Build options"). The pin is the SHA-256 of its Base64 body with all
# whitespace removed (CMake cannot decode Base64), the same as
#   grep -v -- ----- root.pem | tr -d ' \t\r\n' | sha256sum
# Its usual DER SHA-256 fingerprint, for `openssl x509 -fingerprint
# -sha256`: A9:BB:9C:F7:78:38:15:FB:03:02:BF:58:CC:45:C3:A9:44:FB:63:2D:B8:F6:9B:3D:8C:70:35:EC:A3:78:8F:C9.
set(TADO_ROOT_CA_B64_SHA256 "9658851501199c4340706450e53d826342f2fe0e66934cc970049e0c0a6605b9")
if(SERVER_MODE_TADO_DEF AND NOT DEFINED SERVER_CA_PEM)
    message(FATAL_ERROR "SERVER_MODE=tado needs SERVER_CA_PEM, tado's root CA from the owner's "
        "P0 backup (outside git): make SERVER_MODE=tado SERVER_CA_PEM=<path> (docs/build.md)")
endif()
if(DEFINED SERVER_CA_PEM)
    if(NOT EXISTS ${SERVER_CA_PEM})
        message(FATAL_ERROR "SERVER_CA_PEM ${SERVER_CA_PEM} not found")
    endif()
    file(READ ${SERVER_CA_PEM} pem)
    if(pem MATCHES "PRIVATE KEY" OR NOT pem MATCHES "-----BEGIN CERTIFICATE-----")
        message(FATAL_ERROR "SERVER_CA_PEM must hold certificates only, never a key")
    endif()
    if(SERVER_MODE_TADO_DEF)
        string(REGEX MATCHALL "-----BEGIN CERTIFICATE-----" ca_begins "${pem}")
        list(LENGTH ca_begins ca_count)
        if(NOT ca_count EQUAL 1)
            message(FATAL_ERROR "SERVER_MODE=tado: SERVER_CA_PEM must hold exactly one "
                "certificate, tado's root CA, not ${ca_count}")
        endif()
        string(REGEX REPLACE "^.*-----BEGIN CERTIFICATE-----(.*)-----END CERTIFICATE-----.*$"
            "\\1" ca_b64 "${pem}")
        string(REGEX REPLACE "[ \t\r\n]" "" ca_b64 "${ca_b64}")
        string(SHA256 ca_pin "${ca_b64}")
        if(NOT ca_pin STREQUAL TADO_ROOT_CA_B64_SHA256)
            message(FATAL_ERROR "SERVER_MODE=tado: SERVER_CA_PEM ${SERVER_CA_PEM} is not tado's "
                "root CA (CN=tado RootCA; the pin is the root, never the leaf or the "
                "intermediate): Base64 SHA-256 ${ca_pin}")
        endif()
        message("Provisioning: trust anchor is tado's root CA (pinned)")
    endif()
    string(REPLACE "\r" "" pem "${pem}")
    string(STRIP "${pem}" pem)
    string(REPLACE "\n" "\\n\" \\\n    \"" pem "${pem}")
    string(APPEND PROVISION "#define PROVISION_CA_PEM \\\n    \"${pem}\\n\"\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SERVER_CA_PEM})
endif()
string(APPEND PROVISION "#endif\n")
# Rewritten only when the content changes, so nothing rebuilds needlessly.
file(WRITE ${CMAKE_BINARY_DIR}/generated/provision.h.tmp "${PROVISION}")
configure_file(${CMAKE_BINARY_DIR}/generated/provision.h.tmp
               ${CMAKE_BINARY_DIR}/generated/provision.h COPYONLY)

# Build type: Debug, Release
if ("${CMAKE_BUILD_TYPE}" STREQUAL "")
    set(CMAKE_BUILD_TYPE Debug)
endif()
message("Build type: ${CMAKE_BUILD_TYPE}")

################################################################################
# Export CMake commands to load into Visual Studio Code
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

################################################################################
# ARM specific setup, must precede project() so compiler detection uses it
include(./toolchain-arm-none-eabi.cmake)

################################################################################
# Setup project
project(${BINARY} LANGUAGES C CXX ASM)

################################################################################
# Device, e.g. STM32L476RG -> stm32l4.cmake + stm32l476rg.ld
set(DEVICE STM32F411CE CACHE STRING "Target device")
string(TOLOWER ${DEVICE} DEVICE_LC)
string(SUBSTRING ${DEVICE_LC} 0 7 DEVICE_FAMILY)
message("Device: ${DEVICE}")

set(FAMILY_CMAKE "${CMAKE_CURRENT_SOURCE_DIR}/${DEVICE_FAMILY}.cmake")
set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/${DEVICE_LC}.ld")
foreach(f ${FAMILY_CMAKE} ${LINKER_SCRIPT})
    if(NOT EXISTS ${f})
        message(FATAL_ERROR "${f} not found for DEVICE=${DEVICE}")
    endif()
endforeach()

# MPU series (uses LINKER_SCRIPT, so include after it is set)
include(${FAMILY_CMAKE})

################################################################################
# The bridge framework's parts (docs/bridge-interfaces.md "Choosing them").
# The core is in every image. ON adds the model: what the devices report is
# kept in the bridge, beside a server or with none (SERVER_MODE=none needs
# it). Passed to every application source as BRIDGE_MODEL=0 or 1. OFF is the
# default. From the top-level Makefile: `make BRIDGE_MODEL=1`.
if(DEFINED BRIDGE_FRAMEWORK)
    message(FATAL_ERROR "BRIDGE_FRAMEWORK is now BRIDGE_MODEL")
endif()
option(BRIDGE_MODEL "The bridge framework's model: the home's state kept in the bridge" OFF)
string(TOUPPER "${BRIDGE_MODEL}" bridge_model_on)
if(bridge_model_on STREQUAL "ON" OR bridge_model_on STREQUAL "1" OR bridge_model_on STREQUAL "TRUE")
    set(BRIDGE_MODEL_DEF 1)
    message("Bridge model: ON (BRIDGE_MODEL=1): zones and devices, their own record in flash")
elseif(bridge_model_on STREQUAL "OFF" OR bridge_model_on STREQUAL "0" OR bridge_model_on STREQUAL "FALSE")
    set(BRIDGE_MODEL_DEF 0)
else()
    message(FATAL_ERROR "BRIDGE_MODEL '${BRIDGE_MODEL}' must be ON or OFF (1 or 0)")
endif()
# The status page shows the model on port 80. It comes with the model;
# `make STATUS_PAGE=0` leaves it out. With no server the config page is there.
if(SERVER_MODE_NONE_DEF)
    set(STATUS_PAGE 0 CACHE STRING "The status page on port 80 (0 or 1)")
else()
    set(STATUS_PAGE ${BRIDGE_MODEL_DEF} CACHE STRING "The status page on port 80 (0 or 1)")
endif()
if(NOT STATUS_PAGE MATCHES "^[01]$")
    message(FATAL_ERROR "STATUS_PAGE '${STATUS_PAGE}' must be 0 or 1")
endif()
if(STATUS_PAGE AND NOT BRIDGE_MODEL_DEF)
    message(FATAL_ERROR "STATUS_PAGE=1 needs BRIDGE_MODEL=1: the page shows the model")
endif()
if(STATUS_PAGE AND SERVER_MODE_NONE_DEF)
    message(FATAL_ERROR "STATUS_PAGE=1 needs a server: with none the config page is in its place")
endif()
if(SERVER_MODE_NONE_DEF AND NOT BRIDGE_MODEL_DEF)
    message(FATAL_ERROR "SERVER_MODE=none needs BRIDGE_MODEL=1")
endif()
# Its commands pushed to the zone's owner (bridge/messaging/exchange.h
# "Commands"); 0 logs and refuses them. `make BRIDGE_SEND=1`.
set(BRIDGE_SEND 0 CACHE STRING "The model's commands sent to the devices (0 or 1)")
if(NOT BRIDGE_SEND MATCHES "^[01]$")
    message(FATAL_ERROR "BRIDGE_SEND '${BRIDGE_SEND}' must be 0 or 1")
endif()
if(BRIDGE_SEND AND NOT BRIDGE_MODEL_DEF)
    message(FATAL_ERROR "BRIDGE_SEND=1 needs BRIDGE_MODEL=1: the commands it sends are the model's")
endif()
# A local protocol's records in the flash (bridge/include/bridge_records.h).
set(BRIDGE_RECORDS 0 CACHE STRING "A local protocol has records in the flash (0 or 1)")
if(NOT BRIDGE_RECORDS MATCHES "^[01]$")
    message(FATAL_ERROR "BRIDGE_RECORDS '${BRIDGE_RECORDS}' must be 0 or 1")
endif()
if(BRIDGE_RECORDS AND NOT SERVER_MODE_NONE_DEF)
    message(FATAL_ERROR "BRIDGE_RECORDS=1 needs SERVER_MODE=none")
endif()

################################################################################
# HomeKit (docs/homekit.md): ON adds a HomeKit bridge accessory served by
# Apple's ADK (vendor/HomeKitADK) beside the server session, in either
# SERVER_MODE. Passed to every application source as HOMEKIT=0 or 1. OFF
# (the default) builds the image as before the option existed: no ADK, no
# mDNS, no multicast. It needs the framework's model. From the top-level
# Makefile: `make HOMEKIT=1`, which turns that on.
option(HOMEKIT "HomeKit bridge accessory (Apple's ADK) beside the server session" OFF)
string(TOUPPER "${HOMEKIT}" homekit_on)
if(homekit_on STREQUAL "ON" OR homekit_on STREQUAL "1" OR homekit_on STREQUAL "TRUE")
    set(HOMEKIT_DEF 1)
    message("HomeKit: ON (HOMEKIT=1): bridge accessory, mDNS, multicast reception")
elseif(homekit_on STREQUAL "OFF" OR homekit_on STREQUAL "0" OR homekit_on STREQUAL "FALSE")
    set(HOMEKIT_DEF 0)
else()
    message(FATAL_ERROR "HOMEKIT '${HOMEKIT}' must be ON or OFF (1 or 0)")
endif()
if(HOMEKIT_DEF AND NOT BRIDGE_MODEL_DEF)
    message(FATAL_ERROR "HOMEKIT=1 needs BRIDGE_MODEL=1")
endif()
if(HOMEKIT_DEF AND BRIDGE_RECORDS)
    message(FATAL_ERROR "BRIDGE_RECORDS=1 is not for HOMEKIT=1: an image has one local protocol")
endif()
# HomeKit connections at once (src/homekit/hk_config.h): 1, as stock, or 2
# for a home hub and Home Assistant side by side. `make HK_SESSIONS=2`.
set(HK_SESSIONS 1 CACHE STRING "HomeKit connections at once (1 or 2)")
if(NOT HK_SESSIONS MATCHES "^[12]$")
    message(FATAL_ERROR "HK_SESSIONS '${HK_SESSIONS}' must be 1 or 2")
endif()
# Matter (docs/matter.md, matter/): the bridge as a Matter node, with no server
# and in place of HomeKit. Passed to every application source as MATTER=0 or 1.
# From the top-level Makefile: `make SERVER_MODE=none MATTER=1`.
set(MATTER 0 CACHE STRING "Matter, with SERVER_MODE=none (0 or 1)")
if(NOT MATTER MATCHES "^[01]$")
    message(FATAL_ERROR "MATTER '${MATTER}' must be 0 or 1")
endif()
if(MATTER AND (HOMEKIT_DEF OR NOT SERVER_MODE_NONE_DEF))
    message(FATAL_ERROR "MATTER=1 needs SERVER_MODE=none and HOMEKIT=0")
endif()
if(MATTER AND NOT BRIDGE_RECORDS)
    message(FATAL_ERROR "MATTER=1 needs BRIDGE_RECORDS=1: its apps are kept there")
endif()
if(MATTER)
    message("Matter: ON (MATTER=1), step M5: to be measured, not for use in a home")
endif()
# The ADK is built from a copy in the build directory with patches/HomeKitADK
# applied, so the submodule stays as Apple published it. The copy is made
# again whenever a patch or the submodule's commit changes.
set(ADK_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/HomeKitADK")
set(ADK_DIR "${CMAKE_BINARY_DIR}/HomeKitADK")
if(HOMEKIT_DEF)
    file(GLOB ADK_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/../patches/HomeKitADK/*.patch")
    list(SORT ADK_PATCHES)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 ${ADK_PATCHES} "${ADK_SRC_DIR}/HAP/HAP.h")
    file(REMOVE_RECURSE "${ADK_DIR}")
    file(COPY "${ADK_SRC_DIR}/HAP" "${ADK_SRC_DIR}/PAL" "${ADK_SRC_DIR}/External"
         DESTINATION "${ADK_DIR}")
    foreach(adk_patch ${ADK_PATCHES})
        execute_process(COMMAND patch -p1 --quiet --forward -i "${adk_patch}"
                        WORKING_DIRECTORY "${ADK_DIR}" RESULT_VARIABLE adk_patch_rc)
        if(NOT adk_patch_rc EQUAL 0)
            message(FATAL_ERROR "HomeKit: ${adk_patch} does not apply to vendor/HomeKitADK")
        endif()
    endforeach()
endif()

# Linker setup
string(TOLOWER ${MCU_FAMILY} MCU_LIBNAME)

################################################################################
# lwIP 2.2.1 (#13): IPv4 core, DHCP with address conflict detection, DNS,
# ICMP, UDP, TCP, Ethernet/ARP. Options in src/lwipopts.h.
set(LWIP_SRCS
    ${LWIP_DIR}/src/core/init.c
    ${LWIP_DIR}/src/core/def.c
    ${LWIP_DIR}/src/core/dns.c
    ${LWIP_DIR}/src/core/inet_chksum.c
    ${LWIP_DIR}/src/core/ip.c
    ${LWIP_DIR}/src/core/mem.c
    ${LWIP_DIR}/src/core/memp.c
    ${LWIP_DIR}/src/core/netif.c
    ${LWIP_DIR}/src/core/pbuf.c
    ${LWIP_DIR}/src/core/raw.c
    ${LWIP_DIR}/src/core/stats.c
    ${LWIP_DIR}/src/core/sys.c
    ${LWIP_DIR}/src/core/tcp.c
    ${LWIP_DIR}/src/core/tcp_in.c
    ${LWIP_DIR}/src/core/tcp_out.c
    ${LWIP_DIR}/src/core/timeouts.c
    ${LWIP_DIR}/src/core/udp.c
    ${LWIP_DIR}/src/core/ipv4/acd.c
    ${LWIP_DIR}/src/core/ipv4/dhcp.c
    ${LWIP_DIR}/src/core/ipv4/etharp.c
    ${LWIP_DIR}/src/core/ipv4/icmp.c
    ${LWIP_DIR}/src/core/ipv4/ip4.c
    ${LWIP_DIR}/src/core/ipv4/ip4_addr.c
    ${LWIP_DIR}/src/core/ipv4/ip4_frag.c
    ${LWIP_DIR}/src/netif/ethernet.c
)

################################################################################
# mbedTLS 3.6 LTS: SHA-256 and CTR_DRBG for the entropy pool and the DRBG
# (#14); a TLS 1.2 client with ECDHE-ECDSA-AES128-GCM-SHA256 on P-256, X.509,
# and SHA-1 and Base64 for the WebSocket handshake (#15). Options in
# src/tado_mbedtls_config.h.
set(MBEDTLS_SRCS
    ${MBEDTLS_DIR}/library/aes.c
    ${MBEDTLS_DIR}/library/asn1parse.c
    ${MBEDTLS_DIR}/library/asn1write.c
    ${MBEDTLS_DIR}/library/base64.c
    ${MBEDTLS_DIR}/library/bignum.c
    ${MBEDTLS_DIR}/library/bignum_core.c
    ${MBEDTLS_DIR}/library/cipher.c
    ${MBEDTLS_DIR}/library/cipher_wrap.c
    ${MBEDTLS_DIR}/library/constant_time.c
    ${MBEDTLS_DIR}/library/ctr_drbg.c
    ${MBEDTLS_DIR}/library/ecdh.c
    ${MBEDTLS_DIR}/library/ecdsa.c
    ${MBEDTLS_DIR}/library/ecp.c
    ${MBEDTLS_DIR}/library/ecp_curves.c
    ${MBEDTLS_DIR}/library/gcm.c
    ${MBEDTLS_DIR}/library/md.c
    ${MBEDTLS_DIR}/library/oid.c
    ${MBEDTLS_DIR}/library/pem.c
    ${MBEDTLS_DIR}/library/pk.c
    ${MBEDTLS_DIR}/library/pk_ecc.c
    ${MBEDTLS_DIR}/library/pk_wrap.c
    ${MBEDTLS_DIR}/library/pkparse.c
    ${MBEDTLS_DIR}/library/platform.c
    ${MBEDTLS_DIR}/library/platform_util.c
    ${MBEDTLS_DIR}/library/sha1.c
    ${MBEDTLS_DIR}/library/sha256.c
    ${MBEDTLS_DIR}/library/ssl_ciphersuites.c
    ${MBEDTLS_DIR}/library/ssl_client.c
    ${MBEDTLS_DIR}/library/ssl_msg.c
    ${MBEDTLS_DIR}/library/ssl_tls.c
    ${MBEDTLS_DIR}/library/ssl_tls12_client.c
    ${MBEDTLS_DIR}/library/x509.c
    ${MBEDTLS_DIR}/library/x509_crt.c
)
# mbedTLS's internal headers test PSA macros that are undefined without PSA
# (library/pk_internal.h:66-67); -Wundef stays on for our own sources.
set_source_files_properties(${MBEDTLS_SRCS} PROPERTIES COMPILE_OPTIONS -Wno-undef)

################################################################################
# Files
add_executable(${BINARY}
    ../src/main.c
    ../src/clock.c
    ../src/rtt.c
    ../src/log.c
    ../src/syscalls.c
    ../src/board.c
    ../src/watchdog.c
    ../src/app.c
    ../src/button.c
    ../src/pair_led.c
    ../src/hooks.c
    ../src/faults.c
    ../src/timebase.c
    ../src/spi1.c
    ../src/cc110l.c
    ../src/txrules.c
    ../src/airtime.c
    ../src/cca.c
    ../src/mx25r.c
    ../src/store.c
    ../src/store_port.c
    ../src/identity.c
    ../src/server/server_cfg.c
    ../src/server/etag.c
    ../src/devlist.c
    ../src/network.c
    ../src/radio.c
    ../src/radio_bringup.c
    ../src/radio_cc110l_rx.c
    ../src/radio_cc110l_tx.c
    ../src/radio_csl.c
    ../src/radio_devlist.c
    ../src/radio_flash.c
    ../src/radio_pair.c
    ../src/radio_rx.c
    ../src/enc28j60.c
    ../src/net.c
    ../src/net_rx.c
    ../src/lwip_port.c
    ../src/pa3_adc.c
    ../src/entropy.c
    ../src/rng.c
    ../src/mbed_heap.c
    ../bridge/core/coap.c
    ../bridge/core/members.c
    ../bridge/core/relay.c
    ../bridge/core/manage.c
    ../src/board/core.c
    ../src/board/devices.c
    ../src/board/image_report.c
    ../src/ccm.c
    ../src/mac.c
    ../src/lowpan.c
    ../src/txgate.c
    ../src/csl.c
    ../src/anchor_err.c
    ../src/msgq.c
    ../src/relay.c
    ../src/link.c
    ../src/icmp6.c
    ../src/txkind.c
    ../src/zone.c
    ../src/extui.c
    ../src/pair.c
    ../src/pair_remote.c
    ../src/pair_found.c
    ../src/image_desc.c
    ../src/build_id.c
    ../src/fwimg.c
    ../src/fwupd.c
    ../src/fwupd_task.c
    ../src/heap_borrow.c
    ../src/handoff.c
    ../src/freqoff.c
    ${FREERTOS_DIR}/tasks.c
    ${FREERTOS_DIR}/queue.c
    ${FREERTOS_DIR}/list.c
    ${FREERTOS_DIR}/portable/GCC/ARM_CM4F/port.c
    ${FREERTOS_DIR}/portable/MemMang/heap_4.c
    ${LWIP_SRCS}
    ${MBEDTLS_SRCS}
)
# The server session, or with no server what stands in for it.
if(SERVER_MODE_NONE_DEF)
    target_sources(${BINARY} PRIVATE
        ../bridge/coordinator/request.c
        ../bridge/coordinator/zone_config.c
        ../bridge/coordinator/time_zone.c
        ../bridge/coordinator/schedule.c
        ../bridge/storage/flash_pair.c
        ../bridge/storage/schedule_store.c
        ../bridge/coordinator/utc_clock.c
        ../src/board/coord_sntp.c
        ../src/board/coord_port.c
        ../src/update_direct/coord_update.c
        ../src/update_direct/coord_update_port.c
        ../src/update_direct/coord_update_sig.c
    )
    if(BRIDGE_RECORDS)
        target_sources(${BINARY} PRIVATE ../bridge/storage/records.c)
    endif()
    target_compile_definitions(${BINARY} PRIVATE
        NTP_SERVER="${NTP_SERVER}" UPDATE_KEY="${UPDATE_KEY_LC}")
else()
    target_sources(${BINARY} PRIVATE
        ../src/server/tls.c
        ../src/server/ws.c
        ../src/server/ws_ping.c
        ../src/server/session.c
        ../bridge/core/uplink_hold.c
        ../src/server/report.c
        ../src/server/config_get.c
        ../src/server/session_req.c
        ../src/server/bridge_cmd.c
        ../src/server/joiner_report.c
        ../src/server/pair_request.c
    )
endif()
# Tado mode only (#46, src/server/cloud_guard.h): what the bridge refuses from the
# cloud. The tanoclo image does not compile it.
if(SERVER_MODE_TADO_DEF)
    target_sources(${BINARY} PRIVATE ../src/server/cloud_guard.c)
endif()

# The bridge framework's model (bridge/, docs/bridge-framework.md) and this
# board's side of it (src/board). The core and, with no server, the
# coordinator are above.
if(BRIDGE_MODEL_DEF)
    target_sources(${BINARY} PRIVATE
        ../bridge/bridge_network.c
        ../bridge/command.c
        ../bridge/bridge.c
        ../bridge/bridge_configure.c
        ../bridge/model/device_slot.c
        ../bridge/storage/snapshot.c
        ../bridge/storage/kvs.c
        ../bridge/model/system.c
        ../bridge/messaging/exchange.c
        ../bridge/model/device.c
        ../bridge/model/zone.c
        ../src/board/model.c
    )
    if(NOT HOMEKIT_DEF AND NOT MATTER)
        target_sources(${BINARY} PRIVATE ../src/board/no_protocol.c)
    endif()
endif()
# In every image: the factory reset clears what a local protocol kept.
target_sources(${BINARY} PRIVATE
    ../bridge/storage/flash_wipe.c
    ../src/board/storage.c
)
# The page on port 80, and that port on this board.
if(STATUS_PAGE)
    target_sources(${BINARY} PRIVATE
        ../bridge/status/status_page.c
        ../src/web/web_tcp.c
    )
endif()
if(SERVER_MODE_NONE_DEF)
    target_sources(${BINARY} PRIVATE
        ../src/web/web_tcp.c
        ../bridge/config/config_change.c
        ../bridge/config/config_home.c
        ../bridge/config/config_html.S
        ../bridge/config/config_lock.c
        ../bridge/config/config_page.c
        ../bridge/config/config_schedule.c
        ../bridge/config/config_status.c
    )
    set_source_files_properties(../bridge/config/config_html.S PROPERTIES OBJECT_DEPENDS
        ${CMAKE_CURRENT_LIST_DIR}/../bridge/config/config.html)
endif()

# HomeKit (HOMEKIT=1): the ADK's core and IP transport (not its BLE
# transport), its HTTP, JSON and Base64 helpers, our platform layer
# (src/homekit), the mbedTLS modules HomeKit needs on top of the session's
# (src/homekit/homekit_mbedtls_config.h), and lwIP's IGMP and mDNS
# responder. The ADK's log is compiled out (HAP_LOG_LEVEL 0) to keep it in
# flash; its preconditions and assertions stay, and panic.
if(HOMEKIT_DEF)
    file(GLOB ADK_HAP_SRCS ${ADK_DIR}/HAP/*.c)
    list(FILTER ADK_HAP_SRCS EXCLUDE REGEX "/HAPBLE[^/]*\\.c$")
    set(ADK_SRCS
        ${ADK_HAP_SRCS}
        ${ADK_DIR}/External/HTTP/util_http_reader.c
        ${ADK_DIR}/External/JSON/util_json_reader.c
        ${ADK_DIR}/External/Base64/util_base64.c
        ${ADK_DIR}/PAL/HAPAssert.c
        ${ADK_DIR}/PAL/HAPLog.c
        ${ADK_DIR}/PAL/HAPBase+Crypto.c
        ${ADK_DIR}/PAL/HAPBase+Double.c
        ${ADK_DIR}/PAL/HAPBase+Float.c
        ${ADK_DIR}/PAL/HAPBase+Int.c
        ${ADK_DIR}/PAL/HAPBase+MACAddress.c
        ${ADK_DIR}/PAL/HAPBase+RawBuffer.c
        ${ADK_DIR}/PAL/HAPBase+Sha1Checksum.c
        ${ADK_DIR}/PAL/HAPBase+String.c
        ${ADK_DIR}/PAL/HAPBase+UTF8.c
    )
    set(HK_SRCS
        ../src/homekit/hap_crypto_mbedtls3.c
        ../src/homekit/hk_app.c
        ../src/homekit/hk_db.c
        ../src/homekit/hk_device_db.c
        ../src/homekit/hk_mfi.c
        ../src/homekit/hk_mfi_i2c.c
        ../src/homekit/hk_pal.c
        ../src/homekit/hk_port.c
        ../src/homekit/hk_runloop.c
        ../src/homekit/hk_sd.c
        ../src/homekit/hk_tcp.c
    )
    set(HK_MBEDTLS_SRCS
        ${MBEDTLS_DIR}/library/sha512.c
        ${MBEDTLS_DIR}/library/hkdf.c
        ${MBEDTLS_DIR}/library/chacha20.c
        ${MBEDTLS_DIR}/library/poly1305.c
        ${MBEDTLS_DIR}/library/chachapoly.c
        ${MBEDTLS_DIR}/library/pkcs5.c
    )
    set(HK_LWIP_SRCS
        ${LWIP_DIR}/src/core/ipv4/igmp.c
        ${LWIP_DIR}/src/apps/mdns/mdns.c
        ${LWIP_DIR}/src/apps/mdns/mdns_domain.c
        ${LWIP_DIR}/src/apps/mdns/mdns_out.c
    )
    target_sources(${BINARY} PRIVATE ${ADK_SRCS} ${HK_SRCS} ${HK_MBEDTLS_SRCS} ${HK_LWIP_SRCS})
    # Third-party code: built without our -Wundef, as mbedTLS is.
    set_source_files_properties(${ADK_SRCS} ../src/homekit/hap_crypto_mbedtls3.c ../src/homekit/hk_db.c
        ${HK_MBEDTLS_SRCS} PROPERTIES COMPILE_OPTIONS "-Wno-undef;-Wno-unused-parameter")
    target_include_directories(${BINARY} PRIVATE
        ../src/homekit
        ${ADK_DIR}
        ${ADK_DIR}/HAP
        ${ADK_DIR}/PAL
        ${ADK_DIR}/PAL/Crypto/MbedTLS
        ${ADK_DIR}/External/HTTP
        ${ADK_DIR}/External/JSON
        ${ADK_DIR}/External/Base64
    )
    target_compile_definitions(${BINARY} PRIVATE HAP_IP=1 HAP_BLE=0 HAP_LOG_LEVEL=0
        HK_IP_SESSIONS=${HK_SESSIONS}u)
    set(MBEDTLS_CONFIG "homekit_mbedtls_config.h")
else()
    set(MBEDTLS_CONFIG "tado_mbedtls_config.h")
endif()
# Matter (MATTER=1): the stack, this board's side of it, what it needs of mbedTLS
# on top of the rest, and lwIP's IPv6.
if(MATTER)
    set(MATTER_MBEDTLS_SRCS
        ${MBEDTLS_DIR}/library/ccm.c
        ${MBEDTLS_DIR}/library/hkdf.c
        ${MBEDTLS_DIR}/library/pkcs5.c
    )
    target_sources(${BINARY} PRIVATE
        ../matter/mt_app.c
        ../matter/mt_attest.c
        ../matter/mt_case.c
        ../matter/mt_cert.c
        ../matter/mt_crypto.c
        ../matter/mt_device.c
        ../matter/mt_event.c
        ../matter/mt_group.c
        ../matter/mt_home.c
        ../matter/mt_im.c
        ../matter/mt_keep.c
        ../matter/mt_page.c
        ../matter/mt_mdns.c
        ../matter/mt_msg.c
        ../matter/mt_pase.c
        ../matter/mt_room.c
        ../matter/mt_root.c
        ../matter/mt_rules.c
        ../matter/mt_sub.c
        ../matter/mt_tlv.c
        ../matter/mt_water.c
        ../matter/mt_week.c
        ../src/matter/matter_board.c
        ../src/matter/matter_lwip.c
        ${MATTER_MBEDTLS_SRCS}
        ${LWIP_DIR}/src/core/ipv6/ethip6.c
        ${LWIP_DIR}/src/core/ipv6/icmp6.c
        ${LWIP_DIR}/src/core/ipv6/inet6.c
        ${LWIP_DIR}/src/core/ipv6/ip6.c
        ${LWIP_DIR}/src/core/ipv6/ip6_addr.c
        ${LWIP_DIR}/src/core/ipv6/mld6.c
        ${LWIP_DIR}/src/core/ipv6/nd6.c
    )
    set_source_files_properties(${MATTER_MBEDTLS_SRCS} PROPERTIES COMPILE_OPTIONS -Wno-undef)
    target_include_directories(${BINARY} PRIVATE ../matter/include)
endif()
# Only the framework's own files see its other headers.
get_target_property(FRAMEWORK_SRCS ${BINARY} SOURCES)
list(FILTER FRAMEWORK_SRCS INCLUDE REGEX "^\\.\\./bridge/")
set_source_files_properties(${FRAMEWORK_SRCS} PROPERTIES
    INCLUDE_DIRECTORIES "${REPO_ROOT}/bridge")

target_include_directories(${BINARY} PRIVATE
    ${OPENCM3_DIR}/include
    ../src
    ../src/board
    ../bridge/include # all that the firmware sees of it
    ${FREERTOS_DIR}/include
    ${FREERTOS_DIR}/portable/GCC/ARM_CM4F
    ${LWIP_DIR}/src/include
    ${MBEDTLS_DIR}/include
    ${CMAKE_BINARY_DIR}/generated
)

target_compile_definitions(${BINARY} PRIVATE
    $<$<CONFIG:Debug>:DEBUG>
    ${MCU_FAMILY}
    NET_SERVER_HOST="${NET_SERVER_HOST}"
    NET_SERVER_PORT=${NET_SERVER_PORT}
    SERVER_MODE_TADO=${SERVER_MODE_TADO_DEF}
    SERVER_MODE_NONE=${SERVER_MODE_NONE_DEF}
    RADIO_TX_ALLOWED=${RADIO_TX_ALLOWED_DEF}
    RADIO_NET_CHANNEL=${RADIO_NET_CHANNEL}
    RADIO_ALLOW_CH26=${RADIO_ALLOW_CH26_DEF}
    RADIO_PSA=${RADIO_PSA_DEF}
    RADIO_FP_COALESCE=${RADIO_FP_COALESCE_DEF}
    FW_VERSION=${FW_VERSION}u
    HOMEKIT=${HOMEKIT_DEF}
    MATTER=${MATTER}
    BRIDGE_MODEL=${BRIDGE_MODEL_DEF}
    STATUS_PAGE=${STATUS_PAGE}
    BRIDGE_COORDINATOR=${SERVER_MODE_NONE_DEF}
    BRIDGE_SEND=${BRIDGE_SEND}
    BRIDGE_RECORDS=${BRIDGE_RECORDS}
    BRIDGE_PROTOCOL_KVS=${HOMEKIT_DEF}
    MBEDTLS_CONFIG_FILE="${MBEDTLS_CONFIG}"
)

target_compile_options(${BINARY} PRIVATE
    -MD
    -fmacro-prefix-map=${REPO_ROOT}/=
    -Wundef
    $<$<COMPILE_LANGUAGE:CXX>:
        -Wconversion
        -Wno-volatile
        -Wold-style-cast
        -Wuseless-cast
        -Wsuggest-override
        -Weffc++
        -Wredundant-decls
    >
)

# Linker script per target, so a cmake re-run cannot repeat it; relink when it
# changes. Both images INCLUDE cmake/sections.ld (#24), found through -L.
set(SECTIONS_LD "${CMAKE_CURRENT_SOURCE_DIR}/sections.ld")
target_link_options(${BINARY} PRIVATE -T${LINKER_SCRIPT} -L${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(${BINARY} PROPERTIES LINK_DEPENDS "${LINKER_SCRIPT};${SECTIONS_LD}")

target_link_libraries(${BINARY} PRIVATE
    -L${OPENCM3_DIR}/lib
    -lopencm3_${MCU_LIBNAME}
)

# Build id (#59, src/build_id.h): the commit's first 7 hex digits, made at
# every build (not only at configure time, which runs once per build
# directory), rewritten only when it changes.
set(BUILD_ID_GEN "${CMAKE_BINARY_DIR}/generated/build_id_gen.h")
add_custom_target(build_id
    COMMAND ${CMAKE_COMMAND} -DREPO_ROOT=${REPO_ROOT} -DOUT=${BUILD_ID_GEN}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/build_id.cmake
    BYPRODUCTS ${BUILD_ID_GEN}
    VERBATIM)
add_dependencies(${BINARY} build_id)

print_section_sizes(${BINARY})
create_hex_output(${BINARY})
create_bin_output(${BINARY})

################################################################################
# Bootloader (#24): sectors 0-3 at 0x08000000 (cmake/boot.ld); installs,
# tests and rolls back the application from the update slots in external
# flash (docs/design.md "Implementation: bootloader and boot state (#24)").
# Polling SPI1 and flash drivers, SHA-256, the IWDG; no RTOS, no logging.
set(BOOT ${BINARY}-boot)
set(BOOT_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/boot.ld")
add_executable(${BOOT}
    ../src/boot/main.c
    ../src/boot/bl_hw.c
    ../src/boot/bootctl.c
    ../src/fwimg.c
    ../src/store.c
    ${MBEDTLS_DIR}/library/sha256.c
    ${MBEDTLS_DIR}/library/platform_util.c
)
target_include_directories(${BOOT} PRIVATE
    ${OPENCM3_DIR}/include
    ../src/boot
    ../src
    ${MBEDTLS_DIR}/include
)
# src/store.c includes src/txgate.h, which needs the channel; the bootloader
# links nothing that uses it (the network record is the application's), so
# its image is the same for every channel.
target_compile_definitions(${BOOT} PRIVATE
    ${MCU_FAMILY}
    RADIO_NET_CHANNEL=${RADIO_NET_CHANNEL}
    RADIO_ALLOW_CH26=${RADIO_ALLOW_CH26_DEF}
    MBEDTLS_CONFIG_FILE="bl_mbedtls_config.h"
)
target_compile_options(${BOOT} PRIVATE
    -MD
    -fmacro-prefix-map=${REPO_ROOT}/=
    -Wundef
)
# Its own map file: the cache's linker flags name ${BINARY}.map, and the
# last -Map wins.
target_link_options(${BOOT} PRIVATE -T${BOOT_LINKER_SCRIPT} -L${CMAKE_CURRENT_SOURCE_DIR}
    -Wl,-Map=${BOOT}.map)
set_target_properties(${BOOT} PROPERTIES LINK_DEPENDS "${BOOT_LINKER_SCRIPT};${SECTIONS_LD}")
target_link_libraries(${BOOT} PRIVATE
    -L${OPENCM3_DIR}/lib
    -lopencm3_${MCU_LIBNAME}
)
print_section_sizes(${BOOT})
create_hex_output(${BOOT})
create_bin_output(${BOOT})
