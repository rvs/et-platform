# Standalone; run without the platform CMake/toolchains. Artifacts may be external.
CC ?= cc
CXX ?= c++
MXP_OUT ?= /tmp/mx-packet
OUT ?= $(MXP_OUT)/abi/build
CPPFLAGS += -I../../include
CFLAGS ?= -O2 -g
HEADERS := $(wildcard ../../include/transports/mxpacket/*.h)
WARN = -std=c99 -Wall -Wextra -Werror -pedantic
.PHONY: all test sanitize quick netdev clean
all: $(OUT)/crc $(OUT)/test $(OUT)/concurrency
$(OUT):
	mkdir -p $(OUT)
$(OUT)/crc: crc.c $(HEADERS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) crc.c -o $@
$(OUT)/crc-sanitize: crc.c $(HEADERS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer crc.c -o $@
$(OUT)/test: test.c model.h $(HEADERS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) test.c -o $@
$(OUT)/test-sanitize: test.c model.h $(HEADERS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer test.c -o $@
$(OUT)/concurrency: concurrency.c $(HEADERS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -pedantic -pthread concurrency.c -o $@
$(OUT)/concurrency-sanitize: concurrency.c $(HEADERS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -pedantic -pthread -fsanitize=address,undefined -fno-omit-frame-pointer concurrency.c -o $@
test: $(OUT)/crc $(OUT)/test $(OUT)/concurrency
	$(OUT)/crc
	$(OUT)/test
	$(OUT)/concurrency
quick: $(OUT)/crc $(OUT)/test
	$(OUT)/crc
	$(OUT)/test --quick
netdev:
	OUT="$(OUT)/netdev" CC="$(CC)" ./test-netdev.sh
sanitize: $(OUT)/crc-sanitize $(OUT)/test-sanitize $(OUT)/concurrency-sanitize
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(OUT)/crc-sanitize
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(OUT)/test-sanitize
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(OUT)/concurrency-sanitize
clean:
	rm -f $(OUT)/crc $(OUT)/crc-sanitize $(OUT)/test $(OUT)/test-sanitize $(OUT)/concurrency $(OUT)/concurrency-sanitize
