CC      ?= gcc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2
CFLAGS  += -Iinclude
LDLIBS   = -l:libssl.so.3 -l:libcrypto.so.3 -lpthread

SRC := $(filter-out test_selftest.c test_cloud.c,$(wildcard *.c))
OBJ := $(SRC:.c=.o)
BIN := mf936-agent

# 仓库根目录（本 Makefile 位于 <repo>/src/device-agent）
ROOT    := ../..
# 构建产物目录（与 docs/README 中的目录约定一致）
ART     := $(ROOT)/build-artifacts/device-agent
OBJDIR  := $(ART)/obj

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) -o $@ $^ $(LDLIBS)

%.o: %.c include/agent.h
	$(CC) $(CFLAGS) -c -o $@ $<

test:
	$(CC) $(CFLAGS) -g -o test_selftest test_selftest.c json.c sign.c store.c log.c config.c cloud.c http.c scts.c $(LDLIBS)
	./test_selftest
	$(CC) $(CFLAGS) -g -o test_cloud test_cloud.c cloud.c json.c sign.c log.c $(LDLIBS)
	./test_cloud

clean:
	rm -f $(OBJ) $(BIN) test_selftest test_cloud mf936-agent-oss mf936-agent-arm

.PHONY: all clean test

# 精简版：自研 HTTPS（OpenSSL），无 libcurl 依赖，峰值 RSS ~1MB（x86 实测）
oss:
	$(CC) $(CFLAGS) -o mf936-agent-oss $(SRC) -l:libssl.so.3 -l:libcrypto.so.3 -lpthread

# 交叉编译产物归档：把已构建的二进制/中间件复制到 build-artifacts/device-agent
archive:
	mkdir -p $(OBJDIR) $(ART)/cores
	cp -f $(OBJ) $(OBJDIR)/ 2>/dev/null || true
	cp -f $(BIN) mf936-agent-oss mf936-agent-arm test_selftest $(ART)/ 2>/dev/null || true

# ARM 交叉编译：zig 0.13 全静态（单文件零依赖）
# 关键：设备 CPU 为 ARM1136J-S（ARMv6、无 VFP、软浮点）！
#   必须用 -target arm-linux-musleabi（软浮点）+ -mcpu=arm1136j_s，
#   绝不能用 musleabihf（VFPv3 硬浮点），否则设备上 Illegal instruction。
# OpenSSL 使用 build-artifacts/deps/openssl-v6（源码 3.5.9 自编译，ARMv6 软浮点静态库）。
ART_TOOLCHAINS := $(ROOT)/build-artifacts/toolchains
ZIG   := $(ART_TOOLCHAINS)/zig/zig-linux-x86_64-0.13.0/zig
OSV6  := $(ROOT)/build-artifacts/deps/openssl-v6
arm: $(SRC) include/agent.h
	$(ZIG) cc -target arm-linux-musleabi -mcpu=arm1136j_s \
	  -std=c11 -Wall -Wextra -O2 \
	  -static -Iinclude -I$(OSV6)/include \
	  -o mf936-agent-arm $(SRC) \
	  $(OSV6)/libssl.a $(OSV6)/libcrypto.a -s
