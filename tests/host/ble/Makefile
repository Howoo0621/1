# Native (host) unit tests for the pure-logic app modules.
# These compile app modules (buttons.c / lightshow.c) against mock HALs, and
# the OTA master bridge (ota.c) against fake HALs + the real slave protocol
# state machine, all on the host CPU — no ESP-IDF or hardware required.
#
#   make        # build and run all tests
#   make clean

CC      ?= cc
APP      = ../../../ble_esp32/main/app
COMMON   = ../../../motor_control_apm32/common
CFLAGS   = -std=c11 -Wall -Wextra -O0 -g \
           -I$(APP) -I../../../ble_esp32/main/hal -I../../../ble_esp32/main/config -I$(COMMON) -I.

BINS = test_buttons test_lightshow test_ota_bridge test_enum_logic

.PHONY: all run clean
all: run

test_buttons: test_buttons.c mock_hal.c $(APP)/buttons.c
	$(CC) $(CFLAGS) -o $@ $^

test_lightshow: test_lightshow.c mock_hal.c $(APP)/lightshow.c
	$(CC) $(CFLAGS) -o $@ $^

# Compiles the real master bridge (ota.c) and the real slave protocol
# (ota_protocol.c); test_ota_bridge.c supplies the fake HALs + XMODEM sender.
test_ota_bridge: test_ota_bridge.c $(APP)/ota.c $(COMMON)/ota_protocol.c
	$(CC) $(CFLAGS) -o $@ $^

# Pure master-side node-id assignment logic (no hardware).
test_enum_logic: test_enum_logic.c $(APP)/enum_logic.c
	$(CC) $(CFLAGS) -o $@ $^

run: $(BINS)
	@echo "=== running host unit tests ==="
	./test_buttons
	./test_lightshow
	./test_ota_bridge
	./test_enum_logic
	@echo "=== all host tests passed ==="

clean:
	rm -f $(BINS)
