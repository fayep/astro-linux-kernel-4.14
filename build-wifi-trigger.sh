#!/bin/bash
# Build wifi_trigger.ko - triggers MTK WiFi init for CONNAC2X2_SOC3_0 module mode
set -e

KERNEL_SRC="/Volumes/CaseSensitive/astro-linux-kernel-4.14"
KHEADERS_TXZ="/tmp/kheaders.tar.xz"
OUT_DIR="$(mktemp -d /tmp/wifi-trigger-build-XXXXXX)"

echo "=== Build output directory: ${OUT_DIR} ==="

# Extract kheaders if not already done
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
  gcc clang llvm make bc flex bison \
  libssl-dev libelf-dev python3 xz-utils 2>&1 | tail -3

echo "=== Configuring kernel ==="
cd /kbuild/kernel
make ARCH=arm64 O=/kbuild/out k6873v1_64_defconfig 2>&1 | tail -3

echo "=== Preparing kernel headers and scripts ==="
make ARCH=arm64 O=/kbuild/out -j$(nproc) prepare scripts 2>&1 | grep -E "error:|HOSTCC|scripts/mod" | head -20

echo "=== Installing device autoconf.h ==="
mkdir -p /kbuild/kheaders_extracted
tar -xf /kbuild/kheaders.tar.xz -C /kbuild/kheaders_extracted
cp /kbuild/kheaders_extracted/include/generated/autoconf.h \
   /kbuild/out/include/generated/autoconf.h

echo "=== Adding connectivity module symbol CRCs to Module.symvers ==="
# These CRCs were extracted via nm from the built modules:
#   mtk_wcn_wmt_wifi_init: from wmt_chrdev_wifi.ko (__crc_ = 0x1346d023)
#   mtk_wcn_wlan_gen4_init: from wlan_drv_gen4m.ko (__crc_ = 0x4aa8be9b)
cat /kbuild/kernel/drivers/misc/mediatek/connectivity/Module.symvers \
    >> /kbuild/out/Module.symvers
cat >> /kbuild/out/Module.symvers << "SYMEOF"
0x1346d023	mtk_wcn_wmt_wifi_init	wmt_chrdev_wifi	EXPORT_SYMBOL
0x4aa8be9b	mtk_wcn_wlan_gen4_init	wlan_drv_gen4m	EXPORT_SYMBOL
SYMEOF

echo "=== Building wifi_trigger module ==="
make ARCH=arm64 O=/kbuild/out -j$(nproc) \
  M=/kbuild/kernel/wifi_trigger \
  KERNEL_OUT=/kbuild/out \
  modules 2>&1

echo "=== Results ==="
ls -la /kbuild/kernel/wifi_trigger/wifi_trigger.ko 2>/dev/null && echo "wifi_trigger.ko built!" || echo "FAILED: no .ko"
'

STATUS=$?
echo ""
if [ $STATUS -eq 0 ]; then
  echo "=== BUILD SUCCEEDED ==="
  echo "Module: ${KERNEL_SRC}/wifi_trigger/wifi_trigger.ko"
else
  echo "=== BUILD FAILED (exit $STATUS) ==="
fi
echo "Build dir: ${OUT_DIR}"
