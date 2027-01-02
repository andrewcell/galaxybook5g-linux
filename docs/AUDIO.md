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
sudo install -Dm644 audio/51-nt545-speaker.conf \
  /etc/wireplumber/wireplumber.conf.d/51-nt545-speaker.conf
alsaucm -c hw:NT545 list _verbs
systemctl --user restart wireplumber
wpctl status
aplay -D default -f S16_LE -r 48000 -c 2 -d 3 /dev/zero
```

During playback, check the PipeWire sink and /proc/asound/NT545/pcm1p/sub0/status. A moving hw_ptr confirms PCM transfer. It cannot confirm sound at the jack. Device 0 alone failed to open during testing. Device 1 ran with both MultiMedia mixer switches enabled and RX2/RX3 selected.

With the clock patch, a listener confirmed headphone playback at 48 kHz, 16-bit stereo on PCM device 1. Jack detection tracked insertion and removal. Without the speaker amplifiers in the device tree, as in `Nt545NA.dtb`, the UCM profile exposes only headphones.

The WirePlumber file makes both outputs use 16-bit samples. PipeWire otherwise opens the device as S24_LE, and the DSP plays that about 48 dB too quietly: a -20 dBFS tone measured -94 dB inside the codec, against -50 dB with S16_LE at the same settings. Turn the headphone volume down before you install it. The cause in the QDSP6 drivers has not been found.

## Speakers

Both internal speakers work on the test machine with the [speaker patches](../speaker) and the `Nt545N-snd.dtb` device tree. See [Extra drivers](DRIVERS.md#speakers) for the installation. This is what was missing:

- The speakers are not on the line outputs. The codec drives them through its digital speaker channels, RX7 (left) and RX8 (right), and a SoundWire bus with two WSA881x amplifiers at addresses 3 and 4. Codec GPIO 1 and 2 are their power-down pins.
- GPIO 163 switches the power of the amplifiers' output stages. It appears only in the power table of the ACPI audio device. Without it the amplifiers answer normally on the bus but put out no voltage. The Windows driver also raises GPIO 165 (AMP_MODE_CON) for the speakers, so both are set while the speakers are in use.
- The SoundWire controller must be fully restarted after the amplifiers were powered down, also before their first use after boot. Otherwise they keep reset settings and stay silent.

The voltage feedback of the amplifiers confirmed both channels: with test tones of -50, -40 and -30 dBFS the output followed in 10 dB steps, each side with only its own tone.

Linux has no protection for these speakers. The Windows driver package has temperature and excursion settings for them. The profile keeps the codec's speaker volume at 74 (-10 dB). At that level the amplifier chips stayed at 44 to 46 °C during about 25 seconds of music. Longer playback, the speaker coils and higher levels are untested. Do not copy the amplifier setup to a different laptop.

Earlier tests used the line outputs. The clock diagnostic below still describes them.

## Monitor sound

Both DisplayPort controllers can take sound from the DSP. It has one DisplayPort output (AFE port 0x6020), and a parameter chooses the controller. The sound card has a stream of its own for each USB-C port, device 2 for port A and device 3 for port B, so the speakers keep working next to them. Playing on two monitors at once is not tested. Four things had to be solved:

- The DSP refuses to start the output ("AFE enable for port 0x6020 failed") until the display sends audio packets. ALSA starts the DSP side first, so the card starts the display's sound before that.
- PipeWire opens every output to see what it can do. If one fails, it drops the whole profile, speakers included. Without a monitor the driver therefore accepts the stream but leaves the DSP alone.
- For the same reason the routes to the monitors belong to the verb of the UCM profile, not to its devices. PipeWire opens the streams before it enables a device.
- When a monitor is unplugged during playback, the stream stands still without an error. When it comes back, the card reports an underrun, and the program starts the stream again. The log then shows "AFE close failed" once, because the DSP has already stopped.

`amixer -c0 contents | grep -A2 'DP. Jack'` shows whether a monitor with sound is connected.

## DSP crashes

In two of about 48 boots the audio DSP stopped 40 seconds after its start ("charger_process ... USER-PD DOG detects stalled initialization"). Its firmware also runs a battery manager, and when that does not finish its start-up in time the whole DSP goes down. A reboot brings sound back.

Linux restarts a crashed DSP, which caused two more problems:

- The SLIMbus driver wrote to a buffer it had already freed and every clock user hung, which froze most of the laptop. [qcom-ngd-ctrl.c.patch](../patches/qcom-ngd-ctrl.c.patch) returns an error instead. With it the laptop keeps running, but the sound card does not come back.
- The first start after a boot nearly always works. Every later start that was watched for 40 seconds crashed again, six out of six, and the DSP then restarts and crashes without end. [nt545-adsp](../audio/nt545-adsp) switches it off after the first crash and shows a desktop notification that asks for a reboot. This was tested with one forced crash, but the notification has not been seen on a real desktop yet.

```sh
sudo install -Dm755 audio/nt545-adsp /usr/local/sbin/nt545-adsp
sudo install -Dm644 audio/nt545-adsp.service /etc/systemd/system/nt545-adsp.service
sudo systemctl daemon-reload
sudo systemctl enable --now nt545-adsp.service
```

Do not restart the DSP by hand, reboot instead. Why the later starts hang is unknown. Detaching the charging, battery and microSD drivers, opening the DSP's `PMIC_RTR_ADSP_APPS` channel from Linux and restarting it 18 seconds after boot made no difference.

## Clock diagnostic

Before the clock patch, a headphone tone test produced no sound with HPHL and HPHR powered. Jack detection reported disconnected. During a separate silent LINEOUT test the external clock was enabled at 19.2 MHz but ANA_BIAS read 0x00 and CLK_SYS_MCLK_PRG read 0x10. The driver divides the incoming clock by two. The kernel also warned about an unmatched clock disable during headset detection.

The experimental WCD934x patch tracks clock references held by headset detection per mic bias. A redundant release could otherwise decrement the shared clock count below zero. Verify the analog bias and MCLK enable bits during playback after a fresh boot and again after a jack insertion and removal. Audible playback still requires a listening test.

After rebooting with the patched module, the running build ID matched the new binary. ANA_BIAS read 0x80 and CLK_SYS_MCLK_PRG read 0x91 both before and during silent playback. Both LINEOUT paths were active. No unmatched clock disable warning appeared in this check. Check idle clock release separately because the enable bits were already set before playback.

The post-patch speaker tone was still inaudible. With silent playback, MultiMedia2 and SLIM Playback both reported S16_LE stereo at 48 kHz. DAPM showed SLIM RX2 and RX3, the two interpolators, DACs and LINEOUT paths active. This verifies the configured route only. After playback the DAPM MCLK widget turned off, but one external clock reference remained. The amplifier GPIO returned low and the mixer snapshot matched the initial state.
