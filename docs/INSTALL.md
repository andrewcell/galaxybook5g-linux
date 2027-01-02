# Testing on an existing USB installation

Use a separate ARM64 test drive with a working EFI boot menu. Make a backup first. These files are specific to NT545XLA. The kernel has no embedded initramfs. Keep the working USB root parameters and check that the filesystem and storage drivers are available at boot.

## Kernel and firmware

Copy the EFI kernel and chosen DTB to fresh paths on the EFI system partition. Install the matching release directory under /usr/lib/modules on the test root and run `depmod -a 7.4.0-nt545n` there. Avoid mixing modules from other builds, including builds with the same release string.

Supply firmware from your own device under /usr/lib/firmware. The paths below are case sensitive. The audio directory uses the spelling from the base device tree.

- GPU: `qcom/sc8180x/SAMSUNG/NT545XLA/qcdxkmsuc8180.mbn`
- ADSP: `qcom/sc8180x/SAMSUNG/NP545XLA/qcadsp8180.mbn`

The distribution must also provide the required Mesa, Adreno and ath11k firmware packages. Inspect the kernel log for missing filenames. Do not flash modem update archives.

## Boot entry

Create a separate systemd-boot entry. Replace the placeholder with the USB root PARTUUID from `lsblk -o NAME,PARTUUID`. Keep the working default. The following options reproduce the experimental bring-up configuration. They keep hardware powered and may reduce battery life.

```ini
title NT545 Linux with WCD934x
linux /Nt545N.efi
devicetree /Nt545NA.dtb
options nt545.n=1 msm.separate_gpu_kms=1 nt545.gpu=1 root=PARTUUID=REPLACE_WITH_USB_ROOT_PARTUUID rootfstype=ext4 rootwait rw acpi=off efi=novamap clk_ignore_unused pd_ignore_unused regulator_ignore_unused fw_devlink=permissive console=tty0 loglevel=7
```

Choose the new entry manually. To recover, reboot into the previous entry. Leave internal storage unchanged.

## Input and desktop

On the target, install `services/touchpad` as /usr/local/lib/nt545/touchpad and the service file under /etc/systemd/system. Run `systemctl daemon-reload` and `systemctl enable --now nt545-input.service`. Use only one input service per device. The touchpad helper preserves firmware pin settings for I2C at 0x880000. The keyboard and touchpad use GPIO 125 and 104 respectively.

For XFCE on X11, build the optional helper on the target with Xlib and XInput2 headers. Install xmodmap, xrandr, xfce4-settings, libnotify and WirePlumber.

```sh
cc -std=gnu17 -O2 hotkeys/ntkeys.c -ldl -o /tmp/nt545-keys
sudo install -m755 /tmp/nt545-keys /usr/local/bin/
install -Dm644 hotkeys/nt545-keys.desktop "$HOME/.config/autostart/nt545-keys.desktop"
```

Log in again. Fn maps to XF86Launch6 on the tested keyboard. The helper adds it to Mod3. F2/F3 adjust the panel backlight through logind, or gamma brightness without the [backlight module](DRIVERS.md#backlight), F4 opens display settings, F5 toggles the touchpad, F6 toggles mute and F7/F8 adjust output volume in 5% steps. Other keyboards or layouts may map these keys differently.

If the Firefox window is black, the kernel is missing [msm-dumb-height.patch](../patches/msm-dumb-height.patch). New builds contain it, see [OpenGL windows](DRIVERS.md#opengl-windows). Earlier versions of this guide used `MESA_LOADER_DRIVER_OVERRIDE=zink GALLIUM_DRIVER=zink` instead. Remove that, because Firefox does not decode video in hardware with it.

Bluetooth, speakers, video decoding, backlight, clock and lid handling are described in [Extra drivers](DRIVERS.md).

## Battery monitor and power button

Install the matching kernel modules and run depmod first. This optional service enables the NT545XLA battery bus at 100 kHz and registers the Smart Battery at address 0x0b. Use it only with the supplied NT545XLA device tree. The overlay stays loaded until reboot. Avoid a second battery provider for the same pack.

```sh
sudo install -Dm755 power/nt545-power /usr/local/sbin/nt545-power
sudo install -Dm644 power/nt545-power.service /etc/systemd/system/nt545-power.service
sudo systemctl daemon-reload
sudo systemctl enable --now nt545-power.service
cat /sys/class/power_supply/nt545-battery/{status,capacity,current_now}
upower -e
```

A negative current indicates discharge. The driver reads the pack every 15 seconds without changing charge settings. It does not charge the battery. See [Battery charging](CHARGING.md) for that. If UPower missed the battery on first registration, restart upower.service. Disable nt545-power.service before rebooting to revert the runtime overlay.
