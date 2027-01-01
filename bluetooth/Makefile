obj-m += nt545bt.o

# No -@: the installed device tree has no __symbols__, so the kernel would
# refuse an overlay that carries them.
bt.h: bt.dtso
	dtc -Wno-gpios_property -I dts -O dtb -o bt.dtbo bt.dtso
	xxd -i bt.dtbo | sed 's/^unsigned char bt_dtbo\[\]/static const unsigned char bt_dtbo[] __aligned(8)/; s/^unsigned/static const unsigned/' > bt.h
