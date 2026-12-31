#!/bin/bash
set -eu
k=$PWD/build/linux-N
d=$PWD/build/power
mkdir -p "$d"
cp power/{Makefile,nt545bat.c,nt545bus.c,bus.dtso} "$k/drivers/power/reset/qcom-pon.c" "$d/"
cd "$d"
dtc -@ -I dts -O dtb -o bus.dtbo bus.dtso
xxd -i bus.dtbo | sed 's/^unsigned char bus_dtbo\[\]/static const unsigned char bus_dtbo[] __aligned(8)/' >bus.h
make -C "$k" ARCH=arm64 LLVM=1 M="$d" modules
