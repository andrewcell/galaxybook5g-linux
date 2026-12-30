# Galaxy Book Go 5G on Linux

Experimental Linux 7.4 port for the **Samsung NT545XLA** with Snapdragon 8cx Gen 2 (SC8180X) and Adreno 680. Tested with Arch Linux ARM, systemd-boot and XFCE on a USB drive.

This repository builds a kernel, device trees and modules. Bring your own ARM64 root filesystem, bootloader and device firmware. Keep a working boot entry and an external keyboard available.

## Feature support

These results cover one NT545XLA across several test builds. **Working** means the listed test passed. **Partial** means only part of the feature was verified. Audio tests used N-AUDIO.

| Feature | Status | Test result or limitation |
| --- | --- | --- |
| USB boot | Working | Both N and N-AUDIO booted Arch Linux ARM from USB. |
| Internal UFS storage | Disabled | The device tree leaves UFS disabled. |
| Built-in display | Working | The eDP panel displayed the XFCE desktop using firmware PWM settings. |
| Brightness keys | Partial | Fn+F2 and Fn+F3 change the image through XRandR. Hardware backlight control remains unverified. |
| Internal keyboard | Working | The board driver registered the keyboard and accepted typing. |
| Touchpad | Working | The multitouch driver loaded and pointer movement worked. |
| Volume keys | Partial | XFCE maps Fn+F6 to mute and Fn+F7/F8 to volume down/up. A volume-down event was observed. |
| XFCE desktop | Working | The desktop opened and applications launched. |
| OpenGL | Working | Mesa Freedreno rendered on the Adreno 680. |
| Vulkan | Working | Mesa Turnip ran on the Adreno 680. |
| Firefox | Partial | A separate Zink configuration resolved the black window. Browser GPU acceleration needs independent verification. |
| Wi-Fi | Partial | The QCA639x on PCIe 0 scanned for networks. Connectivity and throughput were not verified in this test. |
| Headphones | Partial | PipeWire sent a silent 48 kHz stereo stream to WCD934x via PCM device 1. A manual stereo tone test produced no audible sound. |
| Built-in speakers | No sound | Both LINEOUT paths were active during the tone test. See [speaker diagnostics](docs/AUDIO.md#speakers). |
| Microphone | Untested | Recording has not been tested. |
| LTE / 5G modem | Partial | The X55 appeared on PCIe 3. MBIM commands timed out and no data session was established. |
| Bluetooth | Unverified | No pairing result recorded. |
| Webcam | Unverified | No capture result recorded. |
| Suspend and resume | Unverified | No sleep and wake cycle recorded. |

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
