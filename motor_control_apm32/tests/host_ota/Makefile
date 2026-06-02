# Host unit test for the firmware-over-CAN OTA protocol.
#   make        - build and run
#   make clean
COMMON := ../../common
CFLAGS := -std=c11 -Wall -Wextra -Werror -O1 -g -I$(COMMON)

test_ota: test_ota_protocol.c $(COMMON)/ota_protocol.c $(COMMON)/ota_protocol.h
	$(CC) $(CFLAGS) -o $@ test_ota_protocol.c $(COMMON)/ota_protocol.c

.PHONY: run clean
run: test_ota
	./test_ota

clean:
	rm -f test_ota
