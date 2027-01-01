obj-m += nt545usbc.o

# No -@: the installed device tree has no __symbols__.
usbc.h: usbc.dtso
	dtc -q -I dts -O dtb -o usbc.dtbo usbc.dtso
	xxd -i usbc.dtbo | sed 's/^unsigned char usbc_dtbo\[\]/static const unsigned char usbc_dtbo[] __aligned(8)/; s/^unsigned/static const unsigned/' > usbc.h
