BINARY			?= tado-bridge
DEVICE			?= STM32F411CE
BUILD_TYPE 		?= Release
BUILD_DIR		?= build
FIRMWARE		?= $(BUILD_DIR)/$(BINARY).elf
# The bootloader (#24), built with the application by the same CMake run.
BOOTLOADER		:= $(BUILD_DIR)/$(BINARY)-boot.elf
# Radio transmitter (cmake/CMakeLists.txt, owner decision 2026-11-17):
# 1 builds it in (test channel only), 0 a receive-only image.
RADIO_TX_ALLOWED	?= 1
ifeq ($(filter 0 1,$(RADIO_TX_ALLOWED)),)
$(error RADIO_TX_ALLOWED must be 0 or 1, not '$(RADIO_TX_ALLOWED)')
endif
# Network channel (stage P7.1, cmake/CMakeLists.txt, src/txgate.h): the one
# channel the image transmits on, default 16. Channel 26, the protected
# channel of the owner's stock network, needs RADIO_ALLOW_CH26=1 as well
# (CLAUDE.md hard rule and its P7.1 exception), so that no one-word slip
# builds a channel-26 image.
RADIO_NET_CHANNEL	?= 16
RADIO_ALLOW_CH26	?= 0
ifeq ($(filter 0 1,$(RADIO_ALLOW_CH26)),)
$(error RADIO_ALLOW_CH26 must be 0 or 1, not '$(RADIO_ALLOW_CH26)')
endif
ifeq ($(RADIO_NET_CHANNEL),26)
ifneq ($(RADIO_ALLOW_CH26),1)
$(error RADIO_NET_CHANNEL=26 is the protected channel, the owner's stock tado network (CLAUDE.md hard rule). A stage P7.1 channel-26 image needs RADIO_ALLOW_CH26=1 as well, and the P7.1 gates before it is flashed (docs/bench-radio.md "P7.1 channel 26, plan"))
endif
else ifeq ($(RADIO_ALLOW_CH26),1)
$(error RADIO_ALLOW_CH26=1 is for RADIO_NET_CHANNEL=26 only, not '$(RADIO_NET_CHANNEL)')
endif
# Radio access mode (stage S4, #80; src/psa.h, cmake/CMakeLists.txt): 1
# polite spectrum access, 0 the 1 % duty cycle. On by default (owner
# decision 2026-12-16, #87), except in a channel-26 build, whose default is
# 0: the protected channel's rules do not change, and an explicit
# RADIO_PSA=1 with channel 26 is refused below.
RADIO_PSA		?= $(if $(filter 26,$(RADIO_NET_CHANNEL)),0,1)
ifeq ($(filter 0 1,$(RADIO_PSA)),)
$(error RADIO_PSA must be 0 or 1, not '$(RADIO_PSA)')
endif
ifeq ($(RADIO_PSA)-$(RADIO_NET_CHANNEL),1-26)
$(error RADIO_PSA=1 is not for a channel-26 build: the protected channel's rules do not change (CLAUDE.md hard rules))
endif
# Frame Pending follow-ups (#76, S3-5; src/csl.h, cmake/CMakeLists.txt):
# 1 sends a device's next queued frame right after its Enhanced ACK to a
# frame with Frame Pending, without a train; 0 sends every frame behind a
# train. On by default (owner decision 2026-12-19, #76), except in a
# channel-26 build, whose default is 0: the protected channel's behaviour
# does not change, and an explicit RADIO_FP_COALESCE=1 with channel 26 is
# refused below, as RADIO_PSA.
RADIO_FP_COALESCE	?= $(if $(filter 26,$(RADIO_NET_CHANNEL)),0,1)
ifeq ($(filter 0 1,$(RADIO_FP_COALESCE)),)
$(error RADIO_FP_COALESCE must be 0 or 1, not '$(RADIO_FP_COALESCE)')
endif
ifeq ($(RADIO_FP_COALESCE)-$(RADIO_NET_CHANNEL),1-26)
$(error RADIO_FP_COALESCE=1 is not for a channel-26 build: the protected channel's behaviour does not change (CLAUDE.md hard rules))
endif
# The image descriptor's fw_version (#24, cmake/CMakeLists.txt FW_VERSION).
FW_VERSION		?= 0
# Server mode (P8.1 stage 1, #45; cmake/CMakeLists.txt SERVER_MODE): tanoclo
# (default) or tado, tado's cloud directly, which needs tado's root CA from
# the owner's P0 backup, outside git: SERVER_CA_PEM=<path>. SERVER_CA_PEM,
# when given, wins over config/local.cmake in either mode.
# HomeKit (docs/homekit.md, cmake/CMakeLists.txt HOMEKIT): 0 (default) or 1.
HOMEKIT			?= 0
ifeq ($(filter 0 1,$(HOMEKIT)),)
$(error HOMEKIT must be 0 or 1, not '$(HOMEKIT)')
endif
# Matter (docs/matter.md): 0 (default) or 1. In place of HomeKit, and with no
# server. Steps M1 to M5 and M7, not for use in a home before M8.
MATTER			?= 0
ifeq ($(filter 0 1,$(MATTER)),)
$(error MATTER must be 0 or 1, not '$(MATTER)')
endif
# HomeKit connections at once (src/homekit/hk_config.h): 1 (default, as
# stock) or 2, for a home hub and Home Assistant side by side.
HK_SESSIONS		?= 1
ifeq ($(filter 1 2,$(HK_SESSIONS)),)
$(error HK_SESSIONS must be 1 or 2, not '$(HK_SESSIONS)')
endif
SERVER_MODE		?= tanoclo
# The bridge framework's model (docs/bridge-interfaces.md "Choosing them",
# cmake/CMakeLists.txt BRIDGE_MODEL): 0 (default) or 1. With no server, and
# under HomeKit, it is always there. The names it had before stop the build,
# so that none is made without it by mistake.
ifneq ($(origin BRIDGE_FRAMEWORK),undefined)
$(error BRIDGE_FRAMEWORK is now BRIDGE_MODEL)
endif
ifneq ($(origin LOCAL_FRAMEWORK),undefined)
$(error LOCAL_FRAMEWORK is now BRIDGE_MODEL)
endif
ifneq ($(origin LOCAL_SEND),undefined)
$(error LOCAL_SEND is now BRIDGE_SEND)
endif
BRIDGE_MODEL	?= $(if $(filter none,$(SERVER_MODE))$(filter 1,$(HOMEKIT)),1,0)
ifeq ($(filter 0 1,$(BRIDGE_MODEL)),)
$(error BRIDGE_MODEL must be 0 or 1, not '$(BRIDGE_MODEL)')
endif
ifeq ($(HOMEKIT)$(BRIDGE_MODEL),10)
$(error HOMEKIT=1 needs BRIDGE_MODEL=1, which is then the default)
endif
# The page on port 80. With no server it is always the config page, for the rooms
# and devices (docs/config-page.md). With one it is the status page, which shows
# the model and comes with it; STATUS_PAGE=0 leaves that out.
STATUS_PAGE		?= $(if $(filter none,$(SERVER_MODE)),0,$(BRIDGE_MODEL))
ifeq ($(filter 0 1,$(STATUS_PAGE)),)
$(error STATUS_PAGE must be 0 or 1, not '$(STATUS_PAGE)')
endif
ifeq ($(STATUS_PAGE)$(BRIDGE_MODEL),10)
$(error STATUS_PAGE=1 needs BRIDGE_MODEL=1: the page shows the model)
endif
ifeq ($(STATUS_PAGE)$(SERVER_MODE),1none)
$(error STATUS_PAGE=1 needs a server: with none the config page is in its place)
endif
# Commands of the bridge framework sent to the devices (bridge/messaging/exchange.h
# "Commands"): 0 (default) logs and refuses them; 1 pushes each to the zone's
# owner, which reports it to the server. Only with BRIDGE_MODEL=1.
BRIDGE_SEND		?= 0
ifeq ($(filter 0 1,$(BRIDGE_SEND)),)
$(error BRIDGE_SEND must be 0 or 1, not '$(BRIDGE_SEND)')
endif
ifeq ($(BRIDGE_SEND)$(BRIDGE_MODEL),10)
$(error BRIDGE_SEND=1 needs BRIDGE_MODEL=1: the commands it sends are the model's)
endif
# SERVER_MODE=none: the owner's public key for updates over the home
# network, as tools/update/upload.py keygen prints it (docs/coordinator.md).
UPDATE_KEY		?=
SERVER_CA_PEM	?=
ifeq ($(filter tanoclo tado none,$(SERVER_MODE)),)
$(error SERVER_MODE must be tanoclo, tado or none, not '$(SERVER_MODE)')
endif
# No server (docs/coordinator.md): the bridge runs its network itself.
# A local protocol's records in the flash (bridge/include/bridge_records.h):
# 0 (default) or 1, which a protocol that needs them sets. Only with no server.
BRIDGE_RECORDS	?= $(MATTER)
ifeq ($(filter 0 1,$(BRIDGE_RECORDS)),)
$(error BRIDGE_RECORDS must be 0 or 1, not '$(BRIDGE_RECORDS)')
endif
ifeq ($(BRIDGE_RECORDS)$(filter none,$(SERVER_MODE)),1)
$(error BRIDGE_RECORDS=1 needs SERVER_MODE=none)
endif
ifeq ($(BRIDGE_RECORDS)$(HOMEKIT),11)
$(error BRIDGE_RECORDS=1 is not for HOMEKIT=1: an image has one local protocol)
endif
ifeq ($(SERVER_MODE)$(BRIDGE_MODEL),none0)
$(error SERVER_MODE=none needs BRIDGE_MODEL=1, which is then the default)
endif
# A leading ~/ is the home directory, also from shells that leave it as it
# is in VAR=~/... (fish). The stamp below holds the mode and a tag of the
# certificate path.
CA_PATH			:= $(if $(SERVER_CA_PEM),$(abspath $(patsubst ~/%,$(HOME)/%,$(SERVER_CA_PEM))))
CA_TAG			:= $(if $(CA_PATH),-ca$(shell printf '%s' '$(CA_PATH)' | sha256sum | cut -c1-8))

DEVICE_LC		:= $(shell echo $(DEVICE) | tr '[:upper:]' '[:lower:]')
FAMILY			:= $(shell echo $(DEVICE_LC) | cut -c1-7)
FAMILY_CMAKE	:= cmake/$(FAMILY).cmake
LINKER_SCRIPT	:= cmake/$(DEVICE_LC).ld
DEVICE_STAMP	:= $(BUILD_DIR)/.device-$(DEVICE_LC)-$(BUILD_TYPE)-tx$(RADIO_TX_ALLOWED)-ch$(RADIO_NET_CHANNEL)-psa$(RADIO_PSA)-fp$(RADIO_FP_COALESCE)-v$(FW_VERSION)-$(SERVER_MODE)-model$(BRIDGE_MODEL)-page$(STATUS_PAGE)-send$(BRIDGE_SEND)-rec$(BRIDGE_RECORDS)-hk$(HOMEKIT)-hks$(HK_SESSIONS)-mt$(MATTER)-key$(UPDATE_KEY)$(CA_TAG)
OPENCM3_LIB		:= vendor/libopencm3/lib/libopencm3_$(FAMILY).a

.PHONY: all format build cmake clean flash rtt size test identity-tool server-tool

all: build
build: $(FIRMWARE)

SRCS := $(shell find src bridge -name '*.[ch]' -or -name '*.[ch]pp')
format: $(addsuffix .format, $(SRCS))

%.format: %
	clang-format -i $<

# libopencm3 must be built once (git submodule update --init first)
$(OPENCM3_LIB):
	$(MAKE) -C vendor/libopencm3 TARGETS=stm32/f4 -j8

.PHONY: $(FIRMWARE)
$(FIRMWARE): cmake $(OPENCM3_LIB)
	$(MAKE) -C $(BUILD_DIR) -j8 --no-print-directory

cmake: $(BUILD_DIR)/Makefile

$(BUILD_DIR)/Makefile: cmake/CMakeLists.txt $(FAMILY_CMAKE) $(LINKER_SCRIPT) cmake/toolchain-arm-none-eabi.cmake $(DEVICE_STAMP)
	cmake -G "Unix Makefiles" -B$(BUILD_DIR) -DBINARY=$(BINARY) \
		-DDEVICE=$(DEVICE) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
		-DRADIO_TX_ALLOWED=$(RADIO_TX_ALLOWED) -DFW_VERSION=$(FW_VERSION) \
		-DRADIO_NET_CHANNEL=$(RADIO_NET_CHANNEL) -DRADIO_ALLOW_CH26=$(RADIO_ALLOW_CH26) \
		-DRADIO_PSA=$(RADIO_PSA) -DRADIO_FP_COALESCE=$(RADIO_FP_COALESCE) \
		-DSERVER_MODE=$(SERVER_MODE) -UBRIDGE_FRAMEWORK -DBRIDGE_MODEL=$(BRIDGE_MODEL) -DSTATUS_PAGE=$(STATUS_PAGE) -DBRIDGE_SEND=$(BRIDGE_SEND) -DBRIDGE_RECORDS=$(BRIDGE_RECORDS) -DUPDATE_KEY=$(UPDATE_KEY) \
		-DHOMEKIT=$(HOMEKIT) -DHK_SESSIONS=$(HK_SESSIONS) -DMATTER=$(MATTER) \
		$(if $(CA_PATH),-DSERVER_CA_PEM=$(CA_PATH),-USERVER_CA_PEM) cmake/

# Start from a clean build directory whenever DEVICE, BUILD_TYPE,
# RADIO_TX_ALLOWED, RADIO_NET_CHANNEL, RADIO_PSA, RADIO_FP_COALESCE, FW_VERSION, SERVER_MODE, BRIDGE_MODEL, STATUS_PAGE,
# BRIDGE_SEND, BRIDGE_RECORDS, HOMEKIT, HK_SESSIONS, MATTER, UPDATE_KEY or SERVER_CA_PEM changes, so a cached value can never pick the variant
# (RADIO_ALLOW_CH26 follows from the channel, above)
$(DEVICE_STAMP):
	rm -rf $(BUILD_DIR)
	mkdir -p $(BUILD_DIR)
	touch $@

$(FAMILY_CMAKE) $(LINKER_SCRIPT):
	$(error $@ not found for DEVICE=$(DEVICE))

clean:
	rm -rf $(BUILD_DIR)

# Host-side unit tests of the protocol modules (tests/host, plain gcc).
# RADIO_PSA=0 runs them as a 1 % duty cycle build compiles the sources,
# RADIO_FP_COALESCE=0 as a build without Frame Pending follow-ups (own
# output directory each; the defaults are RADIO_PSA=1, RADIO_FP_COALESCE=1).
test:
	$(MAKE) -C tests/host --no-print-directory RADIO_PSA=$(RADIO_PSA) \
		RADIO_FP_COALESCE=$(RADIO_FP_COALESCE)

# Host tool that builds the identity record (#21): tools/identity/provision.sh.
identity-tool:
	$(MAKE) -C tools/identity --no-print-directory

# Host tool that builds the server record (#93): tools/server/provision.sh.
server-tool:
	$(MAKE) -C tools/server --no-print-directory

size: $(FIRMWARE)
	arm-none-eabi-size $(BOOTLOADER) $(FIRMWARE)

# OpenOCD only: the IB01 test points carry no NRST, so never use
# --connect-under-reset or st-flash. Bootloader and application together
# (#24): the pair always matches.
flash: $(FIRMWARE)
	tools/flash.sh $(BOOTLOADER) $(FIRMWARE)

rtt:
	tools/rtt.sh
