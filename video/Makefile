obj-m += nt545venus.o

# No -@: the installed device tree has no __symbols__.
venus.h: venus.dtso
	dtc -q -I dts -O dtb -o venus.dtbo venus.dtso
	xxd -i venus.dtbo | sed 's/^unsigned char venus_dtbo\[\]/static const unsigned char venus_dtbo[] __aligned(8)/; s/^unsigned/static const unsigned/' > venus.h
