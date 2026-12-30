# NT545 audio bring-up

The remote processor loads the Samsung ADSP image, QRTR over SMD connects to IPCRTR, and the Qualcomm protection domain mapper exposes the audio services. Service IDs 3, 4, 7 and 8 responded. The SLIMbus controller at 0x171c0000 reported its master and both WCD934x addresses responded after reset on GPIO 143. The codec reported major 0x108 and minor 0x1.

The final DTB must list the two MultiMedia links before the SLIM links. The overlay source uses reverse order because libfdt inserts nodes at the front. Earlier builds failed with missing DAPM widgets. An in-place reprobe after that failure caused a kernel oops. Reboot with a corrected tree instead.

## Playback check

On Arch Linux ARM install alsa-utils, alsa-ucm-conf, pipewire-audio, pipewire-alsa, pipewire-pulse and wireplumber. Check that `aplay -l` shows NT545 and MultiMedia2 before installing the profile. The following commands assume a fresh installation and the same card long name as the tested machine.

```sh
u=/usr/share/alsa/ucm2
sudo install -Dm644 audio/ucm/NT545.conf "$u/Qualcomm/NT545/NT545.conf"
sudo install -Dm644 audio/ucm/HiFi.conf "$u/Qualcomm/NT545/HiFi.conf"
sudo mkdir -p "$u/conf.d/sdm845"
sudo ln -s ../../Qualcomm/NT545/NT545.conf \
  "$u/conf.d/sdm845/SAMSUNGELECTRONICSCO.LTD.-GalaxyBookGo5G-2.1-NT545XLA_KU28S.conf"
alsaucm -c hw:NT545 list _verbs
systemctl --user restart wireplumber
wpctl status
aplay -D default -f S16_LE -r 48000 -c 2 -d 3 /dev/zero
```

During playback, check the PipeWire sink and /proc/asound/NT545/pcm1p/sub0/status. A moving hw_ptr confirms PCM transfer. It cannot confirm sound at the jack. Device 0 alone failed to open during testing. Device 1 ran with both MultiMedia mixer switches enabled and RX2/RX3 selected.

With the clock patch, a listener confirmed headphone playback at 48 kHz, 16-bit stereo on PCM device 1. Jack detection tracked insertion and removal. The UCM profile exposes only headphones.

## Speakers

The Windows driver assigns AMP_MODE_CON to GPIO resource index 1, corresponding to GPIO 165 in the board ACPI table. A short test showed both LINEOUT paths active but produced no audible tone. The public profile leaves the amplifier alone. The amplifier model, signal routing and safe gain limits need independent confirmation. Do not transplant an amplifier configuration from a different laptop.

Both SLIM RX2/RX3 and RX0/RX1 produced no audible tone through the internal speakers. On RX0/RX1, PCM playback was running and both LINEOUT paths were active. The mixer state matched the pre-test snapshot after restoration, and GPIO 165 returned low.

## Clock diagnostic

Before the clock patch, a headphone tone test produced no sound with HPHL and HPHR powered. Jack detection reported disconnected. During a separate silent LINEOUT test the external clock was enabled at 19.2 MHz but ANA_BIAS read 0x00 and CLK_SYS_MCLK_PRG read 0x10. The driver divides the incoming clock by two. The kernel also warned about an unmatched clock disable during headset detection.

The experimental WCD934x patch tracks clock references held by headset detection per mic bias. A redundant release could otherwise decrement the shared clock count below zero. Verify the analog bias and MCLK enable bits during playback after a fresh boot and again after a jack insertion and removal. Audible playback still requires a listening test.

After rebooting with the patched module, the running build ID matched the new binary. ANA_BIAS read 0x80 and CLK_SYS_MCLK_PRG read 0x91 both before and during silent playback. Both LINEOUT paths were active. No unmatched clock disable warning appeared in this check. Check idle clock release separately because the enable bits were already set before playback.

The post-patch speaker tone was still inaudible. With silent playback, MultiMedia2 and SLIM Playback both reported S16_LE stereo at 48 kHz. DAPM showed SLIM RX2 and RX3, the two interpolators, DACs and LINEOUT paths active. This verifies the configured route only. After playback the DAPM MCLK widget turned off, but one external clock reference remained. The amplifier GPIO returned low and the mixer snapshot matched the initial state.
