# Galaxy Book Go 5G on Linux

Experimental Linux 7.4 port for the **Samsung NT545XLA** with Snapdragon 8cx Gen 2 (SC8180X) and Adreno 680. Tested with Arch Linux ARM, systemd-boot and XFCE on a USB drive.

This repository builds a kernel, device trees and modules. Bring your own ARM64 root filesystem, bootloader and device firmware. Keep a working boot entry and an external keyboard available.

## Feature support

Results come from one NT545XLA across several builds. The checklist also covers common laptop features where the hardware is present.

- 🟢 **Working** — The listed test passed.
- 🟠 **Partial** — Some functionality has been demonstrated.
- 🔴 **Unverified or unavailable** — See the status label for the reason. Unverified features have no confirmed test result.

The driver column includes kernel drivers and relevant user-space tools. Candidates are possible drivers for future tests. A dash means the board-specific driver has not been identified.

### Boot, storage and ports

| Feature | Status | Driver or software | Test result or limitation |
| --- | --- | --- | --- |
| USB boot | 🟢 Working | systemd-boot, EFI stub, `xhci-hcd` | Arch Linux ARM booted from USB. |
| Internal UFS storage | 🟠 Partial, read only | `ufs-qcom` with a guard that refuses writes (not yet in this repository) | In a separate check the 256 GB Samsung KLUEG8UHDC came up on the first try. The Windows partition table was readable and the health data showed no wear warning. No write was attempted and it is off in normal boots. The build of this repository disables the UFS host and PHY and omits `CONFIG_SCSI_UFS_QCOM`. The power supplies in the device tree still need correcting before regular use. |
| USB mass storage | 🟢 Working | `usb-storage`, `sd_mod` | The running system mounted its root filesystem from a USB drive. |
| Internal installation | 🔴 Not implemented | `ufs-qcom` (disabled), EFI stub | The installer and boot flow for internal UFS are not provided. |
| microSD reader | 🟢 Working | `sdhci-msm`, [nt545sd](microsd/nt545sd.c) | A 32 GB card was read and written with matching checksums at 7 to 30 MB/s and recognised again after each insertion. A timer starts the reader 90 seconds after boot. Cards of 64 GB and more and suspend are untested. |
| USB-C peripherals | 🟢 Working | `dwc3-qcom-legacy`, `xhci-hcd`, [nt545usbc](usbc/nt545usbc.c) | A card reader came up at 5 Gbps on both ports in both plug directions and read at 69 MB/s. It also works when plugged in at boot and while the other port charges. A dock with a USB 3 hub and a network adapter works as well. One USB stick kept disconnecting before the driver existed and was not tested again. USB on port B also starts with a charger attached there at boot. Drives that need a lot of power and suspend are untested. |
| USB-C external display | 🟠 Partial | `msm_dp` with [a fix](patches/msm-dp-failed-link.patch), [nt545usbc](usbc/nt545usbc.c) | One HDMI dock showed 3840x2160 at 30 Hz on both ports, next to the internal panel, with USB 3 and the dock's network adapter in use. It also works when plugged in at boot and while the other port charges. The driver uses two lanes, so 4K at 60 Hz is not available. A [helper](usbc/nt545-monitor-switch) for XFCE switches the picture on after the dock moves to the other port. Other adapters and modes and suspend are untested. |

### Display, graphics and desktop

| Feature | Status | Driver or software | Test result or limitation |
| --- | --- | --- | --- |
| Built-in display | 🟢 Working | `msm_dpu`, MSM eDP, [panel-edp](patches/panel-edp.c.patch) | The eDP panel displayed the XFCE desktop using firmware PWM settings. |
| Brightness keys | 🟠 Partial | [nt545-keys](hotkeys/ntkeys.c), logind, XRandR | Fn+F2 and Fn+F3 set the hardware backlight through logind when [nt545bl](backlight/nt545bl.c) is loaded. Without it they only dim the image through XRandR. |
| XFCE desktop | 🟢 Working | Xorg, DRM/KMS (`msm`) | The desktop opened and applications launched. |
| OpenGL | 🟢 Working | `msm` / `adreno` with [a fix](patches/msm-dumb-height.patch), Mesa Freedreno | Mesa Freedreno rendered on the Adreno 680. Without the fix, larger windows stay black or the program crashes unless their height is a multiple of 4. |
| Vulkan | 🟢 Working | `msm` / `adreno`, Mesa Turnip | Mesa Turnip ran on the Adreno 680. |
| Firefox | 🟢 Working | Mesa Freedreno with [the window fix](patches/msm-dumb-height.patch), FFmpeg V4L2 M2M | Firefox 162 showed windows of all tested heights and decoded H.264 and HEVC in hardware, including YouTube at 60 frames per second. VP9 and AV1 are decoded in software, see [Firefox](docs/DRIVERS.md#firefox). Full screen and long playback are untested. |
| Hardware backlight control | 🟠 Partial | [nt545bl](backlight/nt545bl.c) for the PMC8180C PWM | Visible brightness changes confirmed between about 7% and 100% PWM duty. The module loads at boot and the level is restored after a reboot. |
| Hardware video decoding | 🟠 Partial | `venus` with [this patch](video/venus-nt545.patch), based on the [Surface Pro X SQ2 patches](https://github.com/robertijtsma/surface-pro-x-sq2-linux), FFmpeg V4L2 M2M | Short H.264, HEVC, VP8 and VP9 clips between 144p and 4K decoded with output identical to software decoding, up to six at a time. It needs the decoder firmware from the laptop's own Windows installation, which is not provided here, and two [FFmpeg patches](docs/DRIVERS.md#ffmpeg). 10-bit video and a change of the picture size within a raw stream do not work. Long playback is untested. |

### Input and power management

| Feature | Status | Driver or software | Test result or limitation |
| --- | --- | --- | --- |
| Internal keyboard | 🟢 Working | [nt545kbd](keyboard/board.c), `i2c_hid` | The board driver registered the keyboard and accepted typing. |
| Touchpad | 🟢 Working | [tcpdbus](trackpad/tcpdbus.c), [nt545tp](trackpad/nt545tp.c), `hid_multitouch` | The multitouch driver loaded and pointer movement worked. |
| Volume keys | 🟠 Partial | [nt545-keys](hotkeys/ntkeys.c), WirePlumber | XFCE maps Fn+F6 to mute and Fn+F7/F8 to volume down/up. A volume-down event was observed. |
| Suspend and resume | 🔴 Unverified | Linux PM core, platform firmware | No sleep and wake cycle recorded. |
| Real-time clock (RTC) | 🟠 Partial | [nt545rtc](rtc/nt545rtc.c) for the PMC8180 counter | The clock is right before the network is up, also after a reboot. The driver only reads the counter and keeps the date offset in Linux. A full power-off is not yet tested, and wake alarms are not supported. |
| Battery gauge | 🟢 Working | [nt545bat](power/nt545bat.c), UPower | Reads capacity, voltage, current, temperature and cycle count directly from the pack. |
| AC adapter and charging | 🟠 Partial | [nt545chg](charging/nt545chg.c) for the TI BQ25710 | Port A with a 12 V / 3 A USB-PD adapter charged at about 515 mA, limited to 512 mA nominal, and resumed after two reconnects. Charging stopped by itself at 100%, and the charger came back after a reboot with the adapter attached and a full battery. Port B charged the same way in both plug directions once it was enabled. A reboot with the adapter on port B and a partly charged battery worked too. Faster charging, a start from power-off while charging and suspend are unverified. The driver only observes until it is enabled. Read [Battery charging](docs/CHARGING.md) first. |
| Lid switch | 🟠 Partial | `gpio-keys`, [nt545-lid](lid/nt545-lid) | Four closes and opens were all detected. The XFCE lock screen stayed black after opening until a key was pressed. A helper for that is installed but not yet checked with the real lid. Do not enable suspend on lid close, because suspend is not yet tested. |
| Power button | 🟠 Partial | `qcom-pon`, `pm8941-pwrkey` | The input device registered. Physical short-press behavior is unverified. |
| CPU frequency scaling | 🟢 Working | `qcom-cpufreq-hw` | Both clusters change speed with load: 300 to 1766 MHz and 826 to 3149 MHz. All eight cores held the top speed for 28 seconds at up to 69 °C without throttling. Longer loads are not yet tested. |
| Thermal monitoring | 🟠 Partial | `qcom-tsens` | Thermal zones reported temperatures. Throttling remains unverified. |
| Touchpad gestures | 🔴 Unverified | `hid_multitouch`, libinput | Verify two-finger scrolling, tapping and palm rejection. |

### Networking, audio and camera

| Feature | Status | Driver or software | Test result or limitation |
| --- | --- | --- | --- |
| Wi-Fi | 🟢 Working | `ath11k_pci`, `ath11k` | The QCA6390 connected to a 5 GHz Wi-Fi 6 network with NetworkManager. In the local network it received at 530 to 720 Mbit/s and sent at 710 to 910 Mbit/s, also during a Bluetooth scan, and lost none of 250 pings. It reconnects by itself after a reboot and after being switched off and on. 2.4 GHz, range, long use and suspend are untested. |
| Bluetooth | 🟠 Partial | `hci_uart` with `btqca` for the QCA6390, [nt545bt](bluetooth/nt545bt.c) to enable the chip, BlueZ | The controller starts at boot with its factory address. A Bluetooth LE mouse and a classic Bluetooth headset were paired and work. Wi-Fi scanning still works alongside it. Reconnecting after a reboot, the headset microphone and suspend are not yet verified. |
| LTE / 5G modem | 🟠 Partial | `mhi_pci_generic`, `mhi_wwan_ctrl` | The X55 appeared on PCIe 3. MBIM commands timed out and no data session was established. |
| Headphones | 🟢 Working | [nt545audio](audio/machine.sh), `snd_soc_wcd934x`, [UCM](audio/ucm/HiFi.conf) | Audible 3.5 mm playback confirmed at 48 kHz with the clock patch. |
| Built-in speakers | 🟠 Partial | `snd_soc_wsa881x` over the WCD9340 SoundWire bus with [these patches](speaker) | Earlier tones went to the line outputs, but the calibration data of this laptop puts the speakers on the codec's digital speaker channels. Both WSA881x amplifiers work and both speakers are audible. The driver powers them through GPIO163 and GPIO165 only while in use and the sound profile keeps the level at -10 dB, because Linux has no speaker protection. Desktop sound plays through them and moves to the headphones when they are plugged in. See [audio diagnostics](docs/AUDIO.md). |
| Monitor sound | 🟢 Working | `msm_dp`, `q6afe` and the sound card with [these patches](monitor-sound), [UCM](audio/ucm/HiFi.conf) | A listener heard the left and right test tones on a monitor behind an HDMI dock, on both USB-C ports, and Firefox through the desktop. Sound comes back by itself after the cable was pulled during playback. Only 48 kHz stereo and one monitor were tested. |
| Microphone | 🔴 Unverified | Candidate — `snd_soc_wcd934x`, QDSP6 | Recording has not been tested. |
| Webcam | 🔴 Unavailable | — | No V4L2 capture device appeared on this boot. |
| Headset jack detection | 🟢 Working | [snd_soc_wcd934x](patches/wcd934x-mbhc.patch), `snd_soc_wcd_mbhc` | The jack and headphone switch both tracked insertion and removal. |
| Cellular data | 🔴 Failed | `mhi_wwan_mbim`, `wwan` | The modem did not establish a mobile broadband session. |
| Airplane mode | 🔴 Unverified | `rfkill` (radio control) | Check radio toggles and recovery after re-enabling wireless devices. |

## Build

Use Linux with Bash, Clang/LLVM including LLD, GNU make, GCC host tools, bc, bison, flex, patch, pkg-config, libelf and OpenSSL development headers, kmod, hexdump, xxd, xz, gzip, tar and device-tree-compiler with the libfdt tools.

1. Obtain the original **linux-7.4.tar.xz** archive from [kernel.org](https://www.kernel.org/). Check the upstream signature. The local SHA-256 pins the source used here.
2. Put the archive in `build/` at the repository root.
3. Run the build as a regular user.

```sh
JOBS=8 bash build.sh
```

Then run `bash extras.sh` for Bluetooth, speakers, monitor sound, video decoding, backlight, the clock, the microSD reader, the USB-C ports and battery charging. See [Extra drivers](docs/DRIVERS.md) for what it builds and how to install it.

The first build extracts and patches the kernel. Subsequent builds reuse `build/linux-N`. Move the build tree aside before changing patches. The build does not install anything on the host.

| Output | Use |
| --- | --- |
| `out/Nt545N.efi` | Compressed ARM64 EFI kernel |
| `out/Nt545N.dtb` | Diagnostic baseline with ADSP and X55 |
| `out/Nt545NA.dtb` | Adds the experimental WCD934x sound card |
| `out/Nt545N-snd.dtb` | `Nt545N.dtb` with the sound card and the internal speakers, for use with the extra drivers |
| `out/Nt545N-usbc.dtb` | `Nt545N-snd.dtb` with orientation switching for the USB-C ports |
| `out/Nt545N-dp.dtb` | `Nt545N-usbc.dtb` with monitor outputs and their sound on the USB-C ports |
| `out/lib/modules/7.4.0-nt545n/` | Matching kernel modules and board drivers |
| `out/extras/` | Modules from `extras.sh` |

The DT overlays use numeric phandles. The build checks both the base and final DTB against hashes from the test machine. Investigate any mismatch before booting. See [Installation](docs/INSTALL.md), [Extra drivers](docs/DRIVERS.md), [Audio notes](docs/AUDIO.md), [DSP crashes](docs/AUDIO.md#dsp-crashes) and [Sources and licensing](LICENSE.md).

## Reporting results

Include the board model, boot entry, kernel release, relevant driver messages and exact reproduction steps. Remove serial numbers, account names, addresses and SIM identifiers. Keep firmware dumps, private keys and raw disk images out of issues and commits.
