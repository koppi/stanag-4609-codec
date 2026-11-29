#
# Makefile - STANAG 4609 / MISB ST 0601 codec and HF ALE/3G lower layer
#
# SPDX-License-Identifier: MIT
#

CC       ?= cc
CFLAGS   ?= -std=c99 -O2 -g -Wall -Wextra -Wpedantic -Wshadow \
            -Wstrict-prototypes -Wconversion
CPPFLAGS += -Iinclude
LDLIBS   += -lm

BUILD_DIR := build
BIN       := $(BUILD_DIR)/stanag
HF_BIN    := $(BUILD_DIR)/hfdecode
HF_ENC_BIN := $(BUILD_DIR)/hfencode
HF_CRYPT_BIN := $(BUILD_DIR)/hfcrypt
TEST_BIN  := $(BUILD_DIR)/test_stanag
HF_TEST_BIN := $(BUILD_DIR)/test_hf
HF_CRYPT_TEST_BIN := $(BUILD_DIR)/test_hfcrypto
HF_LP_TEST_BIN := $(BUILD_DIR)/test_hflp
HF_DATA_TEST_BIN := $(BUILD_DIR)/test_hfdata
HF_3G_TEST_BIN := $(BUILD_DIR)/test_hf3g
HF_LINK_TEST_BIN := $(BUILD_DIR)/test_hf3glink

LIB_OBJS    := $(BUILD_DIR)/stanag.o
CLI_OBJS    := $(BUILD_DIR)/main.o $(LIB_OBJS)
TEST_OBJS   := $(BUILD_DIR)/tests/test_stanag.o $(LIB_OBJS)

HF_CRYPTO_OBJ := $(BUILD_DIR)/hfcrypto.o
HF_LP_OBJ := $(BUILD_DIR)/hflp.o
HF_DATA_OBJ := $(BUILD_DIR)/hfdata.o
HF_3G_OBJ := $(BUILD_DIR)/hf3g.o
HF_LINK_OBJ := $(BUILD_DIR)/hf3glink.o
HF_LIB_OBJS := $(BUILD_DIR)/hf.o $(HF_CRYPTO_OBJ) $(HF_LP_OBJ) $(HF_DATA_OBJ)
HF_CLI_OBJS := $(BUILD_DIR)/hf_main.o $(HF_LIB_OBJS)
HF_ENC_OBJS := $(BUILD_DIR)/hf_encode_main.o $(HF_LIB_OBJS)
HF_CRYPT_OBJS := $(BUILD_DIR)/hfcrypto_main.o $(HF_CRYPTO_OBJ)
HF_TEST_OBJS := $(BUILD_DIR)/tests/test_hf.o $(HF_LIB_OBJS)
HF_CRYPT_TEST_OBJS := $(BUILD_DIR)/tests/test_hfcrypto.o $(HF_CRYPTO_OBJ)
HF_LP_TEST_OBJS := $(BUILD_DIR)/tests/test_hflp.o $(HF_LP_OBJ)
HF_DATA_TEST_OBJS := $(BUILD_DIR)/tests/test_hfdata.o $(HF_DATA_OBJ) $(BUILD_DIR)/hf.o
HF_3G_TEST_OBJS := $(BUILD_DIR)/tests/test_hf3g.o $(HF_3G_OBJ) $(BUILD_DIR)/hf.o
HF_LINK_TEST_OBJS := $(BUILD_DIR)/tests/test_hf3glink.o $(HF_LINK_OBJ) \
                     $(HF_3G_OBJ) $(HF_CRYPTO_OBJ) $(BUILD_DIR)/hf.o

.PHONY: all test check clean install uninstall

all: $(BIN) $(HF_BIN) $(HF_ENC_BIN) $(HF_CRYPT_BIN)

$(BUILD_DIR) $(BUILD_DIR)/tests:
	@mkdir -p $@

$(BUILD_DIR)/%.o: src/%.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/tests/%.o: tests/%.c | $(BUILD_DIR)/tests
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BIN): $(CLI_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(CLI_OBJS) $(LDLIBS)

$(HF_BIN): $(HF_CLI_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_CLI_OBJS) $(LDLIBS)

$(HF_ENC_BIN): $(HF_ENC_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_ENC_OBJS) $(LDLIBS)

$(HF_CRYPT_BIN): $(HF_CRYPT_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_CRYPT_OBJS) $(LDLIBS)

$(TEST_BIN): $(TEST_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(TEST_OBJS) $(LDLIBS)

$(HF_TEST_BIN): $(HF_TEST_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_TEST_OBJS) $(LDLIBS)

$(HF_CRYPT_TEST_BIN): $(HF_CRYPT_TEST_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_CRYPT_TEST_OBJS) $(LDLIBS)

$(HF_LP_TEST_BIN): $(HF_LP_TEST_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_LP_TEST_OBJS) $(LDLIBS)

$(HF_DATA_TEST_BIN): $(HF_DATA_TEST_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_DATA_TEST_OBJS) $(LDLIBS)

$(HF_3G_TEST_BIN): $(HF_3G_TEST_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_3G_TEST_OBJS) $(LDLIBS)

$(HF_LINK_TEST_BIN): $(HF_LINK_TEST_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(HF_LINK_TEST_OBJS) $(LDLIBS)

test check: $(TEST_BIN) $(HF_TEST_BIN) $(HF_CRYPT_TEST_BIN) $(HF_LP_TEST_BIN) $(HF_DATA_TEST_BIN) $(HF_3G_TEST_BIN) $(HF_LINK_TEST_BIN)
	./$(TEST_BIN)
	./$(HF_TEST_BIN)
	./$(HF_CRYPT_TEST_BIN)
	./$(HF_LP_TEST_BIN)
	./$(HF_DATA_TEST_BIN)
	./$(HF_3G_TEST_BIN)
	./$(HF_LINK_TEST_BIN)

clean:
	rm -rf $(BUILD_DIR)

PREFIX ?= /usr/local
DESTDIR ?=

install: $(BIN) $(HF_BIN) $(HF_ENC_BIN) $(HF_CRYPT_BIN)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BIN) $(DESTDIR)$(PREFIX)/bin/stanag
	install -m 755 $(HF_BIN) $(DESTDIR)$(PREFIX)/bin/hfdecode
	install -m 755 $(HF_ENC_BIN) $(DESTDIR)$(PREFIX)/bin/hfencode
	install -m 755 $(HF_CRYPT_BIN) $(DESTDIR)$(PREFIX)/bin/hfcrypt
	install -d $(DESTDIR)$(PREFIX)/include
	install -m 644 include/stanag.h $(DESTDIR)$(PREFIX)/include/stanag.h
	install -m 644 include/hf.h $(DESTDIR)$(PREFIX)/include/hf.h
	install -m 644 include/hfcrypto.h $(DESTDIR)$(PREFIX)/include/hfcrypto.h
	install -m 644 include/hflp.h $(DESTDIR)$(PREFIX)/include/hflp.h
	install -m 644 include/hfdata.h $(DESTDIR)$(PREFIX)/include/hfdata.h
	install -m 644 include/hf3g.h $(DESTDIR)$(PREFIX)/include/hf3g.h
	install -m 644 include/hf3glink.h $(DESTDIR)$(PREFIX)/include/hf3glink.h

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/stanag
	rm -f $(DESTDIR)$(PREFIX)/bin/hfdecode
	rm -f $(DESTDIR)$(PREFIX)/bin/hfencode
	rm -f $(DESTDIR)$(PREFIX)/bin/hfcrypt
	rm -f $(DESTDIR)$(PREFIX)/include/stanag.h
	rm -f $(DESTDIR)$(PREFIX)/include/hf.h
	rm -f $(DESTDIR)$(PREFIX)/include/hfcrypto.h
	rm -f $(DESTDIR)$(PREFIX)/include/hflp.h
	rm -f $(DESTDIR)$(PREFIX)/include/hfdata.h
	rm -f $(DESTDIR)$(PREFIX)/include/hf3g.h
	rm -f $(DESTDIR)$(PREFIX)/include/hf3glink.h

-include $(wildcard $(BUILD_DIR)/*.d) $(wildcard $(BUILD_DIR)/tests/*.d)
