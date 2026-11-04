CC      ?= gcc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2

# 仓库根目录（本 Makefile 位于 <repo>/src/device-agent）
ROOT    := ../..
# 构建产物目录（与 docs/README 中的目录约定一致）
ART     := $(ROOT)/build-artifacts/device-agent
OBJDIR  := $(ART)/obj

# mbedTLS 静态库（scripts/deploy/build-mbedtls.sh 生成）
MBED_HOST := $(ROOT)/build-artifacts/deps/mbedtls/host
MBED_ARM  := $(ROOT)/build-artifacts/deps/mbedtls/arm
MBED_LIBS_HOST := $(MBED_HOST)/libmbedtls.a $(MBED_HOST)/libmbedx509.a $(MBED_HOST)/libmbedcrypto.a
MBED_LIBS_ARM  := $(MBED_ARM)/libmbedtls.a $(MBED_ARM)/libmbedx509.a $(MBED_ARM)/libmbedcrypto.a

CFLAGS  += -Iinclude -I$(MBED_HOST)/include
LDLIBS   = $(MBED_LIBS_HOST) -lpthread

SRC := $(filter-out test_selftest.c test_cloud.c,$(wildcard *.c))
OBJ := $(SRC:.c=.o)
BIN := mf936-agent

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

# 精简版：静态 mbedTLS + 持久连接（x86 实测常驻 ~1MB 级）
oss:
	$(CC) $(CFLAGS) -o mf936-agent-oss $(SRC) $(LDLIBS)

# 交叉编译产物归档：把已构建的二进制/中间件复制到 build-artifacts/device-agent
archive:
	mkdir -p $(OBJDIR) $(ART)/cores
	cp -f $(OBJ) $(OBJDIR)/ 2>/dev/null || true
	cp -f $(BIN) mf936-agent-oss mf936-agent-arm test_selftest $(ART)/ 2>/dev/null || true

# ARM 交叉编译：zig 0.13 全静态（单文件零依赖）
# 关键：设备 CPU 为 ARM1136J-S（ARMv6、无 VFP、软浮点）！
#   必须用 -target arm-linux-musleabi（软浮点）+ -mcpu=arm1136j_s，
#   绝不能用 musleabihf（VFPv3 硬浮点），否则设备上 Illegal instruction。
# mbedTLS 使用 build-artifacts/deps/mbedtls/arm（同一份最小配置）。
ART_TOOLCHAINS := $(ROOT)/build-artifacts/toolchains
ZIG   := $(ART_TOOLCHAINS)/zig/zig-linux-x86_64-0.13.0/zig
arm: $(SRC) include/agent.h
	$(ZIG) cc -target arm-linux-musleabi -mcpu=arm1136j_s \
	  -std=c11 -Wall -Wextra -O2 \
	  -static -Iinclude -I$(MBED_ARM)/include \
	  -o mf936-agent-arm $(SRC) \
	  $(MBED_LIBS_ARM) -lpthread -s
