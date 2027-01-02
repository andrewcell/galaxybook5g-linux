# Extra drivers

These modules and helpers add Bluetooth, internal speakers, sound on a monitor, hardware video decoding, panel backlight, the real-time clock, the microSD reader, the USB-C ports and lid handling to the kernel from `build.sh`. They are made for the NT545XLA only. The board modules check the machine name or the device tree and refuse to load elsewhere.

Battery charging has its own guide, [Battery charging](CHARGING.md), because it controls the battery directly. Internal storage is not included. It has only been read in a separate check.

## Build

```sh
bash build.sh
bash extras.sh
```

`extras.sh` copies the kernel tree to `build/linux-extras`, adds the options from [extras.config](../configs/extras.config) and the patches below, and builds only the modules it needs. The kernel image stays the same. On a file system without reflinks the copy needs as much space as the first tree. Move `build/linux-extras` aside after changing a patch.

The result is `out/extras/lib/modules/7.4.0-nt545n/updates/nt545/`, with one directory per feature. Copy the ones you want to the same place under /usr/lib/modules on the laptop, then run `sudo depmod -a 7.4.0-nt545n`. Modules in `updates` take priority over the ones from the main build. Read the section of a feature before you copy its modules, and keep a boot entry that works without them.

Use `out/Nt545N-dp.dtb` as the device tree for all features here. It is `Nt545N.dtb` with the sound card, the speakers, the USB-C ports and monitors with sound. `out/Nt545N-usbc.dtb` is the same without monitors, and `out/Nt545N-snd.dtb` has no USB-C part.

The commands below run on the laptop in a copy of this repository. Reboot after installing. The Bluetooth, video, microSD and USB-C device tree additions stay until the next reboot, and reloading the sound modules in a running system can break the sound card.

| Feature | Sources | Modules |
| --- | --- | --- |
| Bluetooth | [bluetooth](../bluetooth) | `nt545bt`, `hci_uart`, `btqca`, `bluetooth` and helpers |
| Speakers and monitor sound | [speaker](../speaker), [monitor-sound](../monitor-sound) | `nt545audio`, `snd-soc-wcd934x`, `snd-soc-wsa881x`, `soundwire-qcom`, `gpio-wcd934x`, `q6afe` |
| Video decoding | [video](../video) | `nt545venus`, `venus-core`, `venus-dec`, `videocc-sm8150` and helpers |
| Backlight | [backlight](../backlight) | `nt545bl` |
| Real-time clock | [rtc](../rtc) | `nt545rtc` |
| microSD | [microsd](../microsd) | `nt545sd` |
| USB-C | [usbc](../usbc) | `nt545usbc`, and `nt545pd` from charging |
| Charging | [charging](../charging) | `nt545chg`, `nt545pd` |
| Lid | [lid](../lid) | none, a Python helper |

## Bluetooth

The QCA6390 needs GPIO 170 (BT_EN). The firmware leaves this pin unowned, so `nt545bt` claims it first and then adds the controller to the device tree. Install BlueZ (`bluez`, `bluez-utils`), Python and the `qca/htbtfw20.tlv` and `qca/htnv20.bin` files from linux-firmware.

The controller has no address of its own under Linux. Use the one Windows shows: run `getmac /v` there and take the physical address of the Bluetooth connection. The address identifies your laptop, so keep it out of bug reports.

```sh
sudo install -m600 /dev/null /etc/nt545-bt.addr
sudoedit /etc/nt545-bt.addr          # one line, aa:bb:cc:dd:ee:ff
sudo install -Dm755 bluetooth/nt545-bt /usr/local/sbin/nt545-bt
sudo install -Dm644 bluetooth/nt545-bt.service /etc/systemd/system/nt545-bt.service
sudo systemctl daemon-reload
sudo systemctl enable nt545-bt.service bluetooth.service
```

If the laptop hangs or resets during a start, later boots skip Bluetooth until you run `sudo nt545-bt reset`. `nt545-bt status` shows the state.

## Speakers

Linux has no speaker protection on this laptop. Too much level can damage the speakers. The card driver limits the digital volume to 0 dB and the amplifiers to +12 dB, and the sound profile sets -10 dB. Keep that level. The chip temperature was only watched for about 25 seconds of music.

1. Install the speaker modules, including `gpio-wcd934x`.
2. Install the sound profile and the WirePlumber file as described in the [audio notes](AUDIO.md#playback-check).
3. Boot with `Nt545N-dp.dtb` or another of the trees with sound. The profile then offers the speakers and switches to the headphones when they are plugged in.

| Patch | Purpose |
| --- | --- |
| [soundwire-qcom-restart](../speaker/soundwire-qcom-restart.patch) | Restarts the SoundWire bus fully after the amplifiers were powered down, and uses the last port. |
| [speaker-feedback](../speaker/speaker-feedback.patch) | Reads the fixed port map of the amplifiers, limits their gain control and adds their voltage and current feedback for measurements. |
| [card-speaker-power](../speaker/card-speaker-power.patch) | Switches GPIO 163 and 165 with the speakers and sets the volume limits. |
| [wsa881x-retry](../speaker/wsa881x-retry.patch) | Powers an amplifier up a second time if it does not answer. Without it the desktop had no speakers in two of twelve boots, both with the first use more than nine minutes after boot. Since then the case has not come up again, so the retry itself is unproven. |

## Monitor sound

A monitor on a USB-C port plays sound through the audio DSP. The speaker modules from `extras.sh` already contain the driver part.

1. Install all speaker modules together, including the new `q6afe`, and `Nt545N-dp.dtb` from the same build. Do not combine this device tree with older sound modules, or the other way round.
2. Install the current [HiFi.conf](../audio/ucm/HiFi.conf) as described in the [audio notes](AUDIO.md#playback-check) and reboot.
3. Choose "NT545 Monitor on port A" or "port B" as the output, for example in `pavucontrol`. The speakers stay the default until you do. Turn the monitor's volume down first, because its output starts at a high level.

Before you install a mixer program on Arch Linux, update the whole system. `pavucontrol` does not start with an older glib2.

| Patch | Purpose |
| --- | --- |
| [q6afe-displayport](../monitor-sound/q6afe-displayport.patch) | Lets the DSP's DisplayPort output serve both USB-C ports, and keeps it off while no monitor runs. |
| [card-displayport](../monitor-sound/card-displayport.patch) | Starts the display's sound before the DSP, and restarts a stream when the monitor is back. |

`build/linux-extras` from an older build needs these patches once. Or move the directory aside, and `extras.sh` makes a new one.

```sh
patch -d build/linux-extras -p1 <speaker/wsa881x-retry.patch
patch -d build/linux-extras -p1 <monitor-sound/q6afe-displayport.patch
bash build.sh dtb
bash extras.sh
```

Tested at 48 kHz stereo with one monitor on an HDMI dock, on each port. [Audio notes](AUDIO.md#monitor-sound) explain how it works.

## Video decoding

Install `nt545venus.conf` before the modules. The modules must not load early in the boot, because that can reset the laptop. The timer starts the decoder 60 seconds after boot. Do not suspend the laptop while the decoder is loaded.

```sh
sudo install -Dm644 video/nt545venus.conf /etc/modprobe.d/nt545venus.conf
sudo install -Dm755 video/nt545-venus /usr/local/sbin/nt545-venus
sudo install -Dm644 -t /etc/systemd/system video/nt545-venus.service video/nt545-venus.timer
sudo systemctl daemon-reload
sudo systemctl enable nt545-venus.timer
```

The decoder needs `qcvss8180.mbn` from the Windows driver store of your own laptop (`C:\Windows\System32\DriverStore\FileRepository`, in the `qcdx8180.inf_arm64_*` directory). Copy it to /usr/lib/firmware/qcom/sc8180x/SAMSUNG/NT545XLA/. It is not provided here. The driver accepts only the tested version, VIDEO.IR.1.2-00079-PROD-2 with this SHA-256:

```text
e6eda8bbdc505d05a33297643657cc5a8ec222cd3332bee014c278765ce7fe9a
```

If the laptop resets during a start, later boots skip the decoder until you run `sudo nt545-venus reset`. Tested with short H.264, HEVC, VP8 and VP9 clips between 144p and 4K. 10-bit video is not supported.

### FFmpeg

FFmpeg n9.1 needs two patches for this decoder. Apply them in this order:

| Patch | Purpose |
| --- | --- |
| [ffmpeg-v4l2m2m-keep-packet.patch](../video/ffmpeg-v4l2m2m-keep-packet.patch) | Keeps frames that were lost at the start of a stream |
| [ffmpeg-v4l2m2m-drm-prime.patch](../video/ffmpeg-v4l2m2m-drm-prime.patch) | Hands frames over as DMA-BUFs when a program asks for them, as Firefox does. Adds seeking, frame durations and the colour description of the stream, and drops the empty frames that came out for hidden VP9 frames. |

```sh
patch -d ffmpeg -p1 <video/ffmpeg-v4l2m2m-keep-packet.patch
patch -d ffmpeg -p1 <video/ffmpeg-v4l2m2m-drm-prime.patch
```

Then build FFmpeg with the options that `ffmpeg -buildconf` shows for your distribution's package, and replace only `libavcodec.so.63`. Keep a copy of the original. Test with `ffmpeg -c:v h264_v4l2m2m -i clip.mp4 -f null -`. An update of the FFmpeg package removes the patches.

### Firefox

Firefox 162 uses the decoder for H.264 and HEVC without further settings once the patched FFmpeg is installed. It needs the default graphics driver, see [OpenGL windows](#opengl-windows). With Mesa's Zink it decodes in software.

VP9 and AV1 stay in software. Firefox 162 prefers its own VP9 decoder, and the hardware has no AV1. To make sites like YouTube send H.264 instead, set these in about:config. YouTube then offers at most 1080p.

```text
media.mediasource.vp9.enabled = false
media.av1.enabled = false
```

The development version of Firefox 164 has `media.prefer-ffmpeg`, which should allow VP9 in hardware. That is untested.

The decoder belongs to the user whose session is active. A Firefox that starts while the screen is locked decodes in software until it is restarted.

## OpenGL windows

The display and the GPU are separate devices here, so window buffers come from the display driver. It made them exactly as high as the window, while Mesa's Freedreno expects room for a multiple of 4 rows and refuses smaller buffers. Larger windows with other heights then stayed black, as in Firefox, or the program crashed, as `glxgears -geometry 1280x946` did. [msm-dumb-height.patch](../patches/msm-dumb-height.patch) makes the buffers large enough.

A new build contains it. In an existing build tree, apply it first:

```sh
patch -d build/linux-N -p1 <patches/msm-dumb-height.patch
bash build.sh
```

Then install the new `msm.ko` from `out/lib/modules` and reboot.

## Backlight

`nt545bl` changes only the duty cycle of the panel's PWM and refuses to load if the firmware left it in another state. The lowest level keeps the panel readable.

```sh
sudo install -Dm644 backlight/nt545bl.conf /etc/modules-load.d/nt545bl.conf
```

The [hotkey helper](../hotkeys/ntkeys.c) then uses the real backlight for F2 and F3. See [Installation](INSTALL.md#input-and-desktop) to build it.

## Real-time clock

The PMIC counter is shared with Windows, so the driver never writes to it. Linux keeps its own offset in /var/lib/nt545-rtc. The first boot needs network time once. Wake alarms are not supported and a full power-off is not tested.

```sh
sudo install -Dm755 rtc/nt545-rtc /usr/local/sbin/nt545-rtc
sudo install -Dm644 -t /etc/systemd/system rtc/nt545-rtc.service rtc/nt545-rtc-save.service rtc/nt545-rtc-save.timer
sudo systemctl daemon-reload
sudo systemctl enable nt545-rtc.service nt545-rtc-save.timer
```

## microSD

`nt545sd` adds the card reader (SDC2) and its two supplies to the running device tree until the next reboot. The SD host driver is part of the kernel. The reader runs at 100 MHz. 200 MHz needs a clock source that is off when the rate is set, so it is not offered.

```sh
sudo install -Dm755 microsd/nt545-sd /usr/local/sbin/nt545-sd
sudo install -Dm644 -t /etc/systemd/system microsd/nt545-sd.service microsd/nt545-sd.timer
sudo systemctl daemon-reload
sudo systemctl enable nt545-sd.timer
```

The timer starts the reader 90 seconds after boot and only if the audio DSP is running. If the laptop hangs during a start, later boots skip it until you run `sudo nt545-sd reset`. Unmount a card before you remove it.

Tested with one 32 GB SDHC card: 256 MiB read and written with matching checksums at 7 to 30 MB/s, and three insertions in a row. The start by the timer works as well. Larger cards, other brands, removal during a write and suspend are not tested.

## USB-C ports

The port controllers detect a device by themselves, but the host has to switch on the 5 V supply and set the plug direction. `nt545usbc` does both, in the SoC's PHY and in the PS5169 redriver of each port. Without it, a device gets no power.

For a monitor, the driver also starts DisplayPort alternate mode, chooses the pins, connects the AUX lines and tells the display driver. It always uses two of the four lanes and keeps USB 3 on the others. Load it with `displayport=0` to leave monitors alone.

It switches 5 V on only if the port controller reports a device twice in a row and no short or moisture, and off when the device is unplugged, a fault appears or the driver stops. It does not measure the current.

1. Install `nt545usbc` and the modules from `charging`. The port controllers are reached through `nt545pd`. Charging itself can stay off.
2. Boot with `Nt545N-dp.dtb`. Keep the entry with the previous device tree. With `Nt545N-usbc.dtb` there are no monitors, and with the older trees USB 3 works in one plug direction only.
3. If you use the charging service, also install the current `nt545-charge` and `nt545chg`. Older versions treat a powered device as a fault.

```sh
sudo install -Dm644 usbc/nt545-usbc.service /etc/systemd/system/nt545-usbc.service
sudo systemctl daemon-reload
sudo systemctl enable nt545-usbc.service
```

After a reboot, `cat /sys/bus/platform/devices/*nt545-usb-c/ports` shows both ports. Plug in a device to see which one is A. Only port A charges by default, see [Battery charging](CHARGING.md#install).

Tested with one USB 3 card reader: 5 Gbps on both ports in both directions, 69 MB/s, plugged in at boot and while running, and on each port while the other one charged at 12 V. Drives that need a lot of power and suspend are not tested.

Monitors were tested with one dock that has HDMI, a USB 3 hub and a network adapter: 3840x2160 at 30 Hz on both ports, plugged in before and after boot, and while the other port charged. 2560x1440 at 60 Hz should fit into two lanes but was not tried. Other adapters are not tested. For sound see [Monitor sound](#monitor-sound).

XFCE keeps an unplugged monitor switched on. With a 4K monitor there is then no room for the same one on the other port, and it stays dark after you move the dock. This helper switches the old output off and the new one on, to the right of the laptop's screen. It does not touch monitors that you switched off in the settings, and it does not run on the login screen.

```sh
sudo install -Dm755 usbc/nt545-monitor-switch /usr/local/bin/nt545-monitor-switch
sudo install -Dm644 usbc/nt545-monitor-switch.desktop /etc/xdg/autostart/nt545-monitor-switch.desktop
```

It needs `xrandr` and starts at the next login.

The first version of the monitor support (`d73e2b2`) had two faults. Both are fixed, but the fixes are not in `nt545usbc`:

- The laptop could hang when the desktop ended, for example on shutdown, after a monitor had been unplugged. The console switched the missing monitor on again, and `msm` then read registers without their clock. [msm-dp-failed-link.patch](../patches/msm-dp-failed-link.patch) is needed for monitors.
- With a charger on port B at boot, USB stayed off on that port. The new `Nt545N-dp.dtb` releases the reset that the firmware leaves asserted. `Nt545N-usbc.dtb` and older trees still have the fault.

A new build contains both. In an existing build tree, apply the patch first, because `build.sh` patches only a new tree:

```sh
patch -d build/linux-N -p1 <patches/msm-dp-failed-link.patch
bash build.sh
```

Then install the new `msm.ko` from `out/lib/modules` and `out/Nt545N-dp.dtb`, and reboot. Do not unplug a monitor before that reboot.

## Lid

Suspend is not tested on this laptop, so the logind file turns off suspend on lid close. The helper turns the panel off instead and wakes the LightDM lock screen on opening. It is written for XFCE on X11 with LightDM and needs Python and `xset`. It has passed a simulated run but has not been checked with the real lid yet.

```sh
sudo install -Dm755 lid/nt545-lid /usr/local/sbin/nt545-lid
sudo install -Dm644 lid/nt545-lid.conf /etc/systemd/logind.conf.d/nt545-lid.conf
sudo install -Dm644 lid/nt545-lid.service /etc/systemd/system/nt545-lid.service
sudo systemctl daemon-reload
sudo systemctl enable nt545-lid.service
```
