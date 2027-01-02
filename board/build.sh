#!/usr/bin/env bash
# Reproduce the exact base tree before applying overlays with numeric phandles.
set -euo pipefail
mkdir -p build/dt out
cpp -nostdinc -undef -D__DTS__ -x assembler-with-cpp -Iboard \
  -Ibuild/linux-N/include board/nt545-wifi-l.dts |
  dtc -q -I dts -O dtb -o build/dt/WifiL.dtb
cp audio/{card.dtso,card.sh,nt545.dtso} speaker/speaker.dtso build/dt/
cd build/dt
echo '0ad20f48aa05683f6e335c7c7a59c167ab01925a739442d0a650fb3b18b556df  WifiL.dtb' | sha256sum -c
f=Nt545N.dtb
cp WifiL.dtb "$f"
for a in 4080000 8300000; do fdtput -t s "$f" /soc@0/remoteproc@$a status disabled; done
for x in vdda-phy-supply vdda-pll-supply; do fdtput -t x "$f" /soc@0/phy@1c0c000 "$x" "$(fdtget -t x "$f" /soc@0/phy@1c06000 "$x")"; done
for x in phy@1c0c000 pcie@1c08000; do fdtput -t s "$f" /soc@0/$x status okay; done
a=/soc@0/remoteproc@17300000/glink-edge/apr
fdtput -cp "$f" "$a/service@3"
fdtput -t s "$f" "$a" compatible qcom,apr-v2
fdtput -t s "$f" "$a" qcom,glink-channels apr_audio_svc
fdtput -t i "$f" "$a" qcom,domain 4
fdtput -t i "$f" "$a" '#address-cells' 1
fdtput -t i "$f" "$a" '#size-cells' 0
fdtput -t i "$f" "$a" qcom,intents 512 20
fdtput -t i "$f" "$a/service@3" reg 3
fdtput -t s "$f" "$a/service@3" compatible qcom,q6core
fdtput -t s "$f" "$a/service@3" qcom,protection-domain avs/audio msm/adsp/audio_pd
dtc -q -I dts -O dtb nt545.dtso -o nt.dtbo
fdtoverlay -i Nt545N.dtb -o N-audio.dtb nt.dtbo
bash card.sh
echo 'f01d0eaa4faa780acee971c57c6bc498369f33c7cea3ce3cef9f7a73dd4a0de9  Nt545NA.dtb' | sha256sum -c
# The CPU's own table also has these two steps. The driver drops steps that are
# missing here. The bandwidth values are those of the 2995.2 MHz step.
for f in Nt545N.dtb Nt545NA.dtb; do
  for hz in 3072000000 3148800000; do
    o=/opp-table-cpu4/opp-$hz
    fdtput -c "$f" $o
    fdtput -t u "$f" $o opp-hz 0 $hz
    fdtput -t u "$f" $o opp-peak-kBps 8368000 51609600
  done
done
echo '54efa4e1755903d8af74445a438f2799768e6412ae40a54982c2609fb9b44abd  Nt545N.dtb' | sha256sum -c
# The sound card with the internal speakers, on top of the tree with the full
# CPU table. Same steps as card.sh with the longer overlay.
fdtoverlay -i Nt545N.dtb -o base.dtb nt.dtbo
for v in /pm8150-s4-regulator:9e $a/service@4/dais:9f $a/service@7/dais:a0 $a/service@8/routing:a1; do
  fdtput -tx base.dtb "${v%:*}" phandle "${v#*:}"
done
dtc -q -I dts -O dtb speaker.dtso -o speaker.dtbo
fdtoverlay -i base.dtb -o Nt545N-snd.dtb speaker.dtbo
echo '92f28c17ba5c666b5df2633076e3c5a1c2ded401e71810de204720a834b11433  Nt545N-snd.dtb' | sha256sum -c
# The USB-C PHYs register their orientation switch only with this property.
cp Nt545N-snd.dtb Nt545N-usbc.dtb
for p in 88e8000 88ee000; do fdtput Nt545N-usbc.dtb /soc@0/phy@$p orientation-switch; done
echo 'f15c41c11e7cb8fee302ce12249ee340130109d9a8082e5dd9f495bc3c78e79a  Nt545N-usbc.dtb' | sha256sum -c
# The two DisplayPort controllers of the USB-C ports. Two lanes leave room for USB 3.
cp Nt545N-usbc.dtb Nt545N-dp.dtb
for a in ae90000 ae98000; do
  n=/soc@0/display-subsystem@ae00000/displayport-controller@$a
  fdtput -t s Nt545N-dp.dtb $n status okay
  fdtput -t i Nt545N-dp.dtb $n/ports/port@1/endpoint data-lanes 0 1
done
# With a charger on port B at boot, the firmware leaves a reset of its USB 3 PHY
# asserted (26, GCC_USB3_PHY_PRIM_SP1_BCR). dwc3-qcom releases all resets listed here.
fdtput -t u Nt545N-dp.dtb /soc@0/usb@a8f8800 resets 44 39 44 26
echo '2bcbd41791d9196e30c68f5f39b44e1be374cc3b1933e31926f24fa333375a45  Nt545N-dp.dtb' | sha256sum -c
# Sound for both monitors: a link to the DSP and a stream of its own for each.
# fdtput adds nodes at the front, and the order matters: q6asm numbers its
# streams by it, and the card needs the MultiMedia links before all others.
f=Nt545N-dp.dtb
c=/soc@0/display-subsystem@ae00000/displayport-controller
fdtput -tx $f $c@ae90000 phandle a8
fdtput -tx $f $c@ae98000 phandle a9
d=/soc@0/remoteproc@17300000/glink-edge/apr/service@7/dais
fdtput -r $f $d/dai@0 $d/dai@1
for i in 3 2 0 1; do
  fdtput -c $f $d/dai@$i
  fdtput -t u $f $d/dai@$i reg $i
done
for i in 2 3; do fdtput -t u $f $d/dai@$i direction 2; done
link() { # node, name, DSP side, display
  fdtput -cp $f /sound/$1/cpu
  fdtput -t s $f /sound/$1 link-name "$2"
  fdtput -tx $f /sound/$1/cpu sound-dai $3
  [[ -n ${4:-} ]] || return 0
  fdtput -c $f /sound/$1/platform
  fdtput -tx $f /sound/$1/platform sound-dai a1
  fdtput -c $f /sound/$1/codec
  fdtput -tx $f /sound/$1/codec sound-dai $4
}
fdtput -r $f /sound/mm1-dai-link /sound/mm2-dai-link
link dp1-dai-link 'DisplayPort B Playback' '9f 1' a9
link dp0-dai-link 'DisplayPort A Playback' '9f 68' a8
for i in 4 3 2 1; do link mm$i-dai-link MultiMedia$i "a0 $((i - 1))"; done
echo '8c641dc3158aab1212e76b747642cf2d719b6c6f4eed78221a6e51983c504cb6  Nt545N-dp.dtb' | sha256sum -c
cp Nt545N.dtb Nt545NA.dtb Nt545N-snd.dtb Nt545N-usbc.dtb Nt545N-dp.dtb ../../out/
