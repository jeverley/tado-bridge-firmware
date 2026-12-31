# Host-side unit tests for the hardware-independent protocol modules (#17).
# Plain gcc on the build machine; run with `make test` from the repository
# root or `make -C tests/host`. The vectors in vectors_freedo.h come from
# freedo's Go code (gen-vectors.sh).
CC      ?= gcc
ROOT    := ../..
SRC     := $(ROOT)/src
# The bridge framework, and all that the firmware sees of it.
FW      := $(ROOT)/bridge
FW_INC  := -I$(FW)/include
MBEDTLS := $(ROOT)/vendor/mbedtls
# The radio access mode (cmake option RADIO_PSA, src/psa.h): every program
# is compiled with RADIO_PSA from the command line (default 1, polite
# spectrum access, owner decision 2026-12-16, #87; `make test RADIO_PSA=0`
# from the repository root runs them all as a 1 % duty cycle build), in its
# own output directory. The channel-26 programs are always built with 0.
RADIO_PSA ?= 1
# Frame Pending follow-ups (cmake option RADIO_FP_COALESCE, #76, src/csl.h):
# every program is compiled with it (default 1, as the firmware, owner
# decision 2026-12-19; `make test RADIO_FP_COALESCE=0` from the repository
# root runs them all without), in its own output directory; the
# test_<name>_fp programs always with 1, the test_<name>_nofp programs always
# with 0, so that `make test` covers both. Channel-26 programs always 0.
RADIO_FP_COALESCE ?= 1
OUT     := $(ROOT)/build/host-tests$(if $(filter 1,$(RADIO_PSA)),-psa)$(if $(filter 0,$(RADIO_FP_COALESCE)),-nofp)

CFLAGS := -std=c11 -O1 -g -Wall -Wextra -Werror -Wundef -Wshadow -Wconversion \
          -Wno-sign-conversion -fsanitize=address,undefined -fno-sanitize-recover=all \
          -I$(SRC) -I$(SRC)/boot $(FW_INC) -I$(FW) -I. -I$(MBEDTLS)/include \
          -DMBEDTLS_CONFIG_FILE='"mbedtls_host_config.h"'
# mbedTLS is third-party code: built without our warning set.
MBEDTLS_CFLAGS := -std=c11 -O1 -g -fsanitize=address,undefined -I. -I$(MBEDTLS)/include \
          -DMBEDTLS_CONFIG_FILE='"mbedtls_host_config.h"'

AES_OBJS := $(OUT)/aes.o $(OUT)/platform_util.o $(OUT)/sha256.o

# Builds a program and notes in <program>.d each header that it uses, for the end of
# this file, so that a changed header builds again only what includes it. The compiler
# adds to that file for each source; -MMD would keep only the last one's headers.
BUILD = rm -f $@ $@.d; DEPENDENCIES_OUTPUT="$@.d $@" $(CC)

TESTS := test_mac test_lowpan test_txgate test_csl test_relay test_link \
         test_airtime test_cc110l test_cc110l_off test_store test_identity test_pair test_coap test_coordinator \
         test_mx25r test_mx25r_none test_flash_wipe test_button test_pair_led test_boot test_fwupd test_handoff test_pair_remote \
         test_freqoff test_pair_found test_joiner_report test_pair_request \
         test_session_req test_ws_ping test_report test_etag test_config_get \
         test_cloud_guard test_members test_slots test_zone test_extui test_devlist \
         test_manage test_fwupd_task test_uplink_hold test_heap_borrow test_minute_slots test_log_fmt test_anchor_err test_csl_guard test_csl_steer test_txkind \
         test_icmp6 test_cca test_csl_psa test_cc110l_psa test_airtime_psa test_link_psa \
         test_radio_csl test_radio_csl_psa test_csl_fp test_csl_fp_psa test_radio_csl_fp \
         test_cc110l_fp_psa test_csl_nofp test_csl_nofp_psa test_radio_csl_nofp \
         test_cc110l_nofp_psa test_server_rec test_server_cfg test_kvs test_listen test_listen_radio test_listen_sx1262 test_wifi_form test_update_esp32 test_screen_text test_radio_rx test_network \
         test_cc110l_duty test_link_duty test_relay_duty

# Protocol modules each test links.
test_mac_SRCS := mac.c ccm.c
test_lowpan_SRCS := lowpan.c mac.c ccm.c
test_txgate_SRCS := txgate.c mac.c ccm.c
test_csl_SRCS := csl.c txgate.c mac.c ccm.c cca.c
test_relay_SRCS := relay.c msgq.c lowpan.c csl.c txgate.c mac.c ccm.c
test_link_SRCS := link.c icmp6.c txkind.c zone.c extui.c pair.c pair_found.c pair_remote.c ../bridge/core/coap.c relay.c msgq.c lowpan.c csl.c txgate.c mac.c ccm.c
# The zone plane (#65): the decision whether a device's context-0 push gets
# the bridge's empty 2.04, the answer's bytes against freedo's
# BuildContextAck, and the log line.
test_zone_SRCS := zone.c lowpan.c ../bridge/core/coap.c
# z/extui (#65 step 2): the read and the write against freedo's builders,
# the decision whether to write, and the exchanges' bounds and retries.
test_extui_SRCS := extui.c lowpan.c ../bridge/core/coap.c
# Pairing window, beacon and d/pair (#19).
test_pair_SRCS := pair.c mac.c ccm.c
# CoAP codec, the bridge's answer to PUT d/config (refs #19) and to the
# control requests d/identify, d/info, d/reboot, d/rfkey (#59).
test_coap_SRCS := ../bridge/core/coap.c server/bridge_cmd.c
# With no server (SERVER_MODE=none): what a device gets for each request,
# and the time.
test_coordinator_SRCS := ../bridge/coordinator/request.c ../bridge/coordinator/utc_clock.c board/coord_sntp.c ../bridge/core/coap.c
# The hand-over of a request for the pairing window to the radio task (#40),
# and the queue of the devices that have just paired from it (#41).
test_pair_remote_SRCS := pair_remote.c
test_pair_found_SRCS := pair_found.c
# The server's remote pairing trigger (#40): path, payload, codes, duplicates.
test_pair_request_SRCS := server/pair_request.c pair_remote.c ../bridge/core/coap.c
# The joiner report (#41): order of the copies, request and answer bytes
# against tanoclo's codec, retransmission schedule.
JOINER_SRCS := server/joiner_report.c server/pair_request.c pair_remote.c pair_found.c ../tests/host/joiner_board.c \
    ../bridge/core/coap.c
test_joiner_report_SRCS := $(JOINER_SRCS)
# The update task itself, with the net task coming in between.
test_fwupd_task_SRCS := fwupd_task.c
test_fwupd_task_CFLAGS := -Ishim -I../../vendor/lwip/src/include -Wno-conversion -DSERVER_MODE_NONE=0 -DSERVER_MODE_TADO=0
# Two callers at once for the pairing window and for an update.
test_manage_SRCS := ../bridge/core/manage.c
test_manage_CFLAGS := -DBRIDGE_COORDINATOR=1
# A joiner's uplinks held until its report's first copy has gone (#62
# review L-a, L-b): with the real report queue and a model of found_poll().
test_uplink_hold_SRCS := ../bridge/core/uplink_hold.c $(JOINER_SRCS)
# The bridge's own requests (#15, #59): the stock login's auth/token with
# the credential, the login without one, GET time, byte for byte.
test_session_req_SRCS := server/session_req.c ../bridge/core/coap.c store.c
# The WebSocket keepalive (#59): a ping every 30 s on a fixed phase.
test_ws_ping_SRCS := server/ws_ping.c
# The bridge's own reports (#59): neighbors, act, err, fw/state, sen; bytes against
# tanoclo's codec, their schedule, Block1, retransmission.
test_report_SRCS := server/report.c board/image_report.c ../bridge/core/members.c server/config_get.c $(JOINER_SRCS)
# GET d/<IB>/config (#59): request bytes and Block2 answers against tanoclo's
# codec, the edge cases of the transfer, the TLV text (log only), and its
# schedule among the own reports (ETag per answer code, the hourly timer).
test_config_get_SRCS := server/report.c ../bridge/core/members.c server/config_get.c $(JOINER_SRCS)
# What tado mode refuses from the cloud (#46): firmware paths as tanoclo's
# proxy filters them, certificate expiry.
test_cloud_guard_SRCS := server/cloud_guard.c ../bridge/core/coap.c
# The devices of our network (owner decision 2026-12-10, relay filter).
# test_session checks what is refused, in both server modes.
test_members_SRCS := ../bridge/core/members.c
# Network record and counter log against a flash model with power cuts (#37).
test_store_SRCS := store.c
test_network_SRCS := network.c
# Identity record (#21), as the provisioning tool writes it and the boot loads it.
test_identity_SRCS := store.c
# Server record (#93): host and CA checks, the record against a flash
# model with power cuts, bit flips and other data, as the provisioning
# tool writes it and the boot loads it.
test_server_rec_SRCS := store.c
# The record's copy on the heap is freed on every path (src/server/server_cfg.h).
test_server_cfg_SRCS := server/server_cfg.c
# Buffers lent from the heap, over the kernel's own heap_4.c.
test_heap_borrow_SRCS := heap_borrow.c ../vendor/FreeRTOS-Kernel/portable/MemMang/heap_4.c
test_heap_borrow_DEPS := shim_heap/FreeRTOS.h shim_heap/task.h
test_heap_borrow_CFLAGS := -Ishim_heap -Wno-conversion -Wno-sign-conversion
test_server_cfg_DEPS := shim/FreeRTOS.h
test_server_cfg_CFLAGS := -Ishim -I$(ROOT)/vendor/lwip/src/include -DNET_SERVER_HOST='"build.example"' -DNET_SERVER_PORT=8443
# Config ETag record (#59): the record against a flash model with power
# cuts, and the hand-over from the net task to the radio task's writes.
test_etag_SRCS := server/etag.c store.c
# Device list record (#61): the record against a flash model with power
# cuts, failures and bit flips, and the module that keeps the list (its
# network binding, write policy and hand-over to the net task).
test_devlist_SRCS := devlist.c store.c
# Flash work while frames arrive (#22): the flash driver (included by the
# test program) and the store above it, against a simulated flash on SPI1
# and a simulated receiver with random traffic.
# Also the update's flash operations (#24, src/fwupd.c fwupd_op_run()) on the
# real driver under traffic, the driver's writable areas, the config ETag
# write (#59) and the device list's write and erase (#61) through the real
# port.
test_mx25r_SRCS := store.c store_port.c fwupd.c fwimg.c server/etag.c devlist.c
test_mx25r_DEPS := $(SRC)/mx25r.c
test_mx25r_none_MAIN := test_mx25r.c
test_mx25r_none_SRCS := $(test_mx25r_SRCS)
test_mx25r_none_DEPS := $(test_mx25r_DEPS)
test_mx25r_none_MODEL := 1
test_mx25r_none_NONE := 1
test_mx25r_none_RECORDS := 1
# Bootloader decisions and the image and boot-state formats (#24), against
# models of the external and internal flash with power cuts.
test_boot_SRCS := store.c fwimg.c boot/bootctl.c
# The application's side of an update (#24): receive, save, PENDING, confirm,
# with the real formats and bootloader decisions on the same flash models.
# With tools/update/upload.py: test_upload_tool.sh feeds the tool's frames through
# the session's parsers (coap.c) into fwupd.c.
test_fwupd_SRCS := fwupd.c store.c fwimg.c boot/bootctl.c ../bridge/core/coap.c
# The update task's hand-over of one operation to the radio task, with its
# time limit (#24 review M1), against a scripted runner and clock.
test_handoff_SRCS := handoff.c
# Debounce and long press of the buttons (factory reset, pair).
test_button_SRCS := button.c
# Pairing LED phase (#19).
test_pair_led_SRCS := pair_led.c
# Frequency offset of our network's frames and the drift warning (#11).
test_freqoff_SRCS := freqoff.c
# The rolling one-hour airtime budget (src/airtime.h).
test_airtime_SRCS := airtime.c
# The radio driver's transmit functions against a simulated chip
# (cc110l_model.h cc110l_chip.h). Both programs include src/cc110l.c themselves:
# test_cc110l as the default firmware builds it, transmitter on;
# test_cc110l_off as a receive-only build (RADIO_TX_ALLOWED=0) does.
test_cc110l_SRCS := txgate.c mac.c ccm.c airtime.c cca.c
test_cc110l_DEPS := $(SRC)/cc110l.c $(SRC)/txrules.c cc110l_model.h cc110l_chip.h
test_cc110l_off_SRCS := txgate.c mac.c ccm.c airtime.c cca.c
test_cc110l_off_DEPS := $(SRC)/cc110l.c $(SRC)/txrules.c cc110l_model.h cc110l_chip.h

# The firmware's transmitter switch (cmake option RADIO_TX_ALLOWED, default
# ON): every program and the sources it links are compiled with the value
# the variant it tests has, 1 unless test_<name>_TX says otherwise.
test_cc110l_off_TX := 0

# The server mode (cmake option SERVER_MODE, src/server_mode.h): every
# program is compiled as the tanoclo (default) build, SERVER_MODE_TADO=0,
# unless test_<name>_MODE says 1 (tado).

test_link_MODEL := 1
# The device list, the radio task's side and the net task's, each the real
# one: what is kept by slot when a slot goes to another device.
test_slots_SRCS  := $(test_link_SRCS) devlist.c store.c ../bridge/core/members.c
test_slots_DEPS  := test_link.c
test_slots_MODEL := 1
# Polite spectrum access (stage S4, #78-#85, src/psa.h): the listen's
# verdict from RSSI samples against a pulsed carrier (src/cca.h), and the
# programs whose code differs by access mode once more as a RADIO_PSA=1
# build compiles them (test_<name>_PSA), so that `make test RADIO_PSA=0`
# covers both modes; `make test` (RADIO_PSA=1) runs every program in PSA mode.
test_cca_SRCS := cca.c
test_csl_psa_MAIN := test_csl.c
test_csl_psa_SRCS := $(test_csl_SRCS)
test_csl_psa_PSA := 1
test_cc110l_psa_MAIN := test_cc110l.c
test_cc110l_psa_SRCS := $(test_cc110l_SRCS)
test_cc110l_psa_DEPS := $(test_cc110l_DEPS)
test_cc110l_psa_PSA := 1
test_airtime_psa_MAIN := test_airtime.c
test_airtime_psa_SRCS := $(test_airtime_SRCS)
test_airtime_psa_PSA := 1
test_link_psa_MAIN := test_link.c
test_link_psa_SRCS := $(test_link_SRCS)
test_link_psa_PSA := 1
# The coordinator's port as the firmware builds it (#90): src/radio_csl.c
# with the coordinator, against a model of the driver (drv_model.h) and the
# stand-ins of shim/ for the kernel and the pins.
# Its C is built for the target without -Wconversion (cmake/CMakeLists.txt
# adds it for C++ only), so not here either: test_<name>_CFLAGS.
test_radio_csl_SRCS := radio_csl.c radio_cc110l_tx.c csl.c cca.c anchor_err.c txgate.c mac.c ccm.c
test_radio_csl_DEPS := shim/FreeRTOS.h shim/task.h shim/radio_pins.h
test_radio_csl_CFLAGS := -Ishim -Wno-conversion
test_radio_csl_psa_MAIN := test_radio_csl.c
test_radio_csl_psa_SRCS := $(test_radio_csl_SRCS)
test_radio_csl_psa_DEPS := $(test_radio_csl_DEPS)
test_radio_csl_psa_CFLAGS := $(test_radio_csl_CFLAGS)
test_radio_csl_psa_PSA := 1
# The receiver as the firmware builds it, with the real driver on the
# simulated chip; the program includes src/cc110l.c.
test_radio_rx_SRCS := radio_rx.c radio_cc110l_rx.c txgate.c mac.c ccm.c airtime.c cca.c
test_radio_rx_DEPS := $(SRC)/cc110l.c $(SRC)/txrules.c cc110l_model.h cc110l_chip.h shim/FreeRTOS.h shim/task.h shim/radio_pins.h
test_radio_rx_CFLAGS := -Ishim -Wno-conversion -Wno-unused-parameter
# Frame Pending coalescing (#76, src/csl.h): the coordinator's tests once
# more as a RADIO_FP_COALESCE=1 build compiles them, in both access modes,
# and the port with it.
test_csl_fp_MAIN := test_csl.c
test_csl_fp_SRCS := $(test_csl_SRCS)
test_csl_fp_FP := 1
test_csl_fp_PSA := 0
test_csl_fp_psa_MAIN := test_csl.c
test_csl_fp_psa_SRCS := $(test_csl_SRCS)
test_csl_fp_psa_FP := 1
test_csl_fp_psa_PSA := 1
test_radio_csl_fp_MAIN := test_radio_csl.c
test_radio_csl_fp_SRCS := $(test_radio_csl_SRCS)
test_radio_csl_fp_DEPS := $(test_radio_csl_DEPS)
test_radio_csl_fp_CFLAGS := $(test_radio_csl_CFLAGS)
test_radio_csl_fp_FP := 1
# The driver with it, in a PSA build: the follow-up's dialogue reading
# (owner decision 2026-12-17, src/radio_chip.h radio_tx_followup()).
test_cc110l_fp_psa_MAIN := test_cc110l.c
test_cc110l_fp_psa_SRCS := $(test_cc110l_SRCS)
test_cc110l_fp_psa_DEPS := $(test_cc110l_DEPS)
test_cc110l_fp_psa_PSA := 1
test_cc110l_fp_psa_FP := 1
# The same programs as a RADIO_FP_COALESCE=0 build compiles them (the
# default is 1 since 2026-12-19): every frame behind a train.
test_csl_nofp_MAIN := test_csl.c
test_csl_nofp_SRCS := $(test_csl_SRCS)
test_csl_nofp_FP := 0
test_csl_nofp_PSA := 0
test_csl_nofp_psa_MAIN := test_csl.c
test_csl_nofp_psa_SRCS := $(test_csl_SRCS)
test_csl_nofp_psa_FP := 0
test_csl_nofp_psa_PSA := 1
test_radio_csl_nofp_MAIN := test_radio_csl.c
test_radio_csl_nofp_SRCS := $(test_radio_csl_SRCS)
test_radio_csl_nofp_DEPS := $(test_radio_csl_DEPS)
test_radio_csl_nofp_CFLAGS := $(test_radio_csl_CFLAGS)
test_radio_csl_nofp_FP := 0
test_cc110l_nofp_psa_MAIN := test_cc110l.c
test_cc110l_nofp_psa_SRCS := $(test_cc110l_SRCS)
test_cc110l_nofp_psa_DEPS := $(test_cc110l_DEPS)
test_cc110l_nofp_psa_PSA := 1
test_cc110l_nofp_psa_FP := 0
# The driver, link and relay of the 1 % build without follow-ups, whatever this run's mode.
define DUTY
test_$(1)_duty_MAIN := test_$(1).c
test_$(1)_duty_SRCS := $$(test_$(1)_SRCS)
test_$(1)_duty_DEPS := $$(test_$(1)_DEPS)
test_$(1)_duty_CFLAGS := $$(test_$(1)_CFLAGS)
test_$(1)_duty_PSA := 0
test_$(1)_duty_FP := 0
endef
$(foreach t,cc110l link relay,$(eval $(call DUTY,$(t))))
# The framework's key-value store: the module is included
# whole by the test, so it lists only what kvs.c links against: the
# bridge's storage port (src/board/storage.c) over the store's fake flash.
test_kvs_SRCS := store.c board/storage.c
test_kvs_DEPS := $(FW)/storage/kvs.c $(FW)/storage/kvs.h
test_kvs_MODEL := 1
test_kvs_CFLAGS := -DBRIDGE_PROTOCOL_KVS=1
# The factory reset of an image without the model, over the store's fake flash.
test_flash_wipe_SRCS := store.c board/storage.c
test_flash_wipe_DEPS := $(FW)/storage/flash_wipe.c $(FW)/storage/flash_wipe.h
# S2-1 (#68): the anchor error's minute summary and its lines.
test_anchor_err_SRCS := anchor_err.c
# S3-1 (#72): the short train's guard (header only).
# #91: the wake train's phase and the drift estimate (header only).
# S2-2 (#69): transmissions by kind and their lines.
test_txkind_SRCS := txkind.c
# Neighbor Advertisement and Echo Reply to a device (#88), and the check
# of a Router Solicitation for a unicast advertisement (#73).
test_icmp6_SRCS := icmp6.c lowpan.c
# The listener for the ESP32-S3 (docs/debug-log.md): lines from made-up frames.
LISTENER := ../boards/esp32s3/listener/core
test_listen_SRCS := $(LISTENER)/listen.c $(LISTENER)/log_ring.c ../bridge/core/coap.c lowpan.c pair.c mac.c ccm.c
test_listen_CFLAGS := -I$(ROOT)/boards/esp32s3/listener/core
# The listener's receiver, as the ESP32-S3 builds it: it cannot send.
test_listen_radio_SRCS := cc110l.c txrules.c radio_bringup.c txgate.c mac.c ccm.c airtime.c cca.c
test_listen_radio_DEPS := cc110l_chip.h
test_listen_radio_CFLAGS := -Iidf -I$(ROOT)/boards/esp32s3/listener -I$(ROOT)/boards/esp32s3/listener/core \
    -Wno-unused-parameter
test_listen_radio_TX := 0
# The same on an SX1262. Semtech's driver is built without our warning set.
SX126X := $(ROOT)/vendor/sx126x_driver/src
test_listen_sx1262_SRCS := sx1262.c
test_listen_sx1262_DEPS := sx1262_chip.h $(OUT)/sx126x.o
test_listen_sx1262_CFLAGS := -Iidf -I$(ROOT)/boards/esp32s3/variants -I$(ROOT)/boards/esp32s3/listener -I$(ROOT)/boards/esp32s3/listener/core \
    -I$(SX126X) -Wno-unused-parameter $(OUT)/sx126x.o
test_listen_sx1262_TX := 0
test_update_esp32_DEPS := $(ROOT)/boards/esp32s3/main/update.c $(ROOT)/boards/esp32s3/main/update.h
test_update_esp32_CFLAGS := -Iidf -I$(ROOT)/boards/esp32s3/main -DBOARD_ID='"heltec_v4"'
test_wifi_form_SRCS := ../boards/esp32s3/main/wifi_form.c
test_wifi_form_CFLAGS := -I$(ROOT)/boards/esp32s3/main
test_screen_text_SRCS := ../boards/esp32s3/main/screen_text.c
test_screen_text_CFLAGS := -I$(ROOT)/boards/esp32s3/main
.PHONY: all run
all: run

# The identity provisioning tool (#21), built as tools/identity/ builds it,
# run against made-up values by test_identity_tool.sh.
IDENTITY_TOOL := $(ROOT)/build/host-tools/identity
# The server record provisioning tool (#93), built as tools/server/ builds
# it, run against made-up values by test_server_tool.sh.
SERVER_TOOL := $(ROOT)/build/host-tools/server-record

# The SWD tools (tools/backup.sh, tools/restore.sh, tools/swd-read/):
# test_swd_stub.sh builds the SRAM stub three ways and checks its opcode,
# address and CRC rules on the host; test_restore_tcl.sh runs restore.tcl's
# phases against a simulated bridge in OpenOCD's Tcl (no adapter, no
# hardware); test_restore_tool.sh checks restore.sh's refusals before it
# touches a bridge, with a fake openocd; test_flash_tool.sh checks the
# OpenOCD commands tools/flash.sh builds for ELFs and release .bin files.
# The bridge framework (bridge/) stays free of any protocol, RTOS and board:
# each of its files builds with the C library and bridge/ alone, without
# src/, with a server and with none. The bridge's side of it is in src/board.
# check_layers.sh then checks who includes whom, and check_parts.sh that each
# choice of parts needs only the board.
FRAMEWORK_NEUTRAL := bridge_network.c command.c bridge.c bridge_configure.c \
    $(addprefix core/,coap.c relay.c manage.c members.c uplink_hold.c) \
    $(addprefix model/,device.c device_slot.c zone.c system.c) \
    messaging/exchange.c $(addprefix storage/,kvs.c snapshot.c flash_pair.c flash_wipe.c records.c schedule_store.c) \
    $(addprefix coordinator/,manual.c request.c schedule.c time_zone.c utc_clock.c zone_config.c) \
    status/status_page.c $(addprefix config/,config_access.c config_change.c config_edit.c config_json.c config_lock.c config_page.c config_schedule.c config_state.c config_status.c)
FRAMEWORK_HDRS := $(wildcard $(FW)/*.h $(FW)/include/*.h $(FW)/*/*.h)
$(OUT)/framework-neutral.stamp: $(addprefix $(FW)/,$(FRAMEWORK_NEUTRAL)) $(FRAMEWORK_HDRS) $(wildcard $(SRC)/*.[ch] $(SRC)/*/*.[ch]) check_layers.sh check_parts.sh | $(OUT)
	./check_layers.sh $(ROOT)
	./check_parts.sh $(OUT)/parts $(ROOT)
	for f in $(FRAMEWORK_NEUTRAL); do \
	    for c in 0 1; do \
	        $(CC) -std=c11 -Wall -Wextra -Werror -Wundef -DBRIDGE_COORDINATOR=$$c -fsyntax-only \
	            $(FW_INC) -I$(FW) $(FW)/$$f || exit 1; \
	    done; \
	done
	@echo "framework-neutral: $(words $(FRAMEWORK_NEUTRAL)) files build with bridge/ alone"
	touch $@

SESSION_TESTS := $(foreach m,tanoclo tado,$(foreach f,0 1,$(OUT)/test_session_$(m)_$(f)))
PROGRAMS := $(addprefix $(OUT)/,$(TESTS)) $(OUT)/test_tls_trust $(OUT)/test_tls_timeout $(OUT)/test_ws_send $(OUT)/test_msgq $(SESSION_TESTS) $(OUT)/test_hap_crypto $(OUT)/test_hk_setup $(OUT)/test_hk_runloop $(OUT)/test_model $(OUT)/test_exchange $(OUT)/test_hk_mfi $(OUT)/test_hk_events $(OUT)/test_hk_accessories $(OUT)/test_hk_send_0 $(OUT)/test_hk_send_1 $(foreach m,server none,$(foreach s,0 1,$(OUT)/test_command_$(m)_$(s) $(OUT)/test_bridge_$(m)_$(s))) $(OUT)/test_zone_config $(OUT)/test_zone_random $(OUT)/test_schedule $(OUT)/test_manual $(OUT)/test_records $(OUT)/test_configure $(OUT)/test_configure_server $(OUT)/test_config_page $(OUT)/test_config_page_send $(OUT)/test_web_tcp $(OUT)/test_config_tcp $(OUT)/test_net_rx_4 $(OUT)/test_net_rx_6 $(OUT)/test_hk_tcp $(OUT)/test_matter $(OUT)/test_matter_random $(OUT)/test_matter_attacks $(OUT)/test_matter_week $(OUT)/test_matter_group $(OUT)/test_matter_event $(OUT)/test_page_update
# make run, and side by side make -j4 run: each test is a target of its own, run-<test>,
# such as run-test_store. All of them run even if one fails. The slow ones come first,
# so that none is left alone at the end.
SCRIPTS := test_server_tool test_server_mode test_channel_build test_restore_tool \
    test_restore_tcl test_upload_tool test_swd_stub test_identity_tool test_tls_trust test_flash_tool test_config_isolation test_log_page test_page_zones test_config_api test_ci_scripts
# These run as four programs each, which share the test that takes them longest.
PARTS   := 0 1 2 3
IN_PARTS := test_boot test_matter_attacks
PART_RUNS = $(foreach t,$(IN_PARTS),$(addprefix $t-,$(PARTS)))
SLOW    := test_server_tool $(PART_RUNS) test_matter test_matter_random test_matter_group test_devlist test_zone_random
RUNS    := $(filter-out test_tls_trust $(IN_PARTS),$(notdir $(PROGRAMS))) $(SCRIPTS)
CHECKS  := $(addprefix run-,$(SLOW) $(filter-out $(SLOW),$(RUNS)))
.PHONY: checks $(CHECKS) $(addprefix run-,$(IN_PARTS))
run:
	@if $(MAKE) -k --no-print-directory checks; then echo "host tests: all passed"; \
	else echo "host tests: FAILED"; exit 1; fi
checks: $(CHECKS) $(OUT)/framework-neutral.stamp
# The layer and parts checks alone, for CI's quick check.
.PHONY: layers
layers: $(OUT)/framework-neutral.stamp
# The lines of one test stay together.
MAKEFLAGS += --output-sync=target

$(addprefix run-,$(filter-out $(SCRIPTS),$(RUNS))): run-%: $(OUT)/%
	@$<
define in_parts
$(addprefix run-$1-,$(PARTS)): run-$1-%: $(OUT)/$1
	@$$< $$* $(words $(PARTS))
run-$1: $(addprefix run-$1-,$(PARTS))
endef
$(foreach t,$(IN_PARTS),$(eval $(call in_parts,$t)))
run-test_tls_trust: $(OUT)/test_tls_trust
	@./test_tls_trust.sh $< $(OUT)/tls-trust
run-test_identity_tool: identity-tool
	@./test_identity_tool.sh $(IDENTITY_TOOL) $(OUT)/identity-tool
run-test_server_tool: server-tool
	@./test_server_tool.sh $(SERVER_TOOL) $(OUT)/server-tool
run-test_upload_tool: $(OUT)/test_fwupd
	@./test_upload_tool.sh $< $(OUT)/upload-tool
run-test_swd_stub run-test_restore_tcl run-test_restore_tool run-test_flash_tool run-test_channel_build run-test_config_isolation run-test_log_page run-test_page_zones run-test_server_mode run-test_ci_scripts: run-test_%: | $(OUT)
	@./test_$*.sh $(OUT)/$(subst _,-,$*)

run-test_config_api: $(OUT)/config_serve
	@./test_config_api.sh $<

.PHONY: identity-tool server-tool
identity-tool:
	$(MAKE) -C $(ROOT)/tools/identity --no-print-directory
server-tool:
	$(MAKE) -C $(ROOT)/tools/server --no-print-directory

$(OUT):
	mkdir -p $@

$(OUT)/aes.o: $(MBEDTLS)/library/aes.c mbedtls_host_config.h | $(OUT)
	$(CC) $(MBEDTLS_CFLAGS) -c $< -o $@
$(OUT)/platform_util.o: $(MBEDTLS)/library/platform_util.c mbedtls_host_config.h | $(OUT)
	$(CC) $(MBEDTLS_CFLAGS) -c $< -o $@
$(OUT)/sx126x.o: $(SX126X)/sx126x.c | $(OUT)
	$(CC) -std=c11 -O1 -g -fsanitize=address,undefined -c $< -o $@
$(OUT)/sha256.o: $(MBEDTLS)/library/sha256.c mbedtls_host_config.h | $(OUT)
	$(CC) $(MBEDTLS_CFLAGS) -c $< -o $@

# The firmware's TLS against a self-signed server certificate as its only
# trust anchor (docs/install.md steps 3 and 7): a handshake in memory with
# the client of src/server/tls.c on mbedTLS built with src/tado_mbedtls_config.h
# (mbedtls_tls_config.h adds the test's server). The mbedTLS files are the
# firmware's list, read from cmake/CMakeLists.txt, plus the TLS 1.2 server.
# test_tls_trust.sh makes the certificates and runs it.
TLS_MBEDTLS := $(shell sed -n '/^set(MBEDTLS_SRCS/,/^)/s|.*/library/\(.*\)\.c$$|\1|p' \
                 $(ROOT)/cmake/CMakeLists.txt) ssl_tls12_server
TLS_OBJS    := $(addprefix $(OUT)/tls/,$(addsuffix .o,$(TLS_MBEDTLS)))
TLS_MBEDTLS_CFLAGS := -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
          -I. -I$(SRC) $(FW_INC) -I$(MBEDTLS)/include -DMBEDTLS_CONFIG_FILE='"mbedtls_tls_config.h"'
$(OUT)/tls:
	mkdir -p $@
$(OUT)/tls/%.o: $(MBEDTLS)/library/%.c mbedtls_tls_config.h $(SRC)/tado_mbedtls_config.h | $(OUT)/tls
	$(CC) $(TLS_MBEDTLS_CFLAGS) -c $< -o $@
$(OUT)/test_tls_trust: test_tls_trust.c test.h $(TLS_OBJS) | $(OUT)
	$(BUILD) $(TLS_MBEDTLS_CFLAGS) -Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion \
	    $< $(TLS_OBJS) -o $@

# The connection's time limits: src/server/tls.c itself (included by the test) over
# a fake TCP, with the same mbedTLS.
$(OUT)/test_tls_timeout: test_tls_timeout.c test.h $(SRC)/server/tls.c $(SRC)/server/tls.h shim/FreeRTOS.h shim/task.h shim/provision.h $(TLS_OBJS) | $(OUT)
	$(BUILD) $(TLS_MBEDTLS_CFLAGS) -std=gnu11 -Wall -Wextra -Werror -DSERVER_MODE_TADO=0 -DSERVER_MODE_NONE=0 -DBRIDGE_MODEL=0 -DSTATUS_PAGE=0 -DHOMEKIT=0 -DMATTER=0 \
	    -Ishim -I$(ROOT)/vendor/lwip/src/include $< $(TLS_OBJS) -o $@

# Sending over the WebSocket: src/server/ws.c itself, over a fake TLS.
$(OUT)/test_ws_send: test_ws_send.c test.h $(SRC)/server/ws.c $(SRC)/server/ws.h $(SRC)/server/ws_ping.c shim/FreeRTOS.h shim/task.h $(TLS_OBJS) | $(OUT)
	$(BUILD) $(TLS_MBEDTLS_CFLAGS) -std=gnu11 -Wall -Wextra -Werror -DSERVER_MODE_TADO=0 -DSERVER_MODE_NONE=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=1 \
	    -Ishim -I$(ROOT)/vendor/lwip/src/include $< $(SRC)/server/ws_ping.c $(TLS_OBJS) -o $@

# The session as a whole, src/server/session.c with all of its own code, over a
# scripted server and a pretend radio: for tanoclo and tado's cloud, each with
# the framework (_1) and without it (_0).
SESSION_SRCS := $(addprefix $(SRC)/,server/session.c server/session_req.c server/report.c \
    server/config_get.c server/bridge_cmd.c server/cloud_guard.c \
    server/joiner_report.c server/pair_request.c board/core.c board/devices.c board/image_report.c \
    pair_found.c pair_remote.c relay.c lowpan.c mac.c store.c) \
    $(addprefix $(FW)/core/,coap.c relay.c manage.c members.c uplink_hold.c)
$(SESSION_TESTS): $(OUT)/test_session_%: test_session.c test.h $(SESSION_SRCS) shim/FreeRTOS.h shim/task.h $(OUT)/platform_util.o | $(OUT)
	$(BUILD) $(filter-out -std=% -Wconversion -Wno-sign-conversion -Wundef -Wshadow,$(CFLAGS)) -std=gnu11 -Ishim \
	    -I$(ROOT)/vendor/lwip/src/include -DRADIO_TX_ALLOWED=1 -DRADIO_NET_CHANNEL=26 \
	    -DRADIO_PSA=1 -DRADIO_FP_COALESCE=1 -DSERVER_MODE_NONE=0 \
	    -DSERVER_MODE_TADO=$(if $(findstring tado,$*),1,0) -DBRIDGE_COORDINATOR=0 -DBRIDGE_MODEL=$(lastword $(subst _, ,$*)) -DSTATUS_PAGE=$(lastword $(subst _, ,$*)) \
	    -ffunction-sections -Wl,--gc-sections $< $(SESSION_SRCS) $(OUT)/platform_util.o -o $@

# The bridge framework's tests (docs/bridge.md) that link more than
# one of its parts.
FRAMEWORK_CFLAGS := -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Wall -Wextra -Werror -Wshadow -Wno-unused-parameter -I. $(FW_INC) -I$(FW) -I$(OUT)

# The model alone (bridge/model/device.h, zone.h).
MODEL_SRCS := $(FW)/model/device.c $(FW)/model/zone.c
$(OUT)/test_model: test_model.c test.h $(MODEL_SRCS) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) $< $(MODEL_SRCS) -o $@

# The exchange (bridge/messaging/exchange.h): the model from relayed messages.
EXCHANGE_SRCS := $(FW)/messaging/exchange.c $(FW)/model/device.c $(FW)/model/zone.c \
    $(FW)/storage/snapshot.c $(FW)/model/system.c $(FW)/bridge.c $(FW)/status/status_page.c \
    $(FW)/core/coap.c
$(OUT)/test_exchange: test_exchange.c test.h $(EXCHANGE_SRCS) $(FW)/bridge_configure.c | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -Wconversion -Wno-sign-conversion $< $(EXCHANGE_SRCS) $(FW)/bridge_configure.c -o $@

# What becomes of a command on the bridge, by the build: test_command_
# server or none, then BRIDGE_SEND.
COMMAND_TESTS := $(foreach m,server none,$(foreach s,0 1,$(OUT)/test_command_$(m)_$(s)))
$(COMMAND_TESTS): $(OUT)/test_command_%: test_command.c test.h $(FW)/command.c $(MODEL_SRCS) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_SEND=$(lastword $(subst _, ,$*)) \
	    -DBRIDGE_COORDINATOR=$(if $(findstring none,$*),1,0) $< $(MODEL_SRCS) -o $@

# The config page, compressed as in an image: config_html.S finds it by -I$(OUT).
PAGE_GZ := $(OUT)/config.html.gz
$(PAGE_GZ): $(FW)/config/config_html.sh $(FW)/config/config.html $(FW)/config/defaults.json | $(OUT)
	sh $< > $@.html
	gzip -9nc $@.html > $@
# SHA-256, as a board gives it.
BOARD_SHA := $(OUT)/board_sha256.o $(OUT)/sha256.o $(OUT)/platform_util.o

# The framework as a whole, on a board of plain RAM: its files, the CoAP codec
# and nothing else. Built as test_command is.
BRIDGE_TESTS := $(foreach m,server none,$(foreach s,0 1,$(OUT)/test_bridge_$(m)_$(s)))
# Managing the bridge (core/manage.c) has test_manage.
FRAMEWORK_SRCS := $(addprefix $(FW)/,$(filter-out core/manage.c,$(FRAMEWORK_NEUTRAL)) config/config_html.S)
$(BRIDGE_TESTS): $(OUT)/test_bridge_%: test_bridge.c test.h $(FRAMEWORK_SRCS) $(PAGE_GZ) $(BOARD_SHA) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -Wconversion -Wno-sign-conversion -DBRIDGE_SEND=$(lastword $(subst _, ,$*)) \
	    -DBRIDGE_COORDINATOR=$(if $(findstring none,$*),1,0) -DBRIDGE_RECORDS=$(if $(filter none_1,$*),1,0) \
	    -DBRIDGE_PROTOCOL_KVS=$(if $(filter server_1 none_0,$*),1,0) $< \
	    $(if $(findstring none,$*),$(FRAMEWORK_SRCS),$(filter-out $(FW)/coordinator/%,$(FRAMEWORK_SRCS))) $(BOARD_SHA) -o $@

# The config page's requests and lock (bridge/include/config_page.h) over a made-up home.
CONFIG_SRCS := $(addprefix $(FW)/config/,config_access.c config_change.c config_edit.c config_json.c config_html.S config_lock.c config_page.c config_schedule.c config_state.c config_status.c)
HOME_SRCS   := $(addprefix $(FW)/config/,config_access.c config_state.c config_schedule.c config_json.c)
# board_sha256_get(), as the boards have it.
$(OUT)/board_sha256.o: board_sha256.c mbedtls_host_config.h | $(OUT)
	$(CC) $(MBEDTLS_CFLAGS) $(FW_INC) -c $< -o $@
# Also as a build that sends commands.
$(OUT)/test_config_page $(OUT)/test_config_page_send: test_config_page.c test_config_api.c test_config_edit.c test.h $(CONFIG_SRCS) $(PAGE_GZ) $(BOARD_SHA) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -DBRIDGE_SEND=$(if $(findstring _send,$@),1,0) -Wconversion -Wno-sign-conversion $< $(CONFIG_SRCS) $(BOARD_SHA) -o $@

# Setting up zones with no server, with the exchange's test for its ports.
SCHEDULE_SRCS := $(FW)/coordinator/schedule.c $(FW)/coordinator/manual.c $(FW)/coordinator/time_zone.c $(FW)/storage/flash_pair.c $(FW)/storage/flash_wipe.c $(FW)/storage/schedule_store.c
# What changes the home, beside the schedules themselves.
CONFIGURE_SRCS := $(FW)/bridge_configure.c $(FW)/coordinator/zone_config.c $(FW)/coordinator/utc_clock.c
$(OUT)/test_zone_config: test_zone_config.c test_exchange.c test.h $(HOME_SRCS) $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(BOARD_SHA) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -Wconversion -Wno-sign-conversion $< $(HOME_SRCS) $(EXCHANGE_SRCS) \
	    $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(BOARD_SHA) -o $@

# The page itself, in a browser over the real framework and a made-up home. Not a test:
#   make config-serve && ../../build/host-tests-psa/config_serve
.PHONY: config-serve
config-serve: $(OUT)/config_serve
$(OUT)/config_serve: config_serve.c test_zone_random.c test_zone_config.c test_exchange.c test.h $(CONFIG_SRCS) $(PAGE_GZ) $(BOARD_SHA) $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(FW)/command.c | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -DBRIDGE_SEND=1 -Wno-unused-function $< $(CONFIG_SRCS) $(EXCHANGE_SRCS) \
	    $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(FW)/command.c $(BOARD_SHA) -o $@

# The same with changes at random. More of them: test_zone_random <first seed> <seeds>.
$(OUT)/test_zone_random: test_zone_random.c test_zone_config.c test_exchange.c test.h $(HOME_SRCS) $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(BOARD_SHA) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -Wconversion -Wno-sign-conversion $< $(HOME_SRCS) $(EXCHANGE_SRCS) \
	    $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(BOARD_SHA) -o $@

# The zones' schedules, over the real exchange and a flash that can lose power.
$(OUT)/test_schedule: test_schedule.c test_exchange.c test.h $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -Wconversion \
	    -Wno-sign-conversion $< $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) -o $@

# When a manual change ends, with the commands as they are.
$(OUT)/test_manual: test_manual.c test_schedule.c test_exchange.c test.h $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(FW)/command.c | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -DBRIDGE_SEND=1 -Wconversion \
	    -Wno-sign-conversion -Wno-unused-function -Wno-unused-variable $< $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(CONFIGURE_SRCS) $(FW)/command.c -o $@

# A local protocol's records, on a flash that can lose power.
RECORDS_SRCS := $(FW)/storage/records.c $(FW)/storage/flash_pair.c $(FW)/storage/flash_wipe.c
$(OUT)/test_records: test_records.c test.h $(RECORDS_SRCS) | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -DBRIDGE_RECORDS=1 -Wconversion -Wno-sign-conversion \
	    $< $(RECORDS_SRCS) -o $@

# How a local protocol configures the home: over the coordinator with no server, and
# beside a server with nothing of it linked.
$(OUT)/test_configure: test_configure.c test_schedule.c test_exchange.c test.h $(EXCHANGE_SRCS) $(SCHEDULE_SRCS) $(FW)/coordinator/zone_config.c $(FW)/coordinator/utc_clock.c $(FW)/bridge_configure.c | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -DBRIDGE_COORDINATOR=1 -Wconversion \
	    -Wno-sign-conversion -Wno-unused-function -Wno-unused-variable $< $(EXCHANGE_SRCS) \
	    $(SCHEDULE_SRCS) $(FW)/coordinator/zone_config.c \
	    $(FW)/coordinator/utc_clock.c -o $@
$(OUT)/test_configure_server: test_configure.c test_exchange.c test.h $(EXCHANGE_SRCS) $(FW)/bridge_configure.c | $(OUT)
	$(BUILD) $(FRAMEWORK_CFLAGS) -Wconversion \
	    -Wno-sign-conversion -Wno-unused-function $< $(EXCHANGE_SRCS) $(FW)/bridge_configure.c -o $@

# The status page's port (src/web/web_tcp.c), over the real lwIP
# with the options of a BRIDGE_MODEL=1 image, and room for the test's
# clients beside the page's connection.
LWIP          := $(ROOT)/vendor/lwip/src
WEB_LWIP   := $(addprefix $(LWIP)/core/,init.c def.c inet_chksum.c ip.c mem.c memp.c netif.c \
    pbuf.c stats.c sys.c tcp.c tcp_in.c tcp_out.c timeouts.c udp.c dns.c \
    ipv4/acd.c ipv4/dhcp.c ipv4/etharp.c ipv4/icmp.c ipv4/igmp.c ipv4/ip4.c ipv4/ip4_addr.c) \
    $(LWIP)/netif/ethernet.c
$(OUT)/test_web_tcp: test_web_tcp.c test.h $(SRC)/web/web_tcp.c $(FW)/include/status_page.h $(SRC)/lwipopts.h | $(OUT)
	$(BUILD) -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -Wall -Wextra -Werror \
	    -Wno-unused-parameter -Wno-address -DHOMEKIT=0 -DMATTER=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=1 -DMEMP_NUM_TCP_PCB=4 \
	    -DSERVER_MODE_NONE=0 -DSERVER_MODE_TADO=1 \
	    -I. -I$(SRC) $(FW_INC) -I$(LWIP)/include $< $(SRC)/web/web_tcp.c $(WEB_LWIP) -o $@
# The same port with the config page in the image.
$(OUT)/test_config_tcp: test_web_tcp.c page_stubs.h test.h $(SRC)/web/web_tcp.c $(CONFIG_SRCS) $(PAGE_GZ) $(SRC)/lwipopts.h | $(OUT)
	$(BUILD) -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -Wall -Wextra -Werror \
	    -Wno-unused-parameter -Wno-address -DHOMEKIT=0 -DMATTER=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=0 \
	    -DMEMP_NUM_TCP_PCB=4 -DSERVER_MODE_NONE=1 -DSERVER_MODE_TADO=0 -DBRIDGE_COORDINATOR=1 \
	    -I. -I$(SRC) $(FW_INC) -I$(FW) -I$(OUT) -I$(LWIP)/include $< $(SRC)/web/web_tcp.c \
	    $(FW)/config/config_html.S $(FW)/config/config_lock.c $(FW)/config/config_page.c $(WEB_LWIP) -o $@

# Frames from the Ethernet chip to lwIP (src/net_rx.c), with 4 and with 6 receive
# buffers. NET_RX=-DNET_RX_WAIT_PASSES=0 builds it as it was before frames waited,
# for "test_net_rx_6 compare" (docs/design.md "When no receive buffer is free"); its checks fail then.
$(OUT)/test_net_rx_4 $(OUT)/test_net_rx_6: $(OUT)/test_net_rx_%: test_net_rx.c test.h net_rx/lwipopts.h $(SRC)/net_rx.c $(SRC)/net_rx.h $(SRC)/enc28j60.h $(SRC)/lwipopts.h | $(OUT)
	$(BUILD) -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -Wall -Wextra -Werror \
	    -Wno-unused-parameter -Wno-address -DHOMEKIT=0 -DMATTER=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=0 -DBUFFERS=$* \
	    -DSERVER_MODE_NONE=0 -DSERVER_MODE_TADO=0 $(NET_RX) \
	    -I. -Inet_rx -I$(SRC) -I$(LWIP)/include $< $(SRC)/net_rx.c $(WEB_LWIP) -o $@

# An update from the config page (bridge/config/config_page.c) with the real update logic, and the
# bootloader and flash models of test_fwupd.c, which it includes.
PAGE_UPDATE_SRCS := $(addprefix $(SRC)/,fwupd.c store.c fwimg.c boot/bootctl.c ../bridge/core/coap.c \
    ../bridge/core/manage.c ../bridge/config/config_page.c ../bridge/config/config_lock.c)
$(OUT)/test_page_update: test_page_update.c page_stubs.h test_fwupd.c test.h $(PAGE_UPDATE_SRCS) $(PAGE_GZ) $(FRAMEWORK_HDRS) $(TLS_OBJS) | $(OUT)
	$(BUILD) $(TLS_MBEDTLS_CFLAGS) -std=gnu11 -DRADIO_NET_CHANNEL=26 -DRADIO_TX_ALLOWED=1 \
	    -DSERVER_MODE_TADO=0 -DSERVER_MODE_NONE=1 -DBRIDGE_COORDINATOR=1 -DHOMEKIT=0 -DMATTER=0 -DBRIDGE_MODEL=1 -DSTATUS_PAGE=0 \
	    $(FW_INC) -I$(FW) -I$(OUT) -I$(SRC)/boot $< $(PAGE_UPDATE_SRCS) $(FW)/config/config_html.S $(TLS_OBJS) -o $@

# The HomeKit ADK's crypto backend ported to mbedTLS 3.6
# (src/homekit/hap_crypto_mbedtls3.c, docs/homekit.md): Apple's crypto test
# and the RFC 6070 PBKDF2 vectors, against the firmware's mbedTLS sources
# with the HomeKit additions (src/homekit/homekit_mbedtls_config.h). The ADK
# is third-party code and is built without our warning set, as mbedTLS is;
# its Mock platform supplies the log, clock and random number sources.
HK_ADK      := $(ROOT)/vendor/HomeKitADK
HK_MBEDTLS  := $(sort $(TLS_MBEDTLS) sha512 hkdf chacha20 poly1305 chachapoly pkcs5)
HK_MB_OBJS  := $(addprefix $(OUT)/hk/mbedtls_,$(addsuffix .o,$(HK_MBEDTLS)))
HK_ADK_SRCS := PAL/HAPAssert.c PAL/HAPBase+Crypto.c PAL/HAPBase+Double.c PAL/HAPBase+Float.c \
               PAL/HAPBase+Int.c PAL/HAPBase+MACAddress.c PAL/HAPBase+RawBuffer.c \
               PAL/HAPBase+Sha1Checksum.c PAL/HAPBase+String.c PAL/HAPBase+UTF8.c PAL/HAPLog.c \
               PAL/Mock/HAPPlatformAbort.c PAL/Mock/HAPPlatformClock.c PAL/Mock/HAPPlatformLog.c \
               PAL/Mock/HAPPlatformRandomNumber.c PAL/Mock/HAPPlatformTimer.c
HK_CFLAGS   := -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
               -DHAP_TESTING -DHAP_LOG_LEVEL=0 -DBRIDGE_MODEL=1 -DBRIDGE_PROTOCOL_KVS=1 -DSTATUS_PAGE=1 -I. $(FW_INC) -I$(SRC) -I$(SRC)/homekit -I$(MBEDTLS)/include \
               -I$(HK_ADK) -I$(HK_ADK)/HAP -I$(HK_ADK)/PAL -I$(HK_ADK)/PAL/Mock \
               -I$(HK_ADK)/PAL/Crypto/MbedTLS -I$(HK_ADK)/External/HTTP \
               -I$(HK_ADK)/External/JSON -I$(HK_ADK)/External/Base64 \
               -DMBEDTLS_CONFIG_FILE='"homekit_mbedtls_config.h"'
$(OUT)/hk:
	mkdir -p $@
$(OUT)/hk/mbedtls_%.o: $(MBEDTLS)/library/%.c $(SRC)/homekit/homekit_mbedtls_config.h $(SRC)/tado_mbedtls_config.h | $(OUT)/hk
	$(CC) $(HK_CFLAGS) -c $< -o $@
$(OUT)/test_hap_crypto: test_hap_crypto.c test.h $(SRC)/homekit/hap_crypto_mbedtls3.c $(SRC)/homekit/hap_crypto_port.h $(SRC)/homekit/homekit_mbedtls_config.h $(HK_MB_OBJS) | $(OUT)
	$(BUILD) $(HK_CFLAGS) $< $(SRC)/homekit/hap_crypto_mbedtls3.c $(addprefix $(HK_ADK)/,$(HK_ADK_SRCS)) \
	    $(HK_MB_OBJS) -o $@

# The setup information over the real store and the real SRP
# (src/homekit/hk_pal.c, which the test includes). Its platform functions
# take the place of the Mock's.
HK_SETUP_ADK := $(filter-out PAL/Mock/HAPPlatformAbort.c PAL/Mock/HAPPlatformLog.c \
                PAL/Mock/HAPPlatformRandomNumber.c,$(HK_ADK_SRCS)) HAP/HAPAccessorySetup.c
$(OUT)/test_hk_setup: test_hk_setup.c test.h $(addprefix $(SRC)/homekit/,hk_pal.c hk_pal.h hap_crypto_mbedtls3.c) $(FW)/storage/kvs.c $(HK_MB_OBJS) | $(OUT)
	$(BUILD) $(HK_CFLAGS) -I$(FW) -Ishim -ffunction-sections -Wl,--gc-sections $< $(FW)/storage/kvs.c $(SRC)/homekit/hap_crypto_mbedtls3.c \
	    $(addprefix $(HK_ADK)/,$(HK_SETUP_ADK)) $(HK_MB_OBJS) -o $@

# The ADK's run loop, timers and clock (src/homekit/hk_runloop.h), against
# the ADK's headers and its Mock log and abort; our warning set as for our
# other sources.
HK_PAL_BASE := PAL/HAPAssert.c PAL/HAPLog.c PAL/HAPBase+RawBuffer.c PAL/HAPBase+String.c \
               PAL/HAPBase+Int.c PAL/HAPBase+UTF8.c PAL/HAPBase+Double.c PAL/HAPBase+Float.c \
               PAL/Mock/HAPPlatformAbort.c PAL/Mock/HAPPlatformLog.c
$(OUT)/test_hk_runloop: test_hk_runloop.c test.h $(SRC)/homekit/hk_runloop.c $(SRC)/homekit/hk_runloop.h | $(OUT)
	$(BUILD) $(HK_CFLAGS) -Wall -Wextra -Werror -Wshadow -Wno-unused-parameter \
	    -ffunction-sections -Wl,--gc-sections $< $(SRC)/homekit/hk_runloop.c \
	    $(addprefix $(HK_ADK)/,$(HK_PAL_BASE)) -o $@

# The accessories over the model (src/homekit/hk_device_db.h), with the
# ADK's accessory validation.
HK_ACC_SRCS   := $(MODEL_SRCS) $(addprefix $(SRC)/homekit/,hk_device_db.c hk_db.c)
HK_MODEL_ADK  := HAP/HAPAccessoryValidation.c HAP/HAPCharacteristic.c HAP/HAPCharacteristicTypes.c \
                 HAP/HAPServiceTypes.c HAP/HAPUUID.c HAP/HAPRequestHandlers+AccessoryInformation.c \
                 HAP/HAPVersion.c PAL/HAPBase+Crypto.c
$(OUT)/test_hk_accessories: test_hk_accessories.c test.h $(HK_ACC_SRCS) | $(OUT)
	$(BUILD) $(HK_CFLAGS) -I$(FW) -DBRIDGE_COORDINATOR=1 -DSERVER_MODE_NONE=1 -DSERVER_MODE_TADO=0 -Wall -Wextra -Werror -Wshadow -Wno-unused-parameter \
	    -ffunction-sections -fdata-sections -Wl,--gc-sections $< $(HK_ACC_SRCS) \
	    $(addprefix $(HK_ADK)/,$(HK_MODEL_ADK) $(HK_PAL_BASE)) -o $@

# A HomeKit write through bridge/command.c, by BRIDGE_SEND.
HK_SEND_TESTS := $(OUT)/test_hk_send_0 $(OUT)/test_hk_send_1
$(HK_SEND_TESTS): $(OUT)/test_hk_send_%: test_hk_send.c test_hk_accessories.c test_command.c test.h $(FW)/command.c $(HK_ACC_SRCS) | $(OUT)
	$(BUILD) $(HK_CFLAGS) -I$(FW) -Ishim -DBRIDGE_COORDINATOR=0 -DBRIDGE_SEND=$* -DSERVER_MODE_NONE=0 -DSERVER_MODE_TADO=0 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -Wno-unused-function -ffunction-sections -fdata-sections -Wl,--gc-sections $< $(HK_ACC_SRCS) \
	    $(addprefix $(HK_ADK)/,$(HK_MODEL_ADK) $(HK_PAL_BASE)) -o $@

# The Matter stack (matter/, docs/matter.md), against public test data and a
# small app in the test, over the firmware's mbedTLS and its options and a
# made-up home in the framework's tables (matter/home.h). For real
# controllers: matter/build.sh, and matter/measure.sh for stack and heap.
MATTER_MBEDTLS := $(sort $(TLS_MBEDTLS) ccm hkdf pkcs5)
MATTER_CFLAGS  := -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DMATTER=1 \
                  -DBRIDGE_COORDINATOR=1 -DBRIDGE_SEND=1 $(FW_INC) -I$(FW) -I. -I$(SRC) -I$(ROOT)/matter -I$(ROOT)/matter/include -I$(MBEDTLS)/include \
                  -DMBEDTLS_CONFIG_FILE='"tado_mbedtls_config.h"'
$(OUT)/matter:
	mkdir -p $@
$(OUT)/matter/%.o: $(MBEDTLS)/library/%.c $(SRC)/tado_mbedtls_config.h | $(OUT)/matter
	$(CC) $(MATTER_CFLAGS) -c $< -o $@
MATTER_HOME := matter/home.c $(MODEL_SRCS) $(SCHEDULE_SRCS) $(FW)/command.c
# The stack in one piece, with all its variables in two sections of their own: the
# test puts them back to what they were at the start, as a restart does.
MATTER_STACK := $(patsubst $(ROOT)/matter/%.c,$(OUT)/matter/stack/%.o,$(wildcard $(ROOT)/matter/*.c))
$(OUT)/matter/stack/%.o: $(ROOT)/matter/%.c $(wildcard $(ROOT)/matter/*.h $(ROOT)/matter/include/*.h $(FW)/include/*.h) | $(OUT)/matter
	mkdir -p $(@D)
	$(CC) $(MATTER_CFLAGS) -Wall -Wextra -Werror -Wundef -Wshadow -c $< -o $@
$(OUT)/matter/stack.o: $(MATTER_STACK)
	ld -r -o $@ $^
	objcopy --rename-section .bss=mt_zero,alloc,load,data,contents --rename-section .data=mt_data $@
$(OUT)/test_matter: test_matter.c test.h matter/vectors.h matter/home.h $(MATTER_HOME) $(OUT)/matter/stack.o $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) | $(OUT)
	$(BUILD) $(MATTER_CFLAGS) -Wall -Wextra -Werror -Wundef -Wshadow $< $(MATTER_HOME) $(OUT)/matter/stack.o \
	    $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) -o $@
# Random bad messages. More of them: test_matter_random <first seed> <seeds>.
$(OUT)/test_matter_random: test_matter_random.c test_matter_event.c test_matter_week.c test_matter_group.c test_matter.c test.h matter/vectors.h matter/home.h $(MATTER_HOME) $(OUT)/matter/stack.o $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) | $(OUT)
	$(BUILD) $(MATTER_CFLAGS) -Wall -Wextra -Werror -Wundef -Wshadow -Wno-unused-function $< $(MATTER_HOME) $(OUT)/matter/stack.o \
	    $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) -o $@
$(OUT)/test_matter_attacks: test_matter_attacks.c test_matter.c test.h matter/vectors.h matter/home.h $(MATTER_HOME) $(OUT)/matter/stack.o $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) | $(OUT)
	$(BUILD) $(MATTER_CFLAGS) -Wall -Wextra -Werror -Wundef -Wshadow -Wno-unused-function $< $(MATTER_HOME) $(OUT)/matter/stack.o \
	    $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) -o $@
$(OUT)/test_matter_week: test_matter_week.c test_matter.c test.h matter/vectors.h matter/home.h $(MATTER_HOME) $(OUT)/matter/stack.o $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) | $(OUT)
	$(BUILD) $(MATTER_CFLAGS) -Wall -Wextra -Werror -Wundef -Wshadow -Wno-unused-function $< $(MATTER_HOME) $(OUT)/matter/stack.o \
	    $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) -o $@
$(OUT)/test_matter_group: test_matter_group.c test_matter.c test.h matter/vectors.h matter/home.h $(MATTER_HOME) $(OUT)/matter/stack.o $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) | $(OUT)
	$(BUILD) $(MATTER_CFLAGS) -Wall -Wextra -Werror -Wundef -Wshadow -Wno-unused-function $< $(MATTER_HOME) $(OUT)/matter/stack.o \
	    $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) -o $@
$(OUT)/test_matter_event: test_matter_event.c test_matter_week.c test_matter.c test.h matter/vectors.h matter/home.h $(MATTER_HOME) $(OUT)/matter/stack.o $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) | $(OUT)
	$(BUILD) $(MATTER_CFLAGS) -Wall -Wextra -Werror -Wundef -Wshadow -Wno-unused-function $< $(MATTER_HOME) $(OUT)/matter/stack.o \
	    $(addprefix $(OUT)/matter/,$(addsuffix .o,$(filter-out ssl% x509%,$(MATTER_MBEDTLS)))) -o $@

# HomeKit's streams over the same lwIP; memory for two connections, one stream.
$(OUT)/test_hk_tcp: test_hk_tcp.c test.h $(SRC)/homekit/hk_tcp.c $(SRC)/homekit/hk_tcp.h $(SRC)/homekit/hk_config.h $(SRC)/lwipopts.h | $(OUT)
	$(BUILD) -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -Wall -Wextra -Werror \
	    -Wno-unused-parameter -Wno-address -DHOMEKIT=1 -DMATTER=0 -DHK_IP_SESSIONS=2u -DBRIDGE_MODEL=1 -DSTATUS_PAGE=1 \
	    -DSERVER_MODE_NONE=0 -DSERVER_MODE_TADO=1 -DHAP_LOG_LEVEL=0 -ffunction-sections -Wl,--gc-sections \
	    -I. $(FW_INC) -I$(SRC) -I$(SRC)/homekit -isystem $(HK_ADK)/PAL -isystem $(HK_ADK)/HAP -I$(LWIP)/include \
	    $< $(HK_ADK)/PAL/HAPAssert.c $(WEB_LWIP) -o $@

# The MFi coprocessor (src/homekit/hk_mfi.h): the probe and the
# read-and-sign rule, over a fake chip.
$(OUT)/test_hk_mfi: test_hk_mfi.c test.h $(SRC)/homekit/hk_mfi.c $(SRC)/homekit/hk_mfi.h | $(OUT)
	$(BUILD) $(HK_CFLAGS) -Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion \
	    -Wno-unused-parameter $< $(SRC)/homekit/hk_mfi.c -o $@

# patches/HomeKitADK: the patched HAPIPAccessoryServer.c
# built into the test (test_hk_events.c), on the device accessories. The
# ADK is copied and patched as cmake/CMakeLists.txt does it; the test
# stands in for what a session needs beyond the subscription bits. The
# server file names the whole ADK (its transport table), so symbols the
# test never reaches are left unresolved rather than linked in: a call to
# one would fail the test at once.
HK_PATCHES   := $(sort $(wildcard $(ROOT)/patches/HomeKitADK/*.patch))
HK_PATCHED   := $(OUT)/hk-adk
HK_EVENTS_ADK := HAP/HAPCharacteristic.c HAP/HAPIPCharacteristic.c HAP/HAPCharacteristicTypes.c \
                 HAP/HAPServiceTypes.c HAP/HAPUUID.c HAP/HAPRequestHandlers+AccessoryInformation.c \
                 HAP/HAPVersion.c PAL/HAPBase+Crypto.c $(HK_PAL_BASE)
$(HK_PATCHED)/.stamp: $(HK_PATCHES) | $(OUT)
	rm -rf $(HK_PATCHED) && mkdir -p $(HK_PATCHED)
	cp -r $(HK_ADK)/HAP $(HK_ADK)/PAL $(HK_PATCHED)/
	for p in $(HK_PATCHES); do patch -s -p1 --forward -d $(HK_PATCHED) < $$p || exit 1; done
	touch $@
$(OUT)/test_hk_events: test_hk_events.c test.h $(HK_ACC_SRCS) $(HK_PATCHED)/.stamp | $(OUT)
	$(BUILD) -I$(HK_PATCHED)/HAP -I$(HK_PATCHED)/PAL $(HK_CFLAGS) -I$(FW) -Wno-unused-function \
	    -ffunction-sections -fdata-sections -Wl,--gc-sections \
	    -Wl,--unresolved-symbols=ignore-in-object-files $< $(HK_ACC_SRCS) \
	    $(addprefix $(HK_PATCHED)/,$(HK_EVENTS_ADK)) $(HK_ADK)/External/HTTP/util_http_reader.c -o $@

# The queue between two tasks that run at once: the thread sanitizer, which
# excludes the address one.
$(OUT)/test_msgq: test_msgq.c test.h $(SRC)/msgq.c $(SRC)/msgq.h | $(OUT)
	$(BUILD) -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=thread -pthread -I. -I$(SRC) $< $(SRC)/msgq.c -o $@

.SECONDEXPANSION:
$(OUT)/test_%: $$(or $$(test_$$*_MAIN),test_$$*.c) test.h Makefile $$(addprefix $(SRC)/,$$(test_$$*_SRCS)) $$(test_$$*_DEPS) $(AES_OBJS) | $(OUT)
	$(BUILD) $(CFLAGS) $(test_$*_CFLAGS) -DRADIO_TX_ALLOWED=$(if $(test_$*_TX),$(test_$*_TX),1) \
	    -DRADIO_NET_CHANNEL=26 \
	    -DSERVER_MODE_TADO=$(or $(test_$*_MODE),0) -DSERVER_MODE_NONE=$(or $(test_$*_NONE),0) \
	    -DBRIDGE_RECORDS=$(or $(test_$*_RECORDS),0) \
	    -DHOMEKIT=0 -DMATTER=0 -DBRIDGE_MODEL=$(or $(test_$*_MODEL),0) -DSTATUS_PAGE=$(or $(test_$*_MODEL),0) \
	    -DRADIO_PSA=$(or $(test_$*_PSA),$(RADIO_PSA)) \
	    -DRADIO_FP_COALESCE=$(or $(test_$*_FP),$(RADIO_FP_COALESCE)) \
	    -DTEST_NAME='"test_$*"' \
	    $< $(addprefix $(SRC)/,$(test_$*_SRCS)) $(AES_OBJS) -lm -o $@

# The headers of each program, as its last build noted them. A program without the
# note is built again, as is one whose header is gone.
$(foreach p,$(PROGRAMS),$(if $(wildcard $p.d),,$(eval $p: again)))
.PHONY: again
again:
$(PROGRAMS): Makefile
%.h: ;
-include $(wildcard $(OUT)/*.d)
