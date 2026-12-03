Open firmware for the FiiO Snowsky Disc

> [!WARNING]
> **Experimental.** discfw is in early development. You can always go back to FiiO's stock firmware over USB (see [Back to stock](#back-to-stock)). This project is not made, supported, endorsed or even tolerated by FiiO.

discfw replaces the software of the [FiiO Snowsky Disc](https://www.fiio.com/) music player. It is an open system, built from source with [Buildroot](https://buildroot.org/). It changes only one part of the flash memory: the root file system. FiiO's boot loader, Linux 4.4 kernel and recovery system stay as they are.

What you get today:

- Music playback with [MPD](https://www.musicpd.org/): gapless, PCM up to 384 kHz, without annoying delay before a track starts.
- CUE sheets, even broken ones and old Windows encodings.
- Lyrics from the card: synced LRC and plain text from tags, `.lrc`/`.txt`/`.rtf`/`.htm` files and album lyrics documents, in old Windows, DOS, KOI8, Mac and East Asian encodings. Tap the cover, swipe to the lyrics.
- A new touch UI with optimized performace: folders, queue, playlists, library, now playing, lock screen, settings.
- Bluetooth headphones: SBC up to XQ+, AAC, aptX, aptX HD, LDAC, Opus; a codec per headset; headphone battery level and buttons.
- USB storage mode, USB DAC mode, Bluetooth receiver mode (a phone plays through the player), AirPlay 2 receiver mode (a Mac or iPhone plays through the player over Wi-Fi), S/PDIF output on the 3.5 mm jack.
- External USB DAC on the USB-C port: sound moves to it when it is plugged in, with the DAC's own volume control and its own EQ preset.
- Wi-Fi with SSH, SFTP and MPD over the network. Any [MPD client](https://musicpd.org/clients) can control the player, also over a phone's Wi-Fi hotspot.
- mDNS: find the player on the network by name.
- Equalizer: AutoEQ presets from the card, a 10-band graphic EQ, a parametric editor. One preset per output, per headphone jack (3.5 mm, 4.4 mm) and per Bluetooth headset.
- Battery indicator, charge limit (can be skipped once), low-battery power-off, sleep timer, configurable buttons.
- Longer battery life.

| | | |
|:---:|:---:|:---:|
| <img src="docs/img/home.png" width="240" alt="Home"> | <img src="docs/img/now-playing.png" width="240" alt="Now playing"> | <img src="docs/img/now-playing-vinyl.png" width="240" alt="Now playing, vinyl cover"> |
| Home | Now playing | Now playing, vinyl cover |
| <img src="docs/img/lock.png" width="240" alt="Lock screen"> | <img src="docs/img/shade.png" width="240" alt="Quick controls"> | <img src="docs/img/now-playing-accent.png" width="240" alt="Now playing, amber accent"> |
| Lock screen | Quick controls (swipe down) | Accent color |
| <img src="docs/img/folders.png" width="240" alt="Folders"> | <img src="docs/img/album.png" width="240" alt="Album folder"> | <img src="docs/img/library.png" width="240" alt="Library albums"> |
| Folders | Album folder | Library: albums |
| <img src="docs/img/playlists.png" width="240" alt="Playlists"> | <img src="docs/img/queue.png" width="240" alt="Queue"> | <img src="docs/img/settings.png" width="240" alt="Settings"> |
| Playlists | Queue | Settings |
| <img src="docs/img/settings-display.png" width="240" alt="Display settings"> | <img src="docs/img/equalizer-outputs.png" width="240" alt="Equalizer outputs"> | <img src="docs/img/equalizer.png" width="240" alt="Equalizer editor"> |
| Display settings | Equalizer per output | Equalizer editor |

## Goals

1. **Speed.** Tracks start and skip fast. The stock player waits in 1-second steps on a track change and powers the DAC down on pause. discfw keeps the DAC ready: a skip takes 30–50 ms at the same sample rate, about 300 ms when the rate changes.
2. **Functionality.** Everything the player needs every day, without the stock software. The whole user space is open, so the player can do more: Bluetooth codecs that stock lacks (aptX, aptX HD, Opus), other MPD plugins, audio streaming over the network (RTP), your own scripts and services.
3. **UX.** A UI made for the round screen, fast lists, clear settings.
4. **Easy to change.** All source is here. Root shell over USB and SSH, plain shell scripts, a PC build with fake hardware, test scripts that run on the player.
5. **Later: the newest mainline Linux kernel.** A Linux 7.4 port (almost) works but is parked: [docs/MAINLINE.md](docs/MAINLINE.md).

## Status

Details: [docs/USAGE.md](docs/USAGE.md).

| Feature | Stock V2.57 | discfw |
|---|---|---|
| Formats | MP3, FLAC, WAV, AIFF, ALAC, AAC, Ogg Vorbis, APE, WavPack, WMA | the same, plus Opus, MP2, MKA |
| DSD (DSF, DFF), SACD ISO, DTS | yes | no |
| CUE sheets | file or embedded | file or embedded, also broken sheets and old Windows encodings |
| Track start, skip | in 1 s steps | 30–50 ms at the same rate |
| Gapless | setting | always |
| ReplayGain | track, album | track, album, auto |
| Play order, resume, play through folders | yes | yes |
| Lyrics | LRC (file or tag), online lyrics | LRC, synced tags, plain text, RTF/HTML, album documents, many encodings; card only |
| Covers | from the card, online | from the card |
| Gain (H/L) | yes | no |
| Filter, balance, DRE, volume limit | yes | yes |
| Equalizer | 10 presets, 10 user presets with 10 bands | AutoEQ files, own presets with 20 parametric filters and 10 bands, a preset per output and per headset |
| S/PDIF out (3.5 mm) | yes | yes |
| External USB DAC | "USB AUDIO" mode | switches when plugged in, with the DAC's own volume and buttons |
| Library | songs, artists, albums, genres, favorites | songs, artists, albums, genres, composers, years, recently added, hi-res |
| Search | no | yes |
| Favorites | yes | no (playlists instead) |
| Playlists | yes, M3U import and export | yes (MPD), no M3U files |
| Delete files on the card | yes | no (the card is read-only) |
| Languages | 10 | English |
| Now playing | cover, vinyl, minimal | no cover, static, rotating, vinyl; 9 accent colors |
| Lock screen | 5 themes, own image | time, date, song, cover, battery |
| Font size, rotation, brightness | yes | yes |
| Buttons | volume keys: volume or track, per press type | every button, press type and screen state |
| Charge limit | 80 % | 50–100 %, skip once; charge current, temperature limit |
| Power profiles | no | saver, balanced, performance, custom: timeouts, idle power-off, Wi-Fi, Bluetooth and DAC off when unused |
| Sleep timer, idle power-off, low-battery power-off | yes | yes |
| Bluetooth headphones: codecs | SBC, AAC, LDAC | SBC up to XQ+, AAC, aptX, aptX HD, LDAC, Opus; a codec per headset |
| Bluetooth: absolute volume, headphone buttons | yes | yes (absolute volume is a setting) |
| Bluetooth: headphone battery | no | yes |
| Bluetooth receiver (phone → player) | SBC, AAC, LDAC | SBC, AAC, aptX, aptX HD |
| USB storage | yes | yes |
| USB DAC mode | PCM, DSD (DoP) | PCM |
| AirPlay receiver | yes | AirPlay 2 |
| DLNA, Roon Ready, QPlay | yes | no |
| Phone app | FiiO Control | any [MPD client](https://musicpd.org/clients), for example [M.A.L.P.](https://gitlab.com/gateship-one/malp) |
| SSH, SFTP | no | yes |
| Date and time | by hand, NTP, time zone from the IP address | by hand, NTP, time zone list |
| Firmware update | online or from the card | over USB (`disc-update`) |
| Reset | factory reset | reset all settings |
| Root shell, own scripts | no | yes |

## Before you start

- **The player must run stock firmware V2.57.** The flasher checks this and writes nothing on any other version. Update older players with FiiO's normal update first.
- A Linux PC (x86_64) with about 11 GB of free disk space.
- A USB-C data cable.
- The [Buildroot host tools](https://buildroot.org/downloads/manual/manual.html#requirement-mandatory), host gcc 10 or newer, `curl`, Python 3.9 or newer with `venv`, `libusb-1.0`, and the static C library (for the USB flasher tool). On Debian or Ubuntu:

```
sudo apt install build-essential bc bzip2 cpio curl file git libusb-1.0-0 patch perl python3 python3-venv rsync unzip wget xz-utils
```

On Fedora also install `glibc-static`, on openSUSE `glibc-devel-static`.

Or build with only Docker or Podman: see [Build in a container](#build-in-a-container). Flashing still needs Python with `venv`, `curl`, `libusb-1.0` , or [flasher app](#experimental-flasher-cross-platform-app)

## Build

```
git clone https://github.com/olegantonyan/discfw.git
cd discfw
make
```

The first build can take an hour. `make` downloads everything it needs:

| Input | From |
|---|---|
| Buildroot 2026.02.3 | buildroot.org |
| Source of all packages (MPD, BlueZ, LVGL, …) | their upstream sites, through Buildroot |
| FiiO V2.57 update file (105 MB) | `fiio-firmware.fiio.net`, decrypted during the build |

Results in `output/images/`:

- `disc-rootfs-96M.bin`: the discfw image to flash.
- `stock-rootfs-v257-96M.bin`: FiiO's stock root file system, to go back.
- `rootfs.squashfs`, `xImage-stock-v257` (FiiO's kernel, not flashed), `sha256sums.txt`.

More build targets: [DEVELOPMENT.md](docs/DEVELOPMENT.md#build).

### Build in a container

This needs only Docker or Podman:

```
scripts/docker-build
```

It runs `make` in a Debian 12 container. Arguments run another command, for example `scripts/docker-build make br-discui-rebuild`. `dl/` and `output/` stay on the PC. It uses Podman if installed. `DISC_ENGINE=docker` picks Docker. A PC build and a container build cannot share `output/`: run `rm -rf output` to switch.

## Flash

Flashing uses the SoC's mask-ROM USB mode and the flasher of the [diskOS](https://github.com/b0hemia/diskOS) project. `scripts/disc-flash` downloads a fixed diskOS version into `dl/` and sets it up. You do not need to install diskOS.

1. Check everything without the player:

```
scripts/disc-flash check
```

2. The first time, it asks you to install a udev rule, so your user can access the player in mask-ROM mode:

```
sudo install -m 0644 dl/diskOS-*/udev/70-diskos-maskrom.rules /etc/udev/rules.d/ && sudo udevadm control --reload-rules && sudo udevadm trigger
```

3. Start the flash:

```
scripts/disc-flash rootfs
```

4. Put the player into **mask-ROM mode**: turn it off, hold **Volume Down**, plug in the USB cable, release after 3 seconds. The screen stays black.
5. Type `flash`. Writing takes about 18 minutes. Do not unplug the cable.
6. When it says `flashed`, unplug the cable and hold **Power** for about 6 seconds. The player starts discfw.

Before writing, the flasher checks that the kernel and the recovery system are FiiO V2.57. It writes only `mtd2`, skips bad blocks and reads every block back. It never writes the boot loader, the kernel, the recovery system, the `mac` partition or your data.

If a flash fails, read the message. If the result is unknown, the player may still be writing: leave it connected for 25 minutes. Each new try needs a full power-off and mask-ROM mode again. Mask-ROM mode is part of the SoC, so it always works, even with broken flash.

## Update a player that runs discfw

```
scripts/disc-update
```

No mask-ROM mode needed, only the USB cable. It boots the new image once, then writes only the changed blocks of `mtd2` and checks them. This takes one to two minutes, a mask-ROM flash about 20. If it fails halfway, run `disc-update` again before you reboot, or use `disc-flash rootfs`. Details: [DEVELOPMENT.md](docs/DEVELOPMENT.md#test-without-flashing).

## Back to stock

```
scripts/disc-flash stock
```

Then steps 4–6 above. This writes FiiO's original V2.57 root file system (`output/images/stock-rootfs-v257-96M.bin`). Your stock settings stay. discfw's folder `/usr/data/discfw` stays too, and stock ignores it.

## Experimental flasher cross-platform app

`discfw-flasher` ([flasher-app/](flasher-app/README.md)) does the same jobs as the scripts above. It is one program for Linux, macOS and Windows, with a window or a command line. It needs no external dependencies. A full write of an unchanged image takes about 2 minutes.

Ready-made binaries are in the [nightly release](https://github.com/olegantonyan/discfw/releases/tag/nightly), rebuilt on every push. Or build it:

```
cd flasher-app && cargo build --release
target/release/discfw-flasher install ../output/images/rootfs.squashfs
target/release/discfw-flasher update ../output/images/rootfs.squashfs
target/release/discfw-flasher restore-stock
```

## Hardware

| Part | What |
|---|---|
| SoC | Ingenic X2000 (XBurst II, MIPS32), 2 CPU threads at 1.2 GHz, FPU |
| RAM | 128 MiB LPDDR3 (117.5 MiB usable) |
| Flash | 256 MiB SPI NAND |
| Screen | 360×360 round, ST77916 over MIPI DSI; CST816T touch |
| Audio | 2× Cirrus CS43131 DAC (one per channel), 3.5 mm and 4.4 mm balanced outputs |
| Radio | AP6212 (Broadcom BCM43438): Wi-Fi 2.4 GHz, Bluetooth |
| Power | SGM41513 charger, CW2217 fuel gauge, AW35615 USB-C controller |
| Other | microSD, USB-C, 4 buttons (Power, Volume +, Volume −, Play) |

Pins, buses and more: [docs/HARDWARE.md](docs/HARDWARE.md). Flash partitions (`mtd0`…`mtd7`): [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#flash-partitions).

## How it works

The SoC's mask ROM starts FiiO's boot loader (`mtd0`). It loads FiiO's kernel (`mtd1`). The kernel mounts the discfw root file system (`mtd2`, read-only squashfs) and runs `/linuxrc`, then BusyBox init. Settings and state live in `/usr/data/discfw` on the stock data partition (`mtd7`). Music lives on the microSD card.

```
 buttons ──► discsys ◄────────────── discui ◄── touch
             keys, screen, power,    LVGL UI on /dev/fb0
             settings, Wi-Fi, BT         │
                 │ volume                │ MPD protocol
                 ▼                       ▼
              discd ◄── libdisc_hook ◄── MPD ◄── music on microSD
              DAC, charger               │
                 │ ioctl, I2C            │ PCM over I2S
                 ▼                       ▼
              stock kernel drivers ──► 2× CS43131 DAC ──► headphones
```

- **MPD** plays the music. `libdisc_hook` in its ALSA output tells `discd` the sample rate and when to mute.
- **discd** drives the DAC and the charger through the stock kernel drivers.
- **discsys** is the system policy: buttons, screen, power profiles, settings, Wi-Fi, Bluetooth, volume.
- **discui** is the UI. It talks to MPD and discsys. If it crashes, it restarts, and the buttons keep working.
- The stock kernel stays, so discfw needs 8 kernel modules and the radio firmware from FiiO's update file. The build downloads it (see [Blobs and stock firmware](#blobs-and-stock-firmware)).

Design and dev tools: [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md). Kernel interfaces and quirks: [docs/STOCK_KERNEL.md](docs/STOCK_KERNEL.md).

## Blobs and stock firmware

discfw is built from source, except these parts from FiiO:

- **On the player, never written by discfw:** the boot loader (`mtd0`), FiiO's Linux 4.4.94 kernel (`mtd1`), the recovery system (`mtd3`, `mtd4`).
- **From FiiO's official V2.57 update file, downloaded during the build:** 8 kernel modules (SD card, Wi-Fi, GPIO, ADC, watchdog, helpers), the Broadcom Wi-Fi firmware and board calibration, the Bluetooth patch file.

The kernel and the modules are GPL, but FiiO has not published their source [yet](https://www.head-fi.org/threads/echoes-of-time-snowsky-disc-pure-audio-player-is-officially-released.979352/page-22#post-19294162). The radio firmware is closed Broadcom code. So this project does **not** publish built images: build your own.

## diskOS and discfw

[diskOS](https://github.com/b0hemia/diskOS) is another open project for the same player. Without it, discfw would not exist. Thanks to the diskOS authors for:

- the mask-ROM flash chain: `usbboot`, the GPL SPL that starts the RAM, the NAND writer, and the V2.57 check before any write. discfw uses all of it unchanged through `scripts/disc-flash`;
- the list of official FiiO update files and their hashes, the first hardware notes, and the diskOS Dev image, which gave the first root shell on this player.

| | diskOS | discfw |
|---|---|---|
| Kernel | FiiO stock 4.4 | FiiO stock 4.4 (goal: mainline 7.4) |
| Root file system | FiiO stock, plus a small patch | own, built from source with Buildroot |
| Player engine | FiiO's stock `mq_player` | MPD |
| UI | new UI (replaces `mq_ui`) | new UI (`discui`) |
| Writes | only `mtd2`, with the V2.57 check | the same, with the diskOS writer |
| Notable features | own library database, AirPlay receiver, Cast and AirPlay sending, Last.fm, themes, signed app updates | MPD library, SSH and SFTP, MPD over the network, root shell, charge limit |
| Installer | GUI and CLI for Linux, macOS, Windows | `make` and scripts, Linux only |

Both keep FiiO's kernel and write only `mtd2`, so both go back to stock the same way. diskOS keeps as much of the stock system as it can, including FiiO's audio engine. discfw replaces the whole user space, the audio engine too, for control over latency and behavior and for features stock cannot have.

## Documentation

- [docs/USAGE.md](docs/USAGE.md): UI, buttons, settings, Wi-Fi, Bluetooth, SSH, MPD, USB modes, battery, commands.
- [docs/HARDWARE.md](docs/HARDWARE.md): chips, buses, pins, NAND, boot chain, mask-ROM mode.
- [docs/STOCK_KERNEL.md](docs/STOCK_KERNEL.md): how discfw uses the stock kernel, kernel bugs and workarounds, the blob list.
- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md): source layout, flash partitions, design, testing without flashing, PC build, device tests, roadmap.
- [docs/MAINLINE.md](docs/MAINLINE.md): the parked Linux 7.4 port on branch `kernel-74`.
- [flasher-app/README.md](flasher-app/README.md): `discfw-flasher`, the desktop flasher, and its mask-ROM writer.

## License

discfw's own files are under the GNU General Public License v3.0 or later ([LICENSE](LICENSE)). The patches in `patches/` follow the licenses of the projects they patch. Downloaded parts keep their own licenses; `make br-legal-info` lists them.

Bug reports and pull requests are welcome. Please test changes on a real player and say how you tested. `scripts/host-test --container` runs the unit, UI and crawl tests on a PC, as CI does ([DEVELOPMENT.md](docs/DEVELOPMENT.md#pc-tests)).
