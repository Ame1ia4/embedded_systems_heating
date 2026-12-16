# Host unit tests for http/fw_version.c: plain gcc, no ESP32 needed.
#
#   make test          build and run, with sanitizers on
#   make clean
#
# Unity comes with ESP-IDF; without ESP-IDF, point UNITY at a copy:
#   make test UNITY=path/to/Unity/src

UNITY ?= $(IDF_PATH)/components/unity/unity/src

CC     = gcc
CFLAGS = -std=c11 -g -O1 -Wall -Wextra -Werror -I../http -I$(UNITY) \
         -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

.PHONY: test clean
test: build/test_fw_version
	./build/test_fw_version

build/test_fw_version: test_fw_version.c ../http/fw_version.c $(UNITY)/unity.c | build
	$(CC) $(CFLAGS) $^ -o $@

build:
	mkdir -p build

clean:
	rm -rf build
