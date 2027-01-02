#!/usr/bin/env bash
# Builds the modules for Bluetooth, speakers, monitor sound, video decoding, backlight, RTC,
# microSD, USB-C and battery charging.
# They load into the kernel made by build.sh, which stays unchanged: this works
# in build/linux-extras, a copy with more options and patches. Run build.sh first.
set -euo pipefail
cd "$(dirname "$0")"
root=$PWD
export ARCH=arm64 LLVM=1 KBUILD_BUILD_USER=builder KBUILD_BUILD_HOST=nt545
n=$root/build/linux-N
k=$root/build/linux-extras
j=-j${JOBS:-$(nproc)}
[[ -e $n/Module.symvers && -e build/naudio/board.c ]] || { echo 'Run build.sh first.' >&2; exit 1; }

if [[ ! -e $k ]]; then
  rm -rf "$k.new"
  cp -a --reflink=auto "$n" "$k.new"
  for f in speaker/soundwire-qcom-restart.patch speaker/speaker-feedback.patch \
    speaker/wsa881x-retry.patch monitor-sound/q6afe-displayport.patch video/venus-nt545.patch; do
    patch -d "$k.new" -p1 --fuzz=0 <"$f"
  done
  mv "$k.new" "$k"
fi
cp "$n/.config" "$k/.config"
(cd "$k"; scripts/kconfig/merge_config.sh -m .config "$root/configs/extras.config" >/dev/null)
make -C "$k" olddefconfig
while read -r o; do
  grep -qxF "$o" "$k/.config" || { echo "option not accepted: $o" >&2; exit 1; }
done < <(grep '^CONFIG_' configs/extras.config)

v=drivers/media/v4l2-core b=drivers/media/common/videobuf2 q=drivers/media/platform/qcom/venus
bluetooth=(crypto/{ecc,kpp,ecdh_generic}.ko net/bluetooth/bluetooth.ko net/bluetooth/rfcomm/rfcomm.ko
  net/bluetooth/bnep/bnep.ko net/bluetooth/hidp/hidp.ko drivers/bluetooth/{btqca,hci_uart}.ko
  drivers/power/sequencing/pwrseq-qcom-wcn.ko drivers/hid/uhid.ko drivers/input/misc/uinput.ko)
speaker=(drivers/soundwire/soundwire-qcom.ko drivers/gpio/gpio-wcd934x.ko
  sound/soc/codecs/snd-soc-{wcd934x,wsa881x}.ko sound/soc/qcom/qdsp6/q6afe.ko)
video=(drivers/clk/qcom/videocc-sm8150.ko drivers/media/mc/mc.ko $v/{videodev,v4l2-mem2mem}.ko
  $b/videobuf2-{common,memops,v4l2,dma-contig}.ko $q/venus-{core,dec}.ko)
make -C "$k" "$j" prepare modules_prepare
# mdt_loader is only built for its symbols. The main build already has it.
# Building single modules hides the symbols of all others from modpost. Let it
# warn only, add the list of the full build and check every module below.
make -C "$k" "$j" KBUILD_MODPOST_WARN=1 drivers/soc/qcom/mdt_loader.ko \
  "${bluetooth[@]}" "${speaker[@]}" "${video[@]}" 2> >(grep -v 'modpost: ' >&2)
awk -F'\t' '!seen[$2]++' "$k/Module.symvers" "$n/Module.symvers" >"$k/all.symvers"
mv "$k/all.symvers" "$k/Module.symvers"

for m in bluetooth rtc backlight video microsd charging usbc; do
  mkdir -p "build/extras/$m"
  cp "$m"/* "build/extras/$m/"
  case $m in
    bluetooth) make -C build/extras/bluetooth bt.h ;;
    video) make -C build/extras/video venus.h ;;
    microsd) make -C build/extras/microsd sd.h ;;
    charging) make -C build/extras/charging pd.h ;;
    usbc) make -C build/extras/usbc usbc.h ;;
  esac
  make -C "$k" M="$root/build/extras/$m" modules
done
rm -rf build/extras/speaker
mkdir -p build/extras/speaker
cp build/naudio/{board,common,sdw}.c build/naudio/Makefile build/extras/speaker/
patch -d build/extras/speaker -p1 --fuzz=0 <speaker/card-speaker-power.patch
patch -d build/extras/speaker -p1 --fuzz=0 <monitor-sound/card-displayport.patch
make -C "$k" M="$root/build/extras/speaker" modules

r=$(cat "$n/include/config/kernel.release")
[[ $(cat "$k/include/config/kernel.release") == "$r" ]]
dest=out/extras/lib/modules/$r/updates/nt545
rm -rf out/extras
for m in bluetooth rtc backlight video microsd charging usbc speaker; do
  mkdir -p "$dest/$m"
  cp "build/extras/$m"/*.ko "$dest/$m/"
done
for m in bluetooth speaker video; do
  declare -n list=$m
  for f in "${list[@]}"; do cp "$k/$f" "$dest/$m/"; done
done
missing=$(comm -23 <(llvm-nm -u "$dest"/*/*.ko | awk '$1 == "U" {print $2}' | sort -u) \
  <(cut -f2 "$k/Module.symvers" | sort -u))
[[ -z $missing ]] || { echo "unresolved symbols: $missing" >&2; exit 1; }
llvm-strip --strip-debug "$dest"/*/*.ko
echo "Modules are in $dest"
