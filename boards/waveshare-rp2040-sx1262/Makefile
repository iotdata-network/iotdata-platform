# Waveshare RP2040-LoRa (RP2040 + SX1262)
#
#   make build     configure + compile            -> $(UF2)
#   make flash     reboot the board into BOOTSEL and copy the UF2 onto it (needs root to mount)
#   make monitor   watch the USB console (Ctrl-] to quit)
#   make clean
#
# PROJECT=TestCode EXAMPLE=pico-ping-pong is the default; the other tree is
#   make PROJECT=rp2040-lora-code EXAMPLE=otaa_temperature_led NAME=pico_lorawan_otaa_temperature_led

PROJECT       ?= TestCode
EXAMPLE       ?= pico-ping-pong
NAME          ?= pico_ping_pong
PICO_SDK_PATH ?= $(HOME)/.pico-sdk
PICO_BOARD    ?= pico
PORT          ?= $(firstword $(wildcard /dev/serial/by-id/usb-Raspberry_Pi_Pico_*))
BAUD          ?= 115200

BUILD   := $(PROJECT)/build
UF2     := $(BUILD)/examples/$(EXAMPLE)/$(NAME).uf2
BOOTSEL := /dev/disk/by-label/RPI-RP2

export PICO_SDK_PATH

.PHONY: build flash monitor clean

build:
	@test -d $(PICO_SDK_PATH) || { echo "no Pico SDK at $(PICO_SDK_PATH)"; exit 1; }
	@test -f $(BUILD)/Makefile || cmake -S $(PROJECT) -B $(BUILD) -DPICO_BOARD=$(PICO_BOARD)
	cmake --build $(BUILD) -j$$(nproc)
	@ls -l $(UF2)

# A running image with USB stdio drops into BOOTSEL when its port is opened at 1200 baud.
# A board with no such image (or a hung one): hold BOOT while plugging in, then run this.
flash: build
	@if [ ! -e $(BOOTSEL) ]; then \
		test -n "$(PORT)" || { echo "no Pico serial port and no BOOTSEL drive: hold BOOT and replug"; exit 1; }; \
		echo "resetting $(PORT) into BOOTSEL"; stty -F $(PORT) 1200; \
		for i in $$(seq 50); do test -e $(BOOTSEL) && break; sleep 0.2; done; \
		test -e $(BOOTSEL) || { echo "BOOTSEL drive did not appear"; exit 1; }; \
	fi
	@m=$$(mktemp -d) && mount $(BOOTSEL) $$m && cp $(UF2) $$m/ && sync; \
		umount $$m 2>/dev/null; rmdir $$m; echo "flashed $(UF2)"

monitor:
	@test -n "$(PORT)" || { echo "no Pico serial port found (set PORT=)"; exit 1; }
	python3 -m serial.tools.miniterm --raw $(PORT) $(BAUD)

clean:
	rm -rf $(BUILD)
