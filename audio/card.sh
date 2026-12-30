set -eu
a=/soc@0/remoteproc@17300000/glink-edge/apr
cp N-audio.dtb base.dtb
for v in /pm8150-s4-regulator:9e $a/service@4/dais:9f $a/service@7/dais:a0 $a/service@8/routing:a1; do
 fdtput -tx base.dtb "${v%:*}" phandle "${v#*:}"
done
dtc -q -I dts -O dtb card.dtso -o card.dtbo
fdtoverlay -i base.dtb -o Nt545NA.dtb card.dtbo
dtc -q -I dtb -O dts Nt545NA.dtb >/dev/null
fdtget -tx Nt545NA.dtb /sound/slim-dai-link/codec sound-dai
fdtget -tx Nt545NA.dtb /soc@0/slim-ngd@171c0000/slim@1/codec@1,0 phandle
