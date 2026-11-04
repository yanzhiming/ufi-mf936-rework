CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra
BIN     := ss-api
ROOT    := ../..

all: $(BIN)

$(BIN): ss-api.c at_sms.c at_sms.h
	$(CC) $(CFLAGS) -o $@ ss-api.c at_sms.c

# ARM 静态交叉（musl，与发布包一致）
# 设备 CPU 为 ARM1136J-S（ARMv6、无 VFP、软浮点）：必须 musleabi + -mcpu=arm1136j_s，
# 绝不能用 musleabihf（VFPv3 硬浮点），否则设备上 Illegal instruction（release_21 教训）。
arm: ss-api.c at_sms.c at_sms.h
	../../build-artifacts/toolchains/zig/zig-linux-x86_64-0.13.0/zig cc -target arm-linux-musleabi -mcpu=arm1136j_s \
	  -std=c11 -O2 -Wall -Wextra -static -s -o ss-api-arm ss-api.c at_sms.c

clean:
	rm -f $(BIN) ss-api-arm

.PHONY: all clean arm
