Open firmware for the FiiO Snowsky Disc

> [!WARNING]
> discfw is in early development. You can always go back to FiiO's stock firmware over USB (see [Back to stock](#back-to-stock)). This project is not made, supported, endorsed or even tolerated by FiiO.

discfw replaces the software of the [FiiO Snowsky Disc](https://www.fiio.com/disc) music player. It is an open system, built from source with [Buildroot](https://buildroot.org/). It's the whole userspace on top of FiiO's boot loader and Linux 4.4 kernel.

Highlights:

- Music playback with [MPD](https://www.musicpd.org/): gapless, without annoying delay before a track starts.
- Equalizer: AutoEQ presets from the card, a 10-band graphic EQ, a parametric editor. One preset per output, per headphone jack (3.5 mm, 4.4 mm) and per Bluetooth headset.
- CUE sheets, even broken ones and old Windows encodings.
- Lyrics from the card: synced LRC and plain text from tags. Tap the cover, swipe to the lyrics.
- A new touch UI with optimized performace - fast and snappy even at 55k+ songs collection.
- Bluetooth headphones: SBC up to XQ+, AAC, aptX, aptX HD, LDAC, Opus; a codec per headset; headphone battery level, buttons, absolute volume.
- USB storage mode, USB DAC mode, Bluetooth receiver mode, AirPlay 2 receiver mode, S/PDIF output on the 3.5 mm jack.
- External USB DAC on the USB-C port: sound moves to it when it is plugged in, with the DAC's own volume control and its own EQ preset.
- Wi-Fi with SSH, SFTP and MPD over the network. Any [MPD client](https://musicpd.org/clients) can control the player, also over a phone's Wi-Fi hotspot.
- mDNS: find the player on the network by name.
- Battery indicator, charge limit (can be skipped once), low-battery power-off, sleep timer, configurable buttons.
- Longer battery life (yet to research what's draining the battery in stock firmware).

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

1. **Performance.** Tracks start and skip fast. The stock player waits in 1-second steps on a track change and powers the DAC down on pause. discfw keeps the DAC ready: a skip takes 30–50 ms at the same sample rate, about 300 ms when the rate changes. The UI is fast and snappy, optimized to handle large music collections.
2. **Stability**. Bluetooth connects on the first attempt. Playback doesn't randomly stop after the first track. And other little bugs and annoyances fixed.
3. **Functionality.** Improved folders navigation, playlists management, EQ presets per output device, Bluettooth codec per headset, multiple saved WiFi networks.
4. **Open Source.** All source is here, easy to change and tinker. Some proprietary blobs remain and loaded from the player's recovery partition on boot (see [Blobs and stock firmware](#blobs-and-stock-firmware)).
5. **Ulimately: the newest mainline Linux kernel and 100% open source.** A Linux 7.4 port almost works: [docs/MAINLINE.md](docs/MAINLINE.md). Replacing as many blobs as possible with open source drivers.

## Status

| Feature | Stock V2.57 | discfw |
|---|---|---|
| Formats | MP3, FLAC, WAV, AIFF, ALAC, AAC, Ogg Vorbis, APE, WavPack, WMA | the same, plus Opus, MP2, MKA |
| DSD (DSF, DFF), SACD ISO, DTS | yes | no |
| CUE sheets | file or embedded | file or embedded, also broken sheets and old Windows encodings |
| Track start, skip | in 1 s steps | 30–50 ms at the same rate |
| Gapless | setting (glitched) | always |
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
| Phone app | FiiO Control | any [MPD client](https://musicpd.org/clients) |
| SSH, SFTP | no | yes |
| Date and time | by hand, NTP, time zone from the IP address | by hand, NTP, time zone list |
| Firmware update | online or from the card | over USB (flasher app) |
| Reset | factory reset | reset all settings |
| Root shell, own scripts | no | yes |

## Install

You need:

- **A player with stock firmware V2.57.** The flasher checks this and writes nothing on any other version. Update older players with FiiO's normal update first.
- A PC with Linux, macOS or Windows.
- A USB-C data cable.

Steps:

1. Download from the [nightly release](https://github.com/olegantonyan/discfw/releases/tag/nightly):
   - `discfw-flasher` for your system;
   - the image `discfw-DATE-COMMIT.squashfs`.
2. Start `discfw-flasher`. Choose **Install discfw** and the image.
3. Put the player into **mask-ROM mode**: turn it off, hold **Volume Down**, plug in the USB cable, release after 3 seconds. The screen stays black.
4. Writing takes 1–2 minutes. Do not unplug the cable.
5. When it is done, unplug the cable and hold **Power** for about 6 seconds. The player starts discfw.

In a terminal: `discfw-flasher install discfw-DATE-COMMIT.squashfs`. `discfw-flasher install --latest` downloads the newest image itself.

USB access:

- Linux: the flasher offers to install a udev rule. Or run it as root.
- macOS: nothing to install.
- Windows: the flasher offers to install Microsoft's WinUSB driver. This needs administrator rights.

Before writing, the flasher checks that the kernel and the recovery system are FiiO V2.57. It writes only `mtd2`, skips bad blocks and reads every block back. It never writes the boot loader, the kernel, the recovery system, the `mac` partition or your data. If a write fails, write again in mask-ROM mode. Mask-ROM mode is part of the SoC, so it always works, even with broken flash, which makes the player unbrickable.

## Update

The player must run discfw in Player mode. No mask-ROM mode needed, only the USB cable. Start `discfw-flasher`, choose **Update discfw** and the new image. Or in a terminal: `discfw-flasher update discfw-DATE-COMMIT.squashfs`. The player starts the new image once, then writes only the changed blocks of `mtd2` and checks them. This takes 1–2 minutes.

## Back to stock

Start `discfw-flasher` and choose **Restore stock firmware**. Or in a terminal: `discfw-flasher restore-stock`. Then steps 3–5 of [Install](#install). The flasher downloads FiiO's V2.57 update file (105 MB, `fiio-firmware.fiio.net`), decrypts it, checks it by SHA-256 and writes FiiO's original root file system. Your stock settings stay. discfw's folder `/usr/data/discfw` stays too, and stock ignores it.

## Build it yourself

How to build discfw: [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#build).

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
- The stock kernel stays, so discfw needs 4 FiiO kernel modules and the radio firmware. It loads them at boot from the player's recovery partition (see [Blobs and stock firmware](#blobs-and-stock-firmware)).

Design and dev tools: [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md). Kernel interfaces and quirks: [docs/STOCK_KERNEL.md](docs/STOCK_KERNEL.md).

## Blobs and stock firmware

discfw is built from source, except these parts from FiiO:

- **On the player, never written by discfw:** the boot loader (`mtd0`), FiiO's Linux 4.4.94 kernel (`mtd1`), the recovery system (`mtd3`, `mtd4`).
- **Read at boot from the recovery system (`mtd4`, FiiO firmware V2.57), not included in the image:** 4 kernel modules (SD card, Wi-Fi, helpers), the Broadcom Wi-Fi firmware and board calibration, the Bluetooth patch file. discfw checks each file by SHA-256 before it loads it. The installers write discfw only to a player whose recovery system is FiiO's V2.57.

The kernel and the modules are GPL, but FiiO has not published their source [yet](https://www.head-fi.org/threads/echoes-of-time-snowsky-disc-pure-audio-player-is-officially-released.979352/page-22#post-19294162). The radio firmware is closed Broadcom code.

## diskOS and discfw

[diskOS](https://github.com/b0hemia/diskOS) is another open project for the same player. Without it, discfw would not exist. Thanks to the diskOS authors for:

- the mask-ROM flash chain: `usbboot`, the GPL SPL that starts the RAM, the NAND writer, and the V2.57 check before any write. The flasher app uses the SPL; the scripts (`scripts/disc-flash`) use all of it unchanged;
- the list of official FiiO update files and their hashes, the first hardware notes, and the diskOS Dev image, which gave the first root shell on this player.

| | diskOS | discfw |
|---|---|---|
| Kernel | FiiO stock 4.4 | FiiO stock 4.4 (goal: mainline 7.4) |
| Root file system | FiiO stock, plus a small patch | own, built from source with Buildroot |
| Player engine | FiiO's stock `mq_player` | MPD |
| UI | new UI (replaces `mq_ui`) | new UI (`discui`) |
| Writes | only `mtd2`, with the V2.57 check | the same, with its own writer (flasher app) or the diskOS writer (scripts) |
| Notable features | own library database, AirPlay receiver, Cast and AirPlay sending, Last.fm, themes, signed app updates | MPD library, SSH and SFTP, MPD over the network, root shell, charge limit |
| Installer | GUI and CLI for Linux, macOS, Windows | the same (flasher app); scripts for developers |

Both keep FiiO's kernel and write only `mtd2`, so both go back to stock the same way. diskOS keeps as much of the stock system as it can, including FiiO's audio engine. discfw replaces the whole user space, the audio engine too, for control over latency and behavior and for features stock cannot have.

## Documentation

- [docs/USAGE.md](docs/USAGE.md): UI, buttons, settings, Wi-Fi, Bluetooth, SSH, MPD, USB modes, battery, commands.
- [docs/HARDWARE.md](docs/HARDWARE.md): chips, buses, pins, NAND, boot chain, mask-ROM mode.
- [docs/STOCK_KERNEL.md](docs/STOCK_KERNEL.md): how discfw uses the stock kernel, kernel bugs and workarounds, the blob list.
- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md): build, flashing with scripts, source layout, flash partitions, design, testing without flashing, PC build, device tests, roadmap.
- [docs/MAINLINE.md](docs/MAINLINE.md): the parked Linux 7.4 port on branch `kernel-74`.
- [flasher-app/README.md](flasher-app/README.md): `discfw-flasher`, the desktop flasher, and its mask-ROM writer.

## License

discfw's own files are under the GNU General Public License v3.0 or later ([LICENSE](LICENSE)). The patches in `patches/` follow the licenses of the projects they patch. Downloaded parts keep their own licenses; `make br-legal-info` lists them.

Bug reports and pull requests are welcome. Please test changes on a real player and say how you tested. `scripts/host-test --container` runs the unit, UI and crawl tests on a PC, as CI does ([DEVELOPMENT.md](docs/DEVELOPMENT.md#pc-tests)).
