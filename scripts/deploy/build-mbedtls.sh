#!/bin/sh
# 构建 mbedTLS 3.6.2 静态库（host x86_64 + ARMv6 软浮点 musl）
# 配置来自 src/device-agent/vendor/mbedtls_config_mf936.h。
# 产物：build-artifacts/deps/mbedtls/{host,arm}/{libmbed*.a,include/}
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
DEPS="$ROOT/build-artifacts/deps"
SRC="$DEPS/mbedtls-3.6.2"
OUT="$DEPS/mbedtls"
CFG="$ROOT/src/device-agent/vendor/mbedtls_config_mf936.h"
ZIG="$ROOT/build-artifacts/toolchains/zig/zig-linux-x86_64-0.13.0/zig"

TARBALL="$DEPS/mbedtls-3.6.2.tar.bz2"
URL="https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.2/mbedtls-3.6.2.tar.bz2"
SHA256="8b54fb9bcf4d5a7078028e0520acddefb7900b3e66fec7f7175bb5b7d85ccdca"

[ -f "$CFG" ] || { echo "missing config: $CFG" >&2; exit 1; }
mkdir -p "$DEPS"
if [ ! -f "$TARBALL" ]; then
    echo "==> downloading mbedTLS 3.6.2"
    curl -fL --retry 3 -o "$TARBALL" "$URL"
fi
echo "$SHA256  $TARBALL" | sha256sum -c -
[ -d "$SRC" ] || tar -xjf "$TARBALL" -C "$DEPS"

# 库与 agent 必须使用同一份配置（结构体布局随配置变化）
cp -f "$CFG" "$SRC/include/mbedtls/mbedtls_config.h"

build() {
    name=$1 cc=$2
    dest="$OUT/$name"
    echo "==> mbedTLS $name"
    make -C "$SRC/library" clean >/dev/null
    make -C "$SRC/library" -j4 \
        CC="$cc" AR=ar CFLAGS="-O2 -std=c99 -fno-strict-aliasing" \
        libmbedcrypto.a libmbedx509.a libmbedtls.a
    rm -rf "$dest"
    mkdir -p "$dest/include"
    cp "$SRC"/library/libmbedcrypto.a "$SRC"/library/libmbedx509.a \
       "$SRC"/library/libmbedtls.a "$dest"/
    cp -R "$SRC/include/mbedtls" "$SRC/include/psa" "$dest/include/" 2>/dev/null || \
        cp -R "$SRC/include/mbedtls" "$dest/include/"
}

build host gcc
[ -x "$ZIG" ] || { echo "missing zig: $ZIG" >&2; exit 1; }
build arm "$ZIG cc -target arm-linux-musleabi -mcpu=arm1136j_s"

echo "done: $OUT/{host,arm}"
