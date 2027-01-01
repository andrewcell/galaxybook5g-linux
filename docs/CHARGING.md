# Battery charging

`nt545chg` charges the battery of the NT545XLA through its TI BQ25710. It is a board driver for this laptop only. It writes to the charger and switches the USB-C input, so a mistake can damage the battery or the laptop. Use it at your own risk, stay with the laptop during the first charges and unplug the adapter if anything looks wrong.

## Why charging stops without it

With the adapter attached at boot, the firmware starts charging. The charger's watchdog clears the charge current when nothing writes to it for 175 seconds, and Linux had no driver that does. With the adapter attached later, the USB-C controller only asks for 5 V. The host has to choose a better offer, close the input switch and set up the charger.

## What the driver does

- **Attachment.** It waits for three equal readings of the port without a short or moisture flag. It limits the input to 450 mA, requests the best fixed offer up to 15 V, closes the switch, and checks the adapter status and the measured voltage before it raises the input limit. A failed step opens the switch again. There are two attempts per attachment.
- **Charging.** It rewrites the charger settings every 30 seconds and never goes above the starting values. It lowers them for an aged or cool battery, pauses above 40.9 °C and below 5.1 °C, stops when the pack reports full and charges again from 96%.
- **Stop.** It stops on adapter removal, a changed contract, wrong input voltage, charger faults, battery alarms, register changes by others, repeated transfer errors and after 18 hours.
- **Hang.** The hardware watchdog stays on. If the kernel stops running, charging ends by itself.

The limits follow the behaviour of Samsung's Windows driver, with stricter temperature handling.

## Test status

| Item | Status |
| --- | --- |
| Port A, 12 V / 3 A USB-PD adapter, 512 mA | Worked, also after reconnecting and past the 175 seconds |
| End of charge at 100% | Stopped by itself |
| Boot with the adapter attached and a full battery | Worked |
| Reboot with the adapter on port B and the battery at 22% | Worked, the driver took over the charge of the firmware |
| Start from power-off with the adapter attached and a partly charged battery | Not tested |
| Charging again at 96% | Not tested |
| More than 512 mA | Not tested |
| Other adapters, 5 V and 9 V contracts | Not tested |
| A USB device on one port while the other charges | Worked in both combinations, needs [nt545usbc](DRIVERS.md#usb-c-ports) |
| Port B, same adapter, 512 mA | Worked in both plug directions, 5.5 minutes without a break and after reconnecting. Off by default, set `port_b=1` |
| Two adapters at once | Offline tests only. The port that charges first keeps charging and the other adapter stays unused |
| Suspend while charging | Not tested, do not suspend |

At 512 mA a full charge takes about ten hours, and the battery can still drain under heavy load. The policy and attachment code also pass offline tests against a simulated board with injected faults:

```sh
cd charging
gcc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined test_policy.c -o /tmp/tp && /tmp/tp
gcc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined test_attach.c -o /tmp/ta && /tmp/ta
```

## Install

The [battery service](INSTALL.md#battery-monitor-and-power-button) must work first. Build with `extras.sh`, copy `updates/nt545/charging` to the laptop as described in [Extra drivers](DRIVERS.md#build) and run `sudo depmod -a 7.4.0-nt545n`. Then, in a copy of this repository on the laptop:

```sh
sudo install -Dm644 charging/nt545chg.conf /etc/modprobe.d/nt545chg.conf
sudo install -Dm755 charging/nt545-charge /usr/local/sbin/nt545-charge
sudo install -Dm644 charging/nt545-charge.service /etc/systemd/system/nt545-charge.service
sudo systemctl daemon-reload
sudo systemctl start nt545-charge.service
sudo nt545-charge status
```

This starts the observe mode. It reads the charger and the ports and does not write to the charger or close a switch. Attach the adapter to port A and check the log with `journalctl -k -g nt545chg`. It should name an offer that your adapter really has.

To allow charging, set `enable=1` in /etc/modprobe.d/nt545chg.conf and keep `max_ma=512`. Add `port_b=1` to charge on both ports. Restart the service with the adapter unplugged, then plug it in and watch the status and the battery temperature past the first three minutes. Unplug it once while charging and check that charging resumes. Only then enable the service for every boot:

```sh
sudo systemctl enable nt545-charge.service
```

To turn it off, unplug the adapter and run `sudo systemctl disable --now nt545-charge.service`.
