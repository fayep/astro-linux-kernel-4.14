#!/bin/bash
# Build MT6873 conninfra kernel module in Docker
# Uses ubuntu:24.04 + aarch64-linux-gnu cross-compiler
set -e

KERNEL_SRC="/Volumes/CaseSensitive/astro-linux-kernel-4.14"
KHEADERS_TXZ="/tmp/kheaders.tar.xz"
OUT_DIR="$(mktemp -d /tmp/conninfra-build-XXXXXX)"

echo "=== Build output directory: ${OUT_DIR} ==="

# Check kheaders.tar.xz is available (extracted earlier from kheaders.ko)
if [ ! -f "${KHEADERS_TXZ}" ]; then
  echo "Extracting kheaders from kheaders.ko..."
  python3 -c "
import struct
data = open('${KERNEL_SRC}/../astro_super_tools/astro/extracted/kheaders.ko', 'rb').read()
rodata_off = 0x100
rodata_size = 0x327100
with open('${KHEADERS_TXZ}', 'wb') as f:
    f.write(data[rodata_off:rodata_off+rodata_size])
"
fi

docker run --rm \
  -v "${KERNEL_SRC}:/kbuild/kernel" \
  -v "${KHEADERS_TXZ}:/kbuild/kheaders.tar.xz:ro" \
  -v "${OUT_DIR}:/kbuild/out" \
  ubuntu:24.04 \
  bash -c '
set -e

echo "=== Installing build tools ==="
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq \
  gcc \
  clang \
  llvm \
  make bc flex bison \
  libssl-dev libelf-dev python3 \
  xz-utils 2>&1 | tail -3

echo "=== Compiler version ==="
gcc --version | head -1

echo "=== Configuring kernel with k6873v1_64_defconfig ==="
cd /kbuild/kernel
make ARCH=arm64 \
  O=/kbuild/out \
  k6873v1_64_defconfig 2>&1 | tail -3

echo "=== Preparing kernel headers and scripts ==="
make ARCH=arm64 \
  O=/kbuild/out \
  -j$(nproc) prepare scripts 2>&1 | grep -E "error:|warning:|CC|HOSTCC|scripts" | head -30

echo "=== Installing kheaders autoconf (device-exact config) ==="
# Overlay the device'\''s exact autoconf.h on top of the defconfig one
mkdir -p /kbuild/kheaders_extracted
tar -xf /kbuild/kheaders.tar.xz -C /kbuild/kheaders_extracted
# Replace generated headers with device-exact ones
cp /kbuild/kheaders_extracted/include/generated/autoconf.h \
   /kbuild/out/include/generated/autoconf.h
echo "  Installed device autoconf.h (CONFIG_MTK_COMBO_CHIP=CONSYS_6873)"

echo "=== Building conninfra module ==="
CONNINFRA=/kbuild/kernel/drivers/misc/mediatek/connectivity/conninfra

make ARCH=arm64 \
  O=/kbuild/out \
  -j$(nproc) \
  M=${CONNINFRA} \
  CONNSYS_PLATFORM=mt6873 \
  MTK_PLATFORM=mt6873 \
  TARGET_BOARD_PLATFORM_CONNINFRA=mt6873 \
  KERNEL_OUT=/kbuild/out \
  modules 2>&1

echo "=== Build results ==="
find ${CONNINFRA} -name "*.ko" 2>/dev/null && echo "Module(s) built!" || echo "No .ko files found"
find ${CONNINFRA} -name "*.o" 2>/dev/null | wc -l | xargs echo "Object files built:"
'

STATUS=$?
echo ""
if [ $STATUS -eq 0 ]; then
  echo "=== BUILD SUCCEEDED ==="
else
  echo "=== BUILD FAILED (exit $STATUS) ==="
fi
echo "Build directory: ${OUT_DIR}"
