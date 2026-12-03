# The stock kernel: interfaces, quirks, blobs

discfw runs on FiiO's Linux 4.4.94 kernel from firmware V2.57 (`xImage`, SHA-256 `1a9484ef…0ed2`, in `mtd1`). This page lists the kernel interfaces discfw uses, the kernel bugs it works around, and the FiiO files it needs. Hardware: [HARDWARE.md](HARDWARE.md). Why the user space uses uClibc-ng, 32-bit `time_t` and NaN2008: [DEVELOPMENT.md](DEVELOPMENT.md#design).

## Kernel facts

- `4.4.94 SMP PREEMPT`, HZ = 100, built with Ingenic's toolchain (gcc 7.2). Module vermagic `4.4.94 SMP preempt mod_unload MIPS32_R2 32BIT`, no module versions.
- No swap (so no zram), no kexec, no initrd, no IPv6, no cpufreq, no cpuidle.
- Built in: squashfs (LZO), UBIFS, FiiO's exFAT driver, vfat, configfs USB gadget (ACM, mass storage, UAC2), USB host with `snd-usb-audio`, Bluetooth (`btbcm`, `hci_uart`), `cfg80211`.
- CPU clock: user space can change the CPCCR divider through `/dev/mem` (timekeeping runs on the separate 24 MHz OST), but it saves nothing. Measured on battery (Wi-Fi on, screen off): the same current idle and playing at every clock from 200 to 1200 MHz. discfw leaves the CPU at 1.2 GHz.
- RTC (32.768 kHz crystal): it keeps counting while the player is off and holds Unix time in UTC. FiiO's driver initializes it on the first open of `/dev/rtc0`. It resets it to 2020-03-01 unless its marker (`HSPR` = `RTCV`) and divider are set. Like stock, discfw reads it at boot (`hwclock -s`) and writes it after an NTP sync and at shutdown.
- Kernel messages go to UART3 (`ttyS3`, 115200 baud). The kernel restarts 10 seconds after a panic.

## FiiO files discfw uses

The image contains none of them. `S11modules` mounts FiiO's recovery root file system (`mtd4`, `/dev/mtdblock_bbt_ro4`, squashfs) read-only at `/fiio` and keeps it mounted until shutdown. The installers write discfw only to a player whose recovery system is FiiO's V2.57 (recovery 18), so every player has these exact files. `/usr/libexec/discfw/fiio-insmod NAME` checks a module against `/etc/fiio/sha256` and loads it with its parameters from `/etc/fiio/modules`. These are the values of FiiO's V2.57 `.sh` scripts; the recovery's own `soc_msc.sh` differs (`msc1_cd_method=cd-internal`). `S35radio` checks the radio firmware the same way before it loads `bcmdhd`. `/lib/firmware/wifi_bcm/` and `bt_bcm/` hold symlinks into `/fiio`, at the paths built into `bcmdhd` and `S35radio`. If a file is missing or its hash is wrong, discfw logs it (`logread | grep fiio`) and goes on without that part. Without `soc_msc` that means no SD card, Wi-Fi or Bluetooth.

| File in `/fiio` | License | Use in discfw | Loaded by |
|---|---|---|---|
| `module_driver/utils.ko` | GPL | helper library for the other modules (GPIO names, pin functions); also registers `/dev/log_manager`, which nothing opens | `S11modules` |
| `module_driver/soc_utils.ko` | GPL | the radio's 32.768 kHz sleep clock on PE23, switched by `bcmdhd`; cannot be unloaded | `S11modules` |
| `module_driver/soc_msc.ko` | GPL v2 | SD card and SDIO (Wi-Fi) host, see [SD card and SDIO](#sd-card-and-sdio) | `S11modules` |
| `module_driver/bcmdhd.ko` | GPL and additional rights | Wi-Fi, and the power line of the Bluetooth half. The recovery's build (Aug 29) has the same version as V2.57's (101.10.591.91.40) | `S35radio` |
| `lib/firmware/wifi_bcm/fw_bcm43438a1.bin` | Broadcom, proprietary | Wi-Fi firmware | `bcmdhd` |
| `lib/firmware/wifi_bcm/nvram_ap6212a.txt` | proprietary | board calibration for the radio | `bcmdhd` |
| `lib/firmware/bt_bcm/BCM4343A1_001.002.009.1026.1055.hcd` | Broadcom, proprietary | Bluetooth patch | `brcm_patchram_plus` |

discfw does not load the recovery's `soc_watchdog.ko`, `soc_gpio.ko`, `soc_efuse.ko` and the other modules there (V2.57's `soc_adc.ko` is not in the recovery at all): discd reads the ADC itself (see [ADC](#adc-jack-and-usb-detection)), `discreset` drives the watchdog itself (see [Reboot](#reboot-watchdog-reset)), and nothing uses `/dev/gpio` or the eFuse. `bcmdhd` needs the other three modules: it imports functions from each. The other radio files there (the factory-test Wi-Fi firmware, `BCM43438_A1.cal`, six Bluetooth patches for other chips and revisions) are not used. Settings → About lists these parts (`usr/share/discfw/blobs.tsv`). discfw uses its own `wifi_bcm/config.txt` (`PM=2`, see below): `bcmdhd` reads `config.txt` from the directory of its nvram path, `/lib/firmware/wifi_bcm/`, not from `/fiio` (the recovery's own has `PM=0`). For `disc-flash stock`, `scripts/disc-stock-image` rebuilds the stock root file system (`stock-rootfs-v257-96M.bin`) from FiiO's official V2.57 update file, `https://fiio-firmware.fiio.net/DISC/SNOWSKY_DISC_update_20260909_v257.zip` (SHA-256 `2bfad000609440bcbf492468e9e5f8f3d5e0bade797323431a15b5755688bfcf`).

The kernel and the modules are GPL, but FiiO has not published their source. FiiO's open-source page: `https://fiio.com/opensourcelicenses` (written offer, `support@fiio.net`). Images built from this tree contain none of these files; a post-build check fails the build if a `.ko` or a firmware file other than `config.txt` gets into the image.

## DAC: CS43131 driver

FiiO's own driver, not ALSA. Two nodes: `/dev/cs43131` (chip A, I2C 0x30; it also mutes and powers both chips) and `/dev/cs43131c` (chip C, 0x32). ioctl type `'M'`, 1-byte payload. Header: [`src/discd/cs43131_ioctl.h`](../src/discd/cs43131_ioctl.h).

| ioctl | Node | Does |
|---|---|---|
| `_IO(0x2d)` / `_IO(0x2e)` | A | mute / unmute both chips (12 ms sleep each) |
| `_IOW(0x2d)`, `_IOW(0x42)` | A | volume of chip A, outputs A and B |
| `_IOW(0x2f)`, `_IOW(0x44)` | C | volume of chip C, outputs A and B |
| `_IOW(0x34)` | A | sample rate code (`SP_SRATE`) of chip A |
| `_IOW(0x36)` | C | sample rate code of chip C; then sleeps 150 ms and powers up both chips |
| `_IO(0x2f)` | A | low power: mute, power down, amplifiers off |
| `_IO(0x30)` | A | power down |
| `_IOW(0x3e)`, `_IOW(0x40)` | A, C | digital filter: 0 fast low-latency, 1 slow low-latency, 2 slow phase-compensated, 3 fast phase-compensated, 4 NOS, 5 wideband |
| `_IOW(0x46)` | A | DRE on/off |
| `_IO(0x28)`, `_IO(0x2b)` | A, C | health check; resets the chip if it is not healthy (A sleeps 500 ms) |
| `_IOW(0x38)`, `_IOW(0x3c)` | A, C | mode: 0 PCM, 1 DoP, 3 force a full re-init |

Sample rate codes (`SP_SRATE`, same on both chips):

| Rate (Hz) | 32000 | 44100 | 48000 | 88200 | 96000 | 176400 | 192000 | 352800 | 384000 |
|---|---|---|---|---|---|---|---|---|---|
| Code | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |

Rules (`discd` follows them):

- Opening runs a full chip init (about 0.5 s of sleeps) and sets both chips' filter to 2.
- Closing `/dev/cs43131` is the deepest power-down: it mutes and powers down both chips, sets RST and PWR_EN low, then turns the amplifiers off (≈ 0.29 s). `_IO(0x30)` is the same but keeps RST and PWR_EN high. Closing `/dev/cs43131c` does nothing.
- So discd keeps both nodes open while the DAC is in use and closes them to power it down. A cold start (open, filter, rate) takes ≈ 1.2 s, against 1.5 s for `_IO(0x30)` then close and reopen.
- Rate change: chip A first, then chip C. Only `SP_SRATE` changes; the clock setup is the same for the 44.1 kHz and 48 kHz families.
- Never set the same rate again: chip C's rate ioctl always sleeps 150 ms.
- Volume is attenuation in 0.5 dB steps: `0x00` = 0 dB, `0xFF` = most quiet.
- Measured: mute or unmute ≈ 50 ms, chip C rate change ≈ 160 ms.

## Audio: PCM and routing

- Play to `hw:0,3` (AS-DMA channel 3 → I2S3), `S32_LE`, 2 channels, at the track's rate. `S95audio` sets the route: `amixer -c 0 cset name=LO3_MUX LI11`.
- **Stale DMA pointer** (`sound/soc/ingenic/as-v2/as-dma.c`): `.pointer` returns a position that only the period interrupt updates and only `open()` resets (there is no `.prepare`). After stop → prepare → start on the same open PCM, the first position read is the old one. If it equals the start threshold, the stream underruns 60 µs after every start, forever. Otherwise the first ~0.5 s are misplaced. **Rule: never restart a stopped PCM on the same handle; close and open it again** (≈ 1.5 ms). MPD patch `0002-alsa-reopen-instead-of-prepare-after-stop` does this after a skip or seek and in underrun recovery; shairport-sync patch `0001` after a flush or an underrun.
- **Buffer size steps:** the driver accepts only some buffer sizes. So `snd_pcm_hw_params_set_buffer_time_near()` fails at 44.1 kHz when it runs before the period is set. MPD patch `0001` sets the period first, like `aplay`.
- The ALSA mixer shows only the SoC's internal codec and the routes. DAC controls exist only as the ioctls above.
- **S/PDIF out:** `hw:0,4` (AS-DMA channel 4) with `LO2_MUX` = `LI12`. The signal leaves on PC14 through the 3.5 mm jack. The transmitter takes 16- to 24-bit samples only: `S32_LE` fails with `EINVAL`, and an ALSA `plug` picks S32 unless its slave format is set. It also accepts 352.8 and 384 kHz, which receivers do not support; stock plays 44.1–192 kHz. Stock changes no GPIO for S/PDIF: it only powers the CS43131 down (amps off) and plays to the other PCM.

## USB gadget: UAC2

- FiiO's `configfs_composite_bind` removes every other function from a configuration that has `uac2`. So the USB DAC gadget is `uac2` alone, with no serial port. Removing `uac2` from such a config leaves it empty, and binding it again fails ("needs at least one function").
- `c_srate` takes one value. The rates the host sees are fixed in the kernel: 32, 44.1, 48, 88.2, 96, 176.4, 192, 352.8 and 384 kHz. Attributes can be written only before the function is linked into a config.
- Capture only (host → player), isochronous adaptive endpoint without feedback, no feature unit (no host volume). ALSA card `FIIO_UAC2_Gadget`, `S32_LE`, 2 channels. The capture PCM allows only the current `c_srate`.
- The kernel ignores the host's sample-rate request. It guesses the rate from the size of the first packet, so it can report a 44.1 kHz stream as 48 kHz. It writes the guess to `c_srate` and sends a uevent on the misc device `usb_dac` (`UAC_STATE=START`, `UAC_SRATE`, `UAC_FORMAT=PCM|DSD`). Nothing is sent when the host stops a stream (alt setting 0). So `discuac` measures the rate from the data.
- Unbinding while a stream runs queues work inside memory that `rmdir` frees. So discfw never tears the gadget down; leaving USB DAC mode is a reboot.

## Charger: SGM41513

`/dev/sgm41513` ioctls of FiiO's driver (type `'I'`):

| ioctl | Does |
|---|---|
| `_IO('I',0x28)` | charge off: `REG00=0x37`, `REG01=0x06` |
| `_IO('I',0x29)` | full charge profile: `REG00..07 = 37 16 AD FA 78 8F E6 4C`, PB27 = 0 |
| `_IO('I',0x2a)` | `REG02=0x21` (600 mA) |
| `_IO('I',0x2c)` | USB host power (OTG boost), PB27 = 1 |

Both `0x28` and `0x29` write `REG00=0x37`: a 2.4 A input limit on any power source. So discd does not use them for charging; it uses `0x29` only to turn the boost off after a USB device leaves (nothing is plugged in then, and the next plug-in sets the limit again: `REG00=0x24` on a PC port). It reads and writes the registers directly over `/dev/i2c-2` (address 0x1a, `I2C_SLAVE_FORCE`; FiiO's driver stays bound). Datasheet: [SGM41513 (SG Micro)](https://www.sg-micro.com/rect/assets/58a4fe4d-da1d-49a3-b312-5664211d9016/SGM41513_SGM41513A_SGM41513D.pdf).

| Register | Meaning |
|---|---|
| `REG00` | input current limit, 100 mA + 100 mA × n. The charger sets it on plug-in (`0x24` = 500 mA on a PC port). |
| `REG01` | bit 5 `OTG_CONFIG`: 1 = 5 V boost (USB host power). Bit 4 `CHG_CONFIG`: 1 = charge. `0x16` = on, `0x06` = off. |
| `REG02` | charge current, from a table: `0x2D` = 1320 mA (stock), `0x21` = 600 mA. |
| `REG04` | charge end voltage. `0x78` = special code 4.350 V (stock). Otherwise 3.856 V + 32 mV × n in bits 7:3. |
| `REG05` | `0x8F`: I2C watchdog off (so written bits stay), termination on, safety timer 16 h. |
| `REG07` | bit 5 `BATFET_DIS` = ship mode (not used). |
| `REG08` | status, read-only. Bits 7:5 power source (000 none, 001 USB port, 010 adapter, 111 OTG); bits 4:3 charge stage (00 not charging, 01 pre-charge, 10 fast, 11 done); bit 2 power good. |
| `REG09`, `REG0E` | cleared on read: do not poll them. |

discd's charge control, every 5 s (`src/discd/power.c`):

- It reads the gauge and `REG08`. It changes only `REG01` bit 4 and the current bits of `REG02`.
- Charging stops at `battery.limit` %. While the player stays plugged in, it starts again when the charge falls by `battery.resume_drop` %. On plug-in, it charges if the battery is below the limit.
- `battery.current` selects 1.3 A or 0.6 A. `battery.temp_max` stops charging above that battery temperature (3 °C hysteresis).
- On battery, discd always turns charging back on. So a dead discd never blocks charging. When the player is off, the stock driver's settings apply.
- At every boot the charger driver's probe resets the charger and turns charging on, about 2 s after the kernel starts. discd takes over when inittab starts it after `rcS` (about 1.3 s of scripts), 4.3 s after the kernel starts. So each boot on USB power charges for about 2 s past the limit, about 0.4 mAh at 600 mA.
- While the boost is on (`REG01` bit 5), discd changes nothing and reports the battery as not powered.

## Fuel gauge: CW2217

`/sys/class/power_supply/cw221X-bat/`: `capacity` (%), `voltage_now` (µV), `current_now` (always 0, on battery too), `temp` (0.1 °C), `cycle_count`, `health`. There is no `status` or `online` file and no charger power supply, so discd reads the charging state from the charger's `REG08`.

The driver polls the gauge every second (`cw_bat_work`, 100 jiffies): voltage, capacity, temperature, current, cycle count and register 0xA6. Each poll is a burst of about 22 I2C-2 interrupts lasting about 0.1 s. No setting changes the interval. FiiO's charger driver has no periodic work.

The battery current is in register 0x0E: signed 16-bit, big-endian, negative while discharging. discd reads it over I2C (`ma`). From a shell: `i2ctransfer -f -y 2 w1@0x64 0x0e r2`. One count = 0.783 mA, which fits a 2 mΩ sense resistor. This was calibrated against the charger's regulated charge current: 600 mA read 765 counts and 1320 mA read 1687, with the input limit raised so the input didn't cap the charge (REG0A showed no DPM). With charging held on USB it reads 2 counts. A 10 mΩ assumption (0.16 mA per count) reads 4.9× low.

## USB-C: AW35615

The kernel has a full Type-C and PD stack with sysfs files in `/sys/bus/i2c/devices/2-0022/control/`. `typec_state` is safe to read (`4 AttachedSink` on a PC port). **Trap:** just *reading* `control/reinitialize` re-initializes the chip. Never read every file in that directory (for example with `grep -r`).

## USB host

- Role: `/sys/class/usb_role/13500000.otg_new-role-switch/role` (`none`, `host`, `device`). The ACM gadget can stay bound; a device enumerates about 0.1 s after `host` is written.
- The AW35615 is dual-role with Try.SNK (`port_type drp`, `sink_pref 1`). A USB-C sink goes `2 Unattached` → `9 TrySink` → `6 AttachedSource` in about 0.5 s, and the kernel turns the charger's boost on by itself (`REG00=0x0B`, `REG01=0x26`, `REG08` power source 111, PB27 = 1). The role stays `device`.
- **Bug:** the kernel never turns the boost off. After the device is unplugged (`2 Unattached`), 5 V stays on the port. `_IO('I',0x29)` turns it off (`REG01=0x16`, PB27 = 0); a PC plugged in afterwards is detected as usual.
- `snd-usb-audio` is built in (UAC1 and UAC2). The card id can be renamed: `printf DiscUSB > /sys/class/sound/cardN/id` (no newline; `/proc/asound/DiscUSB` follows). Unplugging during playback ends the stream with `ENODEV`; the card and its index go away once the last client closes it.
- Measured with a FiiO KA5 (2972:0055; UAC2 asynchronous, 44.1–768 kHz, S16_LE, S24_3LE, S32_LE; mixer `PCM` −63.5–0 dB with a switch): every rate plays clean. At 768 kHz about 3 % CPU and 8,000 `otg` interrupts per second. Battery current about 250 mA idle with the DAC powered, 340 mA playing, 100 mA after the boost goes off.

## SD card and SDIO

- `soc_msc` runs two controllers: `mmc1` is the microSD slot (MSC2), `mmc0` the SDIO link to the Wi-Fi chip (MSC1). MSC0 is off.
- FiiO's parameters give the card slot `broken-cd` and no card-detect pin, so the MMC core checks the slot every second: one `mmc1` interrupt per second while idle. Card hot-plug relies on this.
- `bcmdhd` powers the radio, turns on its 32.768 kHz clock (`soc_utils`) and then starts the SDIO card scan itself (`jzmmc_manual_detect`). With Wi-Fi off, its threads (`dhd_dpc_sdio`, `dhd_rxf_sdio`, `dhd_watchdog_th`, `ext_eventd`) stay asleep.

## Screen, touch, backlight

| Interface | Does |
|---|---|
| `/dev/lcd_st77916` `_IO(0xEF,1)` / `_IO(0xEF,2)` | panel sleep in / sleep out |
| `/dev/cst816t` `_IO(0xEF,3)` / `_IO(0xEF,4)` | touch deep sleep / wake (reset pulse) |
| `/sys/class/backlight/backlight/brightness` | 0–40 |
| `/sys/class/backlight/backlight/bl_power` | backlight power |

**Trap:** `FBIOBLANK` with `FB_BLANK_POWERDOWN` powers the panel off, and unblank does not power it on again. The screen stays dark until reboot. So discsys turns the screen off with the sleep ioctls and the backlight.

## Buttons

`x2000_key` on `/dev/input/event0`. The kernel times the presses itself. Short and double presses arrive only after the gesture ends, as an instant press/release pair. A hold is live: press when the hold is detected, repeat about every 40 ms, release at the real release. Codes:

| Button | Press | Double | Hold |
|---|---|---|---|
| Play | 250 | 269 | 268 |
| Volume + | 251 | 266 | 263 |
| Volume − | 252 | 267 | 262 |
| Power | 265 (screen on), 259 (screen off) | — | 264 |

## ADC: jack and USB detection

The SoC ADC (SADC, 6 channels, 10 bit, 1.8 V reference) at `0x10070000`, IRQ 19. FiiO's `soc_adc.ko` exposes it as `/dev/jz_adc_aux_0..5`; discfw does not load it. discd drives the registers itself through `/dev/mem`.

| Offset | Use |
|---|---|
| `0x00` | bit 15: power off (reads back when done); bit *n*: start a conversion on channel *n*, cleared by the hardware when done |
| `0x04` | bit 0: out of reset (1 after boot) |
| `0x08` | interrupt mask, bits 0–5 (1 = masked) |
| `0x0c` | done flags, bits 0–5, set even while masked; write 1 to clear |
| `0x10` / `0x14` / `0x18` | data: channels 0/2/4 in bits 0–9, 1/3/5 in bits 16–25; mV = raw × 1800 / 1024 |
| `0x20` | clock dividers: FiiO writes `0x00630177` (reset value `0x00041000`) |
| `0x24` | bits 0–15: settle time: FiiO writes 1 (reset value 0) |

- Clock gate: CPM `CLKGR0` (`0x10000020`) bit 13, 1 = stopped. Without `soc_adc` the kernel stops it at boot, so discd clears the bit once at start. This read-modify-write is not locked against the kernel's clock code.
- discd at start: power off, mask all interrupts, clear the flags, FiiO's clock and settle values, power on (wait for bit 15 to clear, then 2 ms). Each poll: clear flag 2, set start bit 2, wait for flag 2 (up to 5 ms), read channel 2.
- **4.4 mm plug = channel 2.** About 1242 mV with no plug, about 1655–1662 mV with a plug in. Stock's bands: ≥ 1501 or 801–949 means a plug, 1151–1349 means none, other values keep the last state (a slow insertion passed through 1037 mV). Stock accepts a change after 4 polls of 330 ms and pauses on an unplug while playing; discd polls every 250 ms and accepts after 2. `discctl status` shows `jack44mv`.
- Channel 1 (thresholds 501/100) is read by stock only while the USB-C controller (`/dev/aw35615`) reports a sink role. Idle readings of channels 0–5: 0, 1620, 1242, 567, 444, 550. A 4.4 mm plug changes only channel 2.
- **The 3.5 mm plug is GPIO PB20** (high while a plug is in): a 3.5 mm plug changes none of the ADC channels. discd reads PB20 from the GPIO registers through `/dev/mem`. The CS43131's own headphone detect is off in PCM mode (`HP_DETECT=0x04`).

## Reboot: watchdog reset

The kernel's own restart path (`reboot(2)`) leaves the board dark and hung. So `/sbin/reboot` is a wrapper: init runs the normal shutdown, then `/usr/sbin/discreset` resets the board with the watchdog. The player is back on USB after about 7 s. Power-off works as it is.

`discreset` writes the registers through `/dev/mem`, in the same order as FiiO's `soc_watchdog.ko` (`_IO('W',0x10)` on `/dev/jz_watchdog`):

1. CPM `CLKGR0` (`0x10000020`): clear bit 18 (`gate_tcu`; the kernel leaves the timer unit's clock stopped).
2. TCU `TSCR` (`0x1000203C`) = `0x10000`: start the watchdog's clock.
3. Watchdog `TCER` (`0x10002004`) = 0, `TCSR` (`0x1000200C`) = 2 (RTC clock input, no prescaler), `TDR` (`0x10002000`) = 0, `TCNT` (`0x10002008`) = 0, then `TCER` = 1. A compare value of 0 resets the board at once.

## Other workarounds

- **Wi-Fi and Bluetooth share one radio.** With Wi-Fi power save off (stock `PM=0`), Bluetooth audio dropped for about 1 s every 4 s. discfw sets `PM=2` in `config.txt` and runs `iw dev wlan0 set power_save on` after link-up and after each DHCP lease.
- **`bcmdhd` needs a 1 MB physically contiguous buffer** when it loads. After hours of uptime this can fail (`-ENOMEM`), and a failed load leaks a platform device. So `S35radio` loads it at boot and never unloads it. The chip stays powered off until Wi-Fi or Bluetooth is turned on. Fallback: drop caches, compact memory, retry.
- **BlueZ and dual-mode headsets:** the default mixed scan saw only the LE side and paired over LE (no A2DP). So pairing scans `bredr` only and turns `pairable on` first (otherwise the pairing is not stored).
- **Rare NAND read error:** on the first cold boot after a flash, a root file system page was read wrong once (16 bytes shifted by one byte). Squashfs has no data checksums. The bad page stayed in the page cache, and a program crashed on every start. The flash itself was correct. `guard` (started by init) drops the page cache if a crash or squashfs error is logged, or if programs keep restarting. `scripts/disc-verify` reads `mtd2` back over USB and compares every block with the image.
- **No IPv6:** nothing answers AAAA queries for the player's name. `mdnsd` is patched to answer with an NSEC record (RFC 6762 §6.1); macOS, iOS and Windows respect it. Avahi on Linux still waits 5 s for AAAA: use `ssh -4` or `AddressFamily inet`.
- **Reverse DNS:** many routers never answer PTR queries for private addresses, so dropbear's reverse lookup took about 45 s per login. dropbear is built with `BR2_PACKAGE_DROPBEAR_DISABLE_REVERSEDNS`.
- **exFAT `stat` is slow on a cold cache:** about 35 ms per entry on a 1 TB card. A folder with 784 entries took 27 s, against 4 ms for `readdir` alone. **Rule: list folders with `readdir` and `d_type`, never `stat` each entry.** Some entries (`*.BMK`, names cut to 20 characters) come back from `readdir` but fail lookup with `ENOENT`; skip them.
