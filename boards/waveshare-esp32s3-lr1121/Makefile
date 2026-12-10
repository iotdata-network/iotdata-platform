# Waveshare ESP32-S3-LR1121 (ESP32-S3 + LR1121)
#
#   make build     compile                        -> esp-idf/build/ESP32-S3-LR1121.bin
#   make flash     build + flash over USB-JTAG
#   make monitor   watch the console (Ctrl-] to quit)
#   make clean
#
# Which example gets built is the one uncommented add_compile_definitions() line in
# esp-idf/main/CMakeLists.txt. PORT defaults to this particular board: other ESP32s on the
# same machine enumerate identically, so there is no safe wildcard.

PROJECT  ?= esp-idf
IDF_ENV  ?= /opt/iotdata/src/iotdata-device/lib/esp32/activate_x64.sh
PORT     ?= /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_7C:4F:AD:0A:8A:20-if00

IDF := . $(IDF_ENV) >/dev/null && idf.py -C $(PROJECT)

SHELL := /bin/bash
.PHONY: build flash monitor clean

build:
	$(IDF) build

flash:
	@test -e $(PORT) || { echo "$(PORT) not present (set PORT=)"; exit 1; }
	$(IDF) -p $(PORT) flash

monitor:
	@test -e $(PORT) || { echo "$(PORT) not present (set PORT=)"; exit 1; }
	$(IDF) -p $(PORT) monitor

clean:
	rm -rf $(PROJECT)/build
