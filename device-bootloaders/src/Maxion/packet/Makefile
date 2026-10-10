# SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
ROOT := $(realpath ../../../..)
MXP_OUT ?= /tmp/mx-packet
OUT ?= $(MXP_OUT)/tools
HOST_CC ?= cc
RISCV_CC ?= riscv64-linux-gnu-gcc
CPPFLAGS += -I$(ROOT)/et-common-libs/include
CFLAGS ?= -O2 -g
WARN := -std=c11 -Wall -Wextra -Werror -Wformat=2 -Wshadow -Wconversion
HEADERS := packet_io.h bootstrap.h $(wildcard $(ROOT)/et-common-libs/include/transports/mxpacket/*.h)
PROGRAMS := mxpctl mxp-tun
.PHONY: all host host-static riscv64 sanitize test test-sanitize initramfs-inputs
all: host host-static riscv64
host: $(addprefix $(OUT)/x86_64/,$(PROGRAMS))
host-static: $(addprefix $(OUT)/x86_64-static/,$(PROGRAMS))
riscv64: $(addprefix $(OUT)/riscv64/,$(PROGRAMS))
$(OUT)/x86_64/%: %.c packet_io.c bootstrap.c $(HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< packet_io.c bootstrap.c -o $@
$(OUT)/x86_64-static/%: %.c packet_io.c bootstrap.c $(HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $< packet_io.c bootstrap.c -o $@
$(OUT)/riscv64/%: %.c packet_io.c bootstrap.c $(HEADERS)
	mkdir -p $(@D)
	$(RISCV_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $< packet_io.c bootstrap.c -o $@
$(OUT)/sanitize/%: %.c packet_io.c bootstrap.c $(HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O1 -g $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie $< packet_io.c bootstrap.c -o $@
sanitize: $(addprefix $(OUT)/sanitize/,$(PROGRAMS))
$(OUT)/mock-info.so: mock-info.c $(HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O2 -g $(WARN) -fPIC -shared $< -ldl -o $@
$(OUT)/x86_64/test-quiesce: test-quiesce.c $(HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< -o $@
$(OUT)/sanitize/test-quiesce: test-quiesce.c $(HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O1 -g $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie $< -o $@
test: host $(OUT)/mock-info.so $(OUT)/x86_64/test-quiesce
	python3 -B test-offline.py --bin-dir $(OUT)/x86_64 --mock-info $(OUT)/mock-info.so
	python3 -B test-bootstrap.py --bin-dir $(OUT)/x86_64 --mock-info $(OUT)/mock-info.so
test-sanitize: sanitize $(OUT)/mock-info.so $(OUT)/sanitize/test-quiesce
	python3 -B test-offline.py --bin-dir $(OUT)/sanitize --mock-info $(OUT)/mock-info.so --asan-runtime "$$($(HOST_CC) -print-file-name=libasan.so)"
	python3 -B test-bootstrap.py --bin-dir $(OUT)/sanitize --mock-info $(OUT)/mock-info.so --asan-runtime "$$($(HOST_CC) -print-file-name=libasan.so)"
initramfs-inputs: riscv64
	printf '%s\t%s\t0755\n' '$(OUT)/riscv64/mxpctl' '/usr/bin/mxpctl' '$(OUT)/riscv64/mxp-tun' '/usr/bin/mxp-tun' > $(OUT)/initramfs-install.tsv
	sha256sum $(OUT)/riscv64/mxpctl $(OUT)/riscv64/mxp-tun > $(OUT)/initramfs-inputs.sha256

# Explicit opt-in only: never added to all, initramfs inputs or live execution.
QUAL_PROGRAMS := mxp-api-check mxp-iptest
QUAL_HEADERS := $(wildcard $(ROOT)/et-common-libs/include/transports/mxpacket/*.h)
.PHONY: hardware-tools qualification-test qualification-test-sanitize
hardware-tools: $(addprefix $(OUT)/qualification/x86_64-static/,$(QUAL_PROGRAMS)) $(addprefix $(OUT)/qualification/riscv64/,$(QUAL_PROGRAMS))
$(OUT)/qualification/x86_64-static/%: qualification/%.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $< -o $@
$(OUT)/qualification/riscv64/%: qualification/%.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(RISCV_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $< -o $@
$(OUT)/qualification/x86_64/%: qualification/%.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< -o $@
$(OUT)/qualification/sanitize/%: qualification/%.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O1 -g $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie $< -o $@
$(OUT)/qualification/x86_64/mock: qualification/offline-tests/mock.c qualification/mxp-api-check.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< -o $@
$(OUT)/qualification/sanitize/mock: qualification/offline-tests/mock.c qualification/mxp-api-check.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O1 -g $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie $< -o $@
qualification-test: $(addprefix $(OUT)/qualification/x86_64/,$(QUAL_PROGRAMS)) $(OUT)/qualification/x86_64/mock
	python3 -B qualification/offline-tests/run.py --mock $(OUT)/qualification/x86_64/mock --prod $(OUT)/qualification/x86_64/mxp-api-check
	$(OUT)/qualification/x86_64/mxp-iptest --selftest
qualification-test-sanitize: $(addprefix $(OUT)/qualification/sanitize/,$(QUAL_PROGRAMS)) $(OUT)/qualification/sanitize/mock
	python3 -B qualification/offline-tests/run.py --mock $(OUT)/qualification/sanitize/mock --prod $(OUT)/qualification/sanitize/mxp-api-check
	$(OUT)/qualification/sanitize/mxp-iptest --selftest
