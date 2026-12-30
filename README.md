# Galaxy Book Go 5G on Linux

Experimental Linux 7.4 port for the **Samsung NT545XLA** with Snapdragon 8cx Gen 2 (SC8180X) and Adreno 680. Tested with Arch Linux ARM, systemd-boot and XFCE on a USB drive.

This repository builds a kernel, device trees and modules. Bring your own ARM64 root filesystem, bootloader and device firmware. Keep a working boot entry and an external keyboard available.

## Feature support

Results come from one NT545XLA across several builds. Audio tests used N-AUDIO. The checklist also covers common laptop features where the hardware is present.

- 🟢 **Working** — The listed test passed.
- 🟠 **Partial or unverified** — Only part of the feature works, or testing is incomplete.
- 🔴 **Unavailable** — The port lacks the feature, disables it, or failed the listed test.

### Boot, storage and ports

| Feature | Status | Test result or limitation |
| --- | --- | --- |
| USB boot | 🟢 Working | Both N and N-AUDIO booted Arch Linux ARM from USB. |
| Internal UFS storage | 🔴 Disabled | The USB test build disables the UFS host and PHY and omits `CONFIG_SCSI_UFS_QCOM`. |
| USB mass storage | 🟢 Working | The running system mounted its root filesystem from a USB drive. |
| Internal installation | 🔴 Not implemented | The installer and boot flow for internal UFS are not provided. |
| microSD reader | 🟠 Unverified | Verify card insertion, read/write access and safe removal. |
| USB-C peripherals | 🟠 Unverified | Check hot-plug and data transfer on each port. |
| USB-C external display | 🟠 Unverified | Check DisplayPort Alt Mode, resolution changes and reconnects on supported ports. |

### Display, graphics and desktop

| Feature | Status | Test result or limitation |
| --- | --- | --- |
| Built-in display | 🟢 Working | The eDP panel displayed the XFCE desktop using firmware PWM settings. |
| Brightness keys | 🟠 Partial | Fn+F2 and Fn+F3 change the image through XRandR. Hardware backlight control remains unverified. |
| XFCE desktop | 🟢 Working | The desktop opened and applications launched. |
| OpenGL | 🟢 Working | Mesa Freedreno rendered on the Adreno 680. |
| Vulkan | 🟢 Working | Mesa Turnip ran on the Adreno 680. |
| Firefox | 🟠 Partial | A separate Zink configuration resolved the black window. Browser GPU acceleration needs independent verification. |
| Hardware backlight control | 🔴 Not implemented | The current brightness shortcut only adjusts the displayed image. |
| Hardware video decoding | 🟠 Unverified | Confirm hardware decoding during video playback. |

### Input and power management

| Feature | Status | Test result or limitation |
| --- | --- | --- |
| Internal keyboard | 🟢 Working | The board driver registered the keyboard and accepted typing. |
| Touchpad | 🟢 Working | The multitouch driver loaded and pointer movement worked. |
| Volume keys | 🟠 Partial | XFCE maps Fn+F6 to mute and Fn+F7/F8 to volume down/up. A volume-down event was observed. |
| Suspend and resume | 🟠 Unverified | No sleep and wake cycle recorded. |
| Real-time clock (RTC) | 🔴 Unavailable | No RTC device was registered on N-AUDIO. |
| Battery gauge | 🔴 Unavailable | N-AUDIO registered no battery in the power supply subsystem. |
| AC adapter and charging | 🔴 No status reporting | No power supply device was registered. Physical charging remains unverified. |
| Lid switch | 🟠 Unverified | Check close and open events before enabling automatic suspend. |
| Power button | 🟠 Unverified | Check short-press events in the desktop session. |
| CPU frequency scaling | 🟠 Partial | N-AUDIO registered two CPU frequency policies. Frequency transitions under load need testing. |
| Thermal monitoring | 🟠 Partial | Thermal zones reported temperatures. Throttling remains unverified. |
| Touchpad gestures | 🟠 Unverified | Verify two-finger scrolling, tapping and palm rejection. |

### Networking, audio and camera

| Feature | Status | Test result or limitation |
| --- | --- | --- |
| Wi-Fi | 🟠 Partial | The QCA639x on PCIe 0 scanned for networks. Connectivity and throughput were not verified in this test. |
| Bluetooth | 🔴 Unavailable | No Bluetooth controller was registered on this boot. |
| LTE / 5G modem | 🟠 Partial | The X55 appeared on PCIe 3. MBIM commands timed out and no data session was established. |
| Headphones | 🔴 No sound | The previous driver produced no audible tone. Retest after the clock patch. |
| Built-in speakers | 🔴 No sound | The tone remained inaudible after the clock patch. See [audio diagnostics](docs/AUDIO.md). |
| Microphone | 🟠 Untested | Recording has not been tested. |
| Webcam | 🔴 Unavailable | No V4L2 capture device appeared on this boot. |
| Headset jack detection | 🔴 Failed | The jack reported disconnected with earphones inserted before the experimental clock patch. |
| Cellular data | 🔴 Failed | The modem did not establish a mobile broadband session. |
| Airplane mode | 🟠 Unverified | Check radio toggles and recovery after re-enabling wireless devices. |

## Build

Use Linux with Bash, Clang/LLVM including LLD, GNU make, GCC host tools, bc, bison, flex, patch, pkg-config, libelf and OpenSSL development headers, kmod, hexdump, xz, gzip, tar and device-tree-compiler with the libfdt tools.

1. Obtain the original **linux-7.4.tar.xz** archive from [kernel.org](https://www.kernel.org/). Check the upstream signature. The local SHA-256 pins the source used here.
2. Put the archive in `build/` at the repository root.
3. Run the build as a regular user.

```sh
JOBS=8 bash build.sh
```

The first build extracts and patches the kernel. Subsequent builds reuse `build/linux-N`. Move the build tree aside before changing patches. The build does not install anything on the host.

| Output | Use |
| --- | --- |
| `out/Nt545N.efi` | Compressed ARM64 EFI kernel |
| `out/Nt545N.dtb` | Diagnostic baseline with ADSP and X55 |
| `out/Nt545NA.dtb` | Adds the experimental WCD934x sound card |
| `out/lib/modules/7.4.0-nt545n/` | Matching kernel modules and board drivers |

The DT overlays use numeric phandles. The build checks both the base and final DTB against hashes from the test machine. Investigate any mismatch before booting. See [Installation](docs/INSTALL.md), [Audio notes](docs/AUDIO.md) and [Sources and licensing](LICENSE.md).

## Reporting results

Include the board model, boot entry, kernel release, relevant driver messages and exact reproduction steps. Remove serial numbers, account names, addresses and SIM identifiers. Keep firmware dumps, private keys and raw disk images out of issues and commits.
