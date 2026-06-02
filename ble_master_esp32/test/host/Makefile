# Native (host) unit tests for the pure-logic app modules.
# These compile buttons.c / lightshow.c against mock HALs and run on the host
# CPU — no ESP-IDF or hardware required.
#
#   make        # build and run all tests
#   make clean

CC      ?= cc
APP      = ../../main/app
CFLAGS   = -std=c11 -Wall -Wextra -O0 -g -I$(APP) -I../../main/hal -I.

BINS = test_buttons test_lightshow

.PHONY: all run clean
all: run

test_buttons: test_buttons.c mock_hal.c $(APP)/buttons.c
	$(CC) $(CFLAGS) -o $@ $^

test_lightshow: test_lightshow.c mock_hal.c $(APP)/lightshow.c
	$(CC) $(CFLAGS) -o $@ $^

run: $(BINS)
	@echo "=== running host unit tests ==="
	./test_buttons
	./test_lightshow
	@echo "=== all host tests passed ==="

clean:
	rm -f $(BINS)
