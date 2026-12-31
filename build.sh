#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
root=$PWD
export ARCH=arm64 LLVM=1 KBUILD_BUILD_USER=builder KBUILD_BUILD_HOST=nt545
k=$root/build/linux-N
case ${1:-all} in
 all|kernel)
   mkdir -p build out
   (cd build; sha256sum -c ../configs/linux-7.4.sha256)
   if [[ ! -e $k ]]; then
     tar -C build -xf build/linux-7.4.tar.xz
     for f in patches/*.patch; do patch -d build/linux-7.4 -p1 --fuzz=0 <"$f"; done
     mv build/linux-7.4 "$k"
   fi
   cp configs/nt545_defconfig "$k/.config"
   make -C "$k" olddefconfig
   make -C "$k" -j"${JOBS:-$(nproc)}" vmlinuz.efi modules
   cp "$k/arch/arm64/boot/vmlinuz.efi" out/Nt545N.efi
   make -C "$k" INSTALL_MOD_PATH="$root/out" INSTALL_MOD_STRIP=1 modules_install
   for m in keyboard trackpad; do
     mkdir -p build/"$m"
     cp "$m"/* build/"$m"/
     make -C "$k" M="$root/build/$m" modules
   done
   bash power/build.sh
   bash audio/machine.sh
   r=$(cat "$k/include/config/kernel.release")
   dest=out/lib/modules/$r
   mkdir -p "$dest/extra"
   cp build/{keyboard,trackpad,naudio,power}/*.ko "$dest/extra/"
   if [[ -L $dest/build ]]; then unlink "$dest/build"; fi
   depmod -b out -F "$k/System.map" -e "$r"
   [[ ${1:-all} != kernel ]] || exit 0
   ;;
 dtb) ;;
 *) echo 'Usage: bash build.sh [all|kernel|dtb]' >&2; exit 2 ;;
esac
bash board/build.sh
