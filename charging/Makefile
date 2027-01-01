obj-m += nt545chg.o nt545pd.o

# No -@: the installed device tree has no __symbols__.
pd.h: pd.dtso
	dtc -Wno-reg_format -I dts -O dtb -o pd.dtbo pd.dtso
	xxd -i pd.dtbo | sed 's/^unsigned char pd_dtbo\[\]/static const unsigned char pd_dtbo[] __aligned(8)/' > pd.h
