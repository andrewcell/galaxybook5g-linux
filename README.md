# Galaxy Book Go 5G on Linux

Experimental Linux 7.4 port for the **Samsung NT545XLA** with Snapdragon 8cx Gen 2 (SC8180X) and Adreno 680. Tested with Arch Linux ARM, systemd-boot and XFCE on a USB drive.

This repository builds a kernel, device trees and modules. Bring your own ARM64 root filesystem, bootloader and device firmware. Keep a working boot entry and an external keyboard available.

## Hardware status

| Component | Result on the test machine |
| --- | --- |
| Boot | N and N-AUDIO booted from USB. Internal UFS is disabled. |
| Display | eDP works with firmware PWM. XRandR brightness changes the image, not panel power. |
| GPU | Mesa Freedreno OpenGL and Turnip Vulkan worked. Firefox needed a separate Zink configuration. |
| Internal input | Keyboard and multitouch touchpad worked with the modules in this tree. |
| Wi-Fi | QCA639x detected on PCIe 0. Scanning worked during bring-up. |
| Headphone path | WCD934x registered. PipeWire and PCM device 1 ran a silent 48 kHz stereo stream. Audible output is unverified. |
| Speakers | **No audible output.** The amplifier control and routing still need verification. |
| Microphone | Untested. |
| Cellular | X55 detected on PCIe 3. MBIM commands timed out. No data session was established. |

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
