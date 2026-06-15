# Native (host) unit tests for the APM32 motor firmware's pure-logic modules.
# No hardware or cross-toolchain required.
#
#   make        # build and run all tests
#   make clean
#
#   test_ota            - firmware-over-CAN OTA protocol state machine (slave receiver)
#   test_sensor_error   - MT6701 sensor-error decision logic
#   test_stall_recovery - current-based stall protection + post-command recovery

CC      ?= cc
COMMON   = ../../../motor_control_apm32/common
APP_SRC  = ../../../motor_control_apm32/app/Source
APP_INC  = ../../../motor_control_apm32/app/Include
CFLAGS   = -std=c11 -Wall -Wextra -Werror -O1 -g -I$(COMMON) -I$(APP_INC)

BINS = test_ota test_sensor_error test_stall_recovery

.PHONY: all run clean
all: run

test_ota: test_ota_protocol.c $(COMMON)/ota_protocol.c $(COMMON)/ota_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ota_protocol.c $(COMMON)/ota_protocol.c

test_sensor_error: test_sensor_error.c $(APP_SRC)/sensor_error.c $(APP_INC)/sensor_error.h
	$(CC) $(CFLAGS) -o $@ test_sensor_error.c $(APP_SRC)/sensor_error.c

# stubs/ provides a bare apm32f10x.h so the real control_protection.c compiles
# natively; the test supplies the SystemStateGetUptimeMs mock.
test_stall_recovery: test_stall_recovery.c $(APP_SRC)/control_protection.c $(APP_INC)/control_protection.h
	$(CC) $(CFLAGS) -Istubs -o $@ test_stall_recovery.c $(APP_SRC)/control_protection.c

run: $(BINS)
	@echo "=== running motor host unit tests ==="
	./test_ota
	./test_sensor_error
	./test_stall_recovery
	@echo "=== all motor host tests passed ==="

clean:
	rm -f $(BINS)
