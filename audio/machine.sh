set -eu
k=$PWD/build/linux-N
q=$k/sound/soc/qcom
d=$PWD/build/naudio
mkdir -p "$d"
cp "$q/common.c" "$q/sdw.c" "$d/"
sed 's/qcom,sdm845-sndcard/samsung,nt545-audio/; /\.compatible = "qcom,db845c-sndcard"/d; /\.compatible = "lenovo,yoga-c630-sndcard"/d; s/\.name = "sdm845-sndcard"/.name = "nt545-audio"/' "$q/sdm845.c" >"$d/board.c"
cat >"$d/Makefile" <<'MK'
obj-m += nt545audio.o
nt545audio-y := board.o common.o sdw.o
ccflags-y += -I$(srctree)/sound/soc/qcom
MK
sed -i '/rt5663_sel_asrc_clk_src(/,/RT5663_CLK_SEL_I2S1_ASRC);/d' "$d/board.c"
make -s -C "$k" ARCH=arm64 LLVM=1 M="$d" modules
