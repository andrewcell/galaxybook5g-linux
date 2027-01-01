obj-m += nt545sd.o

# No -@: the installed device tree has no __symbols__.
sd.h: sd.dtso
	dtc -q -I dts -O dtb -o sd.dtbo sd.dtso
	xxd -i sd.dtbo | sed 's/^unsigned char sd_dtbo\[\]/static const unsigned char sd_dtbo[] __aligned(8)/; s/^unsigned/static const unsigned/' > sd.h
