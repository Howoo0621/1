# Host unit test for the MT6701 sensor-error decision logic.
#   make        - build and run
#   make clean
APP_SRC := ../../app/Source
APP_INC := ../../app/Include
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O1 -g -I$(APP_INC)

test_sensor_error: test_sensor_error.c $(APP_SRC)/sensor_error.c $(APP_INC)/sensor_error.h
	$(CC) $(CFLAGS) -o $@ test_sensor_error.c $(APP_SRC)/sensor_error.c

.PHONY: run clean
run: test_sensor_error
	./test_sensor_error

clean:
	rm -f test_sensor_error
