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
	python3 -B test-bridge.py --out $(OUT) --cc "$(HOST_CC)"
test-sanitize: sanitize $(OUT)/mock-info.so $(OUT)/sanitize/test-quiesce
	python3 -B test-offline.py --bin-dir $(OUT)/sanitize --mock-info $(OUT)/mock-info.so --asan-runtime "$$($(HOST_CC) -print-file-name=libasan.so)"
	python3 -B test-bootstrap.py --bin-dir $(OUT)/sanitize --mock-info $(OUT)/mock-info.so --asan-runtime "$$($(HOST_CC) -print-file-name=libasan.so)"
	python3 -B test-bridge.py --out $(OUT) --cc "$(HOST_CC)" --sanitize
initramfs-inputs: riscv64
	printf '%s\t%s\t0755\n' '$(OUT)/riscv64/mxpctl' '/usr/bin/mxpctl' '$(OUT)/riscv64/mxp-tun' '/usr/bin/mxp-tun' > $(OUT)/initramfs-install.tsv
	sha256sum $(OUT)/riscv64/mxpctl $(OUT)/riscv64/mxp-tun > $(OUT)/initramfs-inputs.sha256

# Explicit opt-in only: never added to all, initramfs inputs or live execution.
QUAL_PROGRAMS := mxp-api-check mxp-iptest mxp-bandwidth
QUAL_HEADERS := $(wildcard $(ROOT)/et-common-libs/include/transports/mxpacket/*.h)
.PHONY: hardware-tools qualification-test qualification-test-sanitize
hardware-tools: $(addprefix $(OUT)/qualification/x86_64-static/,$(QUAL_PROGRAMS)) $(addprefix $(OUT)/qualification/riscv64/,$(QUAL_PROGRAMS))
# Retain the frozen benchmark's additional strict warnings, without changing
# existing helper flags. Shared includes and all artifacts use ROOT/OUT above.
$(addsuffix /mxp-bandwidth,$(addprefix $(OUT)/qualification/,x86_64-static riscv64 x86_64 sanitize)): WARN += -Wpedantic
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
# TEST_ONLY lives solely in this separate translation unit/binary; never add
# these models to hardware-tools, all or initramfs-inputs.
$(OUT)/qualification/x86_64/test-bandwidth: qualification/test-bandwidth.c qualification/mxp-bandwidth.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Wpedantic -pthread $< -o $@
$(OUT)/qualification/sanitize/test-bandwidth: qualification/test-bandwidth.c qualification/mxp-bandwidth.c $(QUAL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O1 -g $(WARN) -Wpedantic -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie -pthread $< -o $@
qualification-test: $(addprefix $(OUT)/qualification/x86_64/,$(QUAL_PROGRAMS)) $(OUT)/qualification/x86_64/mock $(OUT)/qualification/x86_64/test-bandwidth
	python3 -B qualification/offline-tests/run.py --mock $(OUT)/qualification/x86_64/mock --prod $(OUT)/qualification/x86_64/mxp-api-check
	$(OUT)/qualification/x86_64/mxp-iptest --selftest
	$(OUT)/qualification/x86_64/test-bandwidth
qualification-test-sanitize: $(addprefix $(OUT)/qualification/sanitize/,$(QUAL_PROGRAMS)) $(OUT)/qualification/sanitize/mock $(OUT)/qualification/sanitize/test-bandwidth
	python3 -B qualification/offline-tests/run.py --mock $(OUT)/qualification/sanitize/mock --prod $(OUT)/qualification/sanitize/mxp-api-check
	$(OUT)/qualification/sanitize/mxp-iptest --selftest
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(OUT)/qualification/sanitize/test-bandwidth

# Explicit native-only opt-ins. Never dependencies of all, hardware-tools,
# initramfs-inputs, existing qualification tests, or any live/deployment recipe.
NATIVE_DIR := qualification/native
NATIVE_OUT := $(OUT)/qualification/native
NATIVE_PROGRAMS := mxp-native-check mxp-net-features
NATIVE_SOURCES := $(addprefix $(NATIVE_DIR)/,$(addsuffix .c,$(NATIVE_PROGRAMS)))
NATIVE_HEADERS := $(NATIVE_DIR)/net-read-common.h $(QUAL_HEADERS)
NATIVE_MODEL_HEADERS := $(NATIVE_SOURCES) $(NATIVE_HEADERS) $(NATIVE_DIR)/test-hooks.h $(NATIVE_DIR)/net-features-test-hooks.h
NATIVE_HOST_MODELS := $(NATIVE_OUT)/test-only/host-model $(NATIVE_OUT)/test-only/host-net-features-model
NATIVE_RV_MODELS := $(NATIVE_OUT)/test-only/rv64-model $(NATIVE_OUT)/test-only/rv64-net-features-model
NATIVE_SAN_MODELS := $(NATIVE_OUT)/test-only/sanitize-model $(NATIVE_OUT)/test-only/sanitize-net-features-model
.PHONY: native-hardware-tools native-qualification-test native-qualification-test-sanitize native-source-check
native-source-check:
	cd $(NATIVE_DIR) && sha256sum -c SOURCE_SHA256SUMS
native-hardware-tools: native-source-check $(addprefix $(NATIVE_OUT)/host/,$(NATIVE_PROGRAMS)) $(addprefix $(NATIVE_OUT)/rv64/,$(NATIVE_PROGRAMS))
	sha256sum $(addprefix $(NATIVE_OUT)/host/,$(NATIVE_PROGRAMS)) $(addprefix $(NATIVE_OUT)/rv64/,$(NATIVE_PROGRAMS)) > $(NATIVE_OUT)/PRODUCTION.sha256
$(NATIVE_OUT)/host/%: $(NATIVE_DIR)/%.c $(NATIVE_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $< -o $@
$(NATIVE_OUT)/rv64/%: $(NATIVE_DIR)/%.c $(NATIVE_HEADERS)
	mkdir -p $(@D)
	$(RISCV_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $< -o $@
$(NATIVE_OUT)/test-only/host-model: $(NATIVE_DIR)/test-model.c $(NATIVE_MODEL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static -DTEST_ONLY $< -o $@
$(NATIVE_OUT)/test-only/rv64-model: $(NATIVE_DIR)/test-model.c $(NATIVE_MODEL_HEADERS)
	mkdir -p $(@D)
	$(RISCV_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static -DTEST_ONLY $< -o $@
$(NATIVE_OUT)/test-only/host-net-features-model: $(NATIVE_DIR)/net-features-model.c $(NATIVE_MODEL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static -DTEST_ONLY $< -o $@
$(NATIVE_OUT)/test-only/rv64-net-features-model: $(NATIVE_DIR)/net-features-model.c $(NATIVE_MODEL_HEADERS)
	mkdir -p $(@D)
	$(RISCV_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static -DTEST_ONLY $< -o $@
$(NATIVE_OUT)/test-only/sanitize-model: $(NATIVE_DIR)/test-model.c $(NATIVE_MODEL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O1 -g $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie -DTEST_ONLY $< -o $@
$(NATIVE_OUT)/test-only/sanitize-net-features-model: $(NATIVE_DIR)/net-features-model.c $(NATIVE_MODEL_HEADERS)
	mkdir -p $(@D)
	$(HOST_CC) $(CPPFLAGS) -O1 -g $(WARN) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie -DTEST_ONLY $< -o $@
native-qualification-test: native-hardware-tools $(NATIVE_HOST_MODELS) $(NATIVE_RV_MODELS)
	python3 -B $(NATIVE_DIR)/test-native-check.py --bin-root $(NATIVE_OUT)
	HOST_CC="$(HOST_CC)" python3 -B $(NATIVE_DIR)/test-net-features.py --bin-root $(NATIVE_OUT)
native-qualification-test-sanitize: native-hardware-tools $(NATIVE_HOST_MODELS) $(NATIVE_RV_MODELS) $(NATIVE_SAN_MODELS)
	python3 -B $(NATIVE_DIR)/test-native-check.py --bin-root $(NATIVE_OUT) --sanitize
	HOST_CC="$(HOST_CC)" python3 -B $(NATIVE_DIR)/test-net-features.py --bin-root $(NATIVE_OUT) --sanitize
