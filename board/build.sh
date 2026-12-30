#!/usr/bin/env bash
# Reproduce the exact base tree before applying overlays with numeric phandles.
set -euo pipefail
mkdir -p build/dt out
cpp -nostdinc -undef -D__DTS__ -x assembler-with-cpp -Iboard \
  -Ibuild/linux-N/include board/nt545-wifi-l.dts |
  dtc -q -I dts -O dtb -o build/dt/WifiL.dtb
cp audio/{card.dtso,card.sh,nt545.dtso} build/dt/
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
cp Nt545N.dtb Nt545NA.dtb ../../out/
