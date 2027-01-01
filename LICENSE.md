# Licensing and provenance

The kernel modules, build scripts, kernel patches, helper programs and documentation in this project are distributed under [GPL-2.0-only](docs/GPL-2.0), unless a file states otherwise. Device tree sources under board/ and the device tree overlays use [BSD-3-Clause](docs/BSD-3-Clause), unless a file states otherwise. The FFmpeg patch changes an LGPL-2.1-or-later file and follows that licence. Retain the original notices. Third-party firmware and Linux source archives are excluded.

- The board reference comes from [potassium-os/NP545XLA-kernel](https://github.com/potassium-os/NP545XLA-kernel/tree/dde512d4ba1e9b8001987d5d6f9f89ded4d59e5d). Its board source carries a BSD-3-Clause identifier.
- The SC8180X include files track the Linux v7.0 device tree layout used during initial testing. The module build and patches target Linux 7.4. The machine driver is assembled from the upstream Qualcomm ASoC sources during the build.
- The DSP and SLIMbus work uses the [SC8180X audio patch discussion](https://lore-kernel.gnuweeb.org/b4-sent/20261207-sc8180x-audio-dts-v2-1-76fa3de4de5c%40gmail.com/T/) and the board's ACPI resource descriptions.
- The video decoder patch, overlay and overlay module derive from [robertijtsma/surface-pro-x-sq2-linux](https://github.com/robertijtsma/surface-pro-x-sq2-linux) (GPL-2.0-only). The decoder firmware is not included.
- The speaker nodes follow the upstream sdm845-wcd9340 and sdm850-samsung-w737 device trees.
- The charging limits and the order of the attachment steps follow the observed behaviour and a static analysis of Samsung's Windows driver. None of its code is included.
- The mixer profile uses control names from ALSA UCM's WCD934x configuration. The repository includes no Windows driver packages, ACPI dumps or calibration data.
