# Development

How discfw is built and how to work on it. To install a ready image with the flasher app: [README](../README.md#install).

## Source layout

```
Makefile                  downloads and patches Buildroot, then runs it (output in output/)
configs/disc_defconfig    the Buildroot configuration
package/                  our Buildroot packages: libdisc, discd, discsys, discui, lvgl, libldac, font-droid-fallback
src/common/               libdisc: settings, key/value protocol, paths, text helpers, EQ, MPD database reader, unit tests
src/discd/                discd (DAC, charger), discctl, the ALSA hook libdisc_hook.so, discreset
src/discsys/              discsys (system policy), the discfw command
src/discui/               discui (LVGL UI), unit tests
board/disc/               rootfs overlay (init scripts, helpers), post-build and post-image scripts, ABI check
patches/buildroot/        patches for Buildroot itself
patches/packages/         patches for Buildroot packages (MPD, mdnsd, glib, linux-headers, brcm-patchram-plus)
scripts/                  PC tools: flash, USB shell, test without flashing, Wi-Fi, Bluetooth, PC build and tests
scripts/device/           test scripts, installed on the player in /usr/libexec/discfw-test/
test/                     PC UI tests (pytest): harness, scenario tests, crawler, monkey
docker/Dockerfile         build image for scripts/docker-build
docker/hosttest.Dockerfile  PC test image for scripts/host-test --container
docs/                     this documentation
```

## Flash partitions

The player has 256 MiB of NAND flash, split into 8 partitions. Linux calls each one an MTD (memory technology device) and numbers them from 0: `/dev/mtd0` … `/dev/mtd7`. discfw writes only `mtd2` and its own folder on `mtd7`. Everything else stays FiiO's, so the way back to stock is simple: write the stock `mtd2` again.

| Partition | Name | Size | Holds | Used | discfw |
|---|---|---|---|---|---|
| `mtd0` | uboot | 2 MiB | FiiO's boot loader (SPL with the RAM settings) | first, at every boot | never written |
| `mtd1` | kernel | 8 MiB | FiiO's Linux 4.4.94 kernel | normal boot | never written |
| `mtd2` | rootfs | 128 MiB | root file system (squashfs, read-only) | normal boot | **the discfw image** (96 MiB written, about 20 MiB used) |
| `mtd3` | kernel2 | 8 MiB | recovery kernel | recovery boot, when `mtd5` asks for it | never written |
| `mtd4` | rootfs2 | 25 MiB | recovery root file system | recovery boot | never written |
| `mtd5` | ota | 1 MiB | update state: the boot loader reads it to pick normal or recovery boot | every boot | never written |
| `mtd6` | mac | 1 MiB | data for this one device | | never written; **never erase it** |
| `mtd7` | userdata | 83 MiB | UBIFS, mounted at `/usr/data`: stock settings and discfw state | | only `/usr/data/discfw` |

- `/dev/mtdblock_bbt_ro2` is a read-only view of `mtd2` that skips bad blocks. The kernel boots from it.
- Writing `mtd2`: `scripts/disc-flash` (mask-ROM mode, whole 96 MiB) or `scripts/disc-update` (from a running discfw, changed blocks only, see [Test without flashing](#test-without-flashing)).
- NAND details (page and block size, bad blocks): [HARDWARE.md](HARDWARE.md#flash).

## Build

You need:

- A Linux PC (x86_64) with about 11 GB of free disk space.
- The [Buildroot host tools](https://buildroot.org/downloads/manual/manual.html#requirement-mandatory), host gcc 10 or newer, `curl`, Python 3.9 or newer with `venv`, `libusb-1.0`, and the static C library (for the USB flasher tool). On Debian or Ubuntu:

```
sudo apt install build-essential bc bzip2 cpio curl file git libusb-1.0-0 patch perl python3 python3-venv rsync unzip wget xz-utils
```

On Fedora also install `glibc-static`, on openSUSE `glibc-devel-static`. Or build with only Docker or Podman: see [Build in a container](#build-in-a-container).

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

Results in `output/images/`:

- `rootfs.squashfs`: the discfw image, for the flasher app and `disc-update`.
- `disc-rootfs-96M.bin`: the same image padded to 96 MiB, for `disc-flash`.
- `sha256sums.txt`.

The image contains no FiiO file: the player's own recovery partition provides them at boot (see [Blobs and stock firmware](../README.md#blobs-and-stock-firmware)).

Details:

- `make` downloads Buildroot 2026.02.3 into `dl/`, checks its SHA-256, applies `patches/buildroot/`, loads `configs/disc_defconfig` and builds into `output/`. All downloads go to `dl/`; keep it between builds.
- `make br-<target>` runs any Buildroot target, for example `make br-discui-rebuild`, `make br-menuconfig`, `make br-legal-info`. `make menuconfig` and `make savedefconfig` work as usual.
- Buildroot does not track dependencies. After a package's configure options change, run `make br-<pkg>-dirclean` before the rebuild.
- ccache is on (`~/.buildroot-ccache`, shared with the container).
- `board/disc/check-abi.sh` fails the build if any ELF file is not NaN2008 + FP64. `post-build.sh` fails it if a `.ko` or a radio firmware file gets into the image.
- `board/disc/post-image.sh` pads `rootfs.squashfs` to the writer's fixed 96 MiB (`disc-rootfs-96M.bin`) and writes `sha256sums.txt`.

Patches:

| Patch | Why |
|---|---|
| `patches/buildroot/0001-package-mpd-do-not-require-headers-5.6` | MPD builds and works with 4.4 headers |
| `patches/buildroot/0002-package-bluez-alsa-add-ldac` | bluez-alsa with LDAC (`--enable-ldac`) |
| `mpd/0001-alsa-set-period-time-before-buffer-time` | the stock driver accepts only some buffer sizes ([STOCK_KERNEL.md](STOCK_KERNEL.md#audio-pcm-and-routing)) |
| `mpd/0002-alsa-reopen-instead-of-prepare-after-stop` | the stock DMA driver keeps a stale pointer after stop |
| `mpd/0003-cue-fix-gaps-appended-sheets-quotes-and-track-artist` | EAC "gaps appended" sheets bound tracks to the previous file; stray quotes cut titles; tracks had no artist |
| `mpd/0004-cue-convert-legacy-charsets-and-find-renamed-files` | non-UTF-8 sheets (`charset`, `auto` = CP1251/CP1252); FILE names with another case or suffix, a Windows path, or only the same track number |
| `mpd/0005-decoder-scan-aifc-and-mp2` | scan `*.aifc` and `*.mp2` |
| `mpd/0006-update-expose-embedded-cue-sheets-as-directories` | embedded sheets become tracks in the database, like `.cue` files; one sheet per file; no null call for playlist plugins without a stream reader |
| `mpd/0007-update-keep-what-a-cancelled-walk-did-not-visit` | MPD exiting during a scan (power-off) deleted everything the scan had not reached yet |
| `mdnsd/0001-nsec-for-missing-aaaa` | answer AAAA queries with NSEC (no IPv6) |
| `shairport-sync/0001-alsa-reopen-instead-of-prepare-after-flush-or-underrun` | the stock DMA driver keeps a stale pointer after stop: AirPlay's flush at the start of playback left the output stalled and silent |
| `libglib2/0001-meson-link-test-statx` | uClibc-ng declares `statx`, but the 4.4 headers lack it |
| `linux-headers/0001-scripts-unifdef-rename-constexpr` | build fix for host gcc 15 (C23) |
| `brcm-patchram-plus/0001-wait-with-pause-not-sleep-uint-max` | wait with `pause()` instead of a long `sleep()` |
| `brcm-patchram-plus/0002-wait-250-ms-for-the-firmware-to-boot` | wait 250 ms after Launch RAM, as Linux `btbcm` does: the reset sent at once was lost and resent only after 4 s |

### Build in a container

This needs only Docker or Podman:

```
scripts/docker-build
```

It runs `make` in a Debian 12 container as your user. The checkout is mounted at its own path. Arguments run another command, for example `scripts/docker-build make br-discui-rebuild`. `dl/` and `output/` stay on the PC. It uses Podman if installed. `DISC_ENGINE=docker` picks Docker. A PC build and a container build cannot share `output/`: run `rm -rf output` to switch.

### Builds on GitHub

`.github/workflows/build.yml` builds the image in the container (`scripts/docker-build`), tests and builds the flasher app for Linux, macOS and Windows, and checks the image with the built flasher. On every push to `master` the result replaces the [nightly release](https://github.com/olegantonyan/discfw/releases/tag/nightly): the image `discfw-DATE-COMMIT.squashfs` (the build's `rootfs.squashfs`; date and commit from its `/etc/discfw-release`), the flasher files and `sha256sums.txt`. It also runs on every pull request (the image is built from the PR's own commit), and by hand on any branch (Actions → build → Run workflow, or `gh workflow run build.yml --ref BRANCH`; this works once `build.yml` is on `master`). There the files stay in the run's artifacts, and the release does not change. `dl/` and ccache are cached between runs.

## Flash with scripts

The scripts are the other way to install. They need the build above. They use the SoC's mask-ROM USB mode and the flasher of the [diskOS](https://github.com/b0hemia/diskOS) project. `scripts/disc-flash` downloads a fixed diskOS version into `dl/` and sets it up. You do not need to install diskOS.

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

Before writing, the diskOS writer checks that the kernel and the recovery system are FiiO V2.57. It writes only `mtd2`, skips bad blocks and reads every block back.

If a flash fails, read the message. If the result is unknown, the player may still be writing: leave it connected for 25 minutes. Each new try needs a full power-off and mask-ROM mode again.

## Update with scripts

```
scripts/disc-update
```

No mask-ROM mode needed, only the USB cable. It boots the new image once, then writes only the changed blocks of `mtd2` and checks them. This takes one to two minutes, a mask-ROM flash about 20. If it fails halfway, run `disc-update` again before you reboot, or use `disc-flash rootfs`. Details: [Test without flashing](#test-without-flashing).

## Back to stock with scripts

```
scripts/disc-flash stock
```

Then steps 4–6 of [Flash with scripts](#flash-with-scripts). This writes FiiO's original V2.57 root file system (`output/images/stock-rootfs-v257-96M.bin`). If it is missing, `disc-flash` first runs `scripts/disc-stock-image`: it downloads FiiO's V2.57 update file (105 MB, `fiio-firmware.fiio.net`), decrypts it and checks it by SHA-256. Your stock settings stay. discfw's folder `/usr/data/discfw` stays too, and stock ignores it.

## Design

| Part | Choice | Why |
|---|---|---|
| CPU flags | `BR2_mips_32r5` + NaN2008 + FP64, `-ffp-contract=off` | The FPU is IEEE 754-2008 only; the stock user space is FP64/NaN2008. Buildroot has no XBurst2 option. |
| libc | uClibc-ng 1.0.57, **32-bit `time_t`**, kernel headers 4.4.302 | Kernel 4.4 lacks the 64-bit-time ioctls for ALSA and input. musl always uses 64-bit time; glibc with NaN2008 needs headers 4.5 or newer. |
| Init | BusyBox init + mdev. `/linuxrc` runs `/sbin/init`. When a one-time test boot is armed, it loop-mounts `/usr/data/discfw/boot/rootfs.sqfs` and switches into it. | The stock boot loader passes `init=/linuxrc`. Any failure before the switch boots the NAND image. A RAM copy of the root file system was tried and dropped: without swap, its 17 MB (14.5 % of RAM) stay pinned. |
| Supervision | see [below](#supervision) | A crashed daemon restarts alone and rebuilds its state from MPD, discd and sysfs. No "kill everything" supervisor like stock's. |
| System policy | `discsys` (GLib): buttons, screen power (backlight, `bl_power`, panel and touch sleep, display engine scan-out), power profiles, low battery, settings, volume, library scan policy, Wi-Fi, Bluetooth. Line protocol on `/run/discsys.sock`, command `discfw`. | Buttons, volume, power-off and screen timeouts work while the UI is dead or restarting. |
| Audio | MPD → ALSA `disc` (a `hooks` PCM over `hw:0,3`) → `libdisc_hook.so` → `discd` | On `hw_params` the hook sets the DAC rate and unmutes. On `hw_free` or close it sends `release` (mute after 500 ms unless a new stream unmutes first). So every ALSA client gets the right DAC state, and reopening at the same rate never touches the DAC. MPD: `format "*:32:2"`, DAC rates in `allowed_formats` (others resample to 44.1 kHz), `period_time 40000`. |
| Equalizer | see [below](#equalizer) | Works for MPD, `discuac` and Bluetooth without patching MPD. |
| DAC | `discd` opens `/dev/cs43131` and `/dev/cs43131c` once and keeps them open | Opening runs the full init. Rate change = rate on A, then on C. `audio.balance`, `audio.filter`, `audio.dre` use the stock driver's ioctls, sent only once they differ from the default. |
| USB DAC bridge | `discuac`: a capture thread reads the gadget into a 1 s ring. The main thread opens `disc` (or `disc_spdif24`/`176`/`192`) at the measured rate. It drops or repeats single frames to keep 30 ms of buffer (up to 500 ppm drift). | The kernel guesses the host's rate wrong, so `discuac` measures it. Opening the DAC at a new rate takes about 200 ms, longer than the gadget's buffer lasts at 384 kHz. Measured: 3 % CPU at 384 kHz; the test PC ran 244 ppm fast at 44.1 and 48 kHz. |
| Output routing | discsys (`output.c`, Player mode) enables one MPD output: `USB` if discd reports a USB DAC ready, else `BT` while a bluez-alsa A2DP PCM exists (held 6 s through a codec switch or a dropped link while the headset is still connected), else `DAC`. One command list enables the new output and disables the rest; playback pauses around it and resumes. On a loss it pauses per `audio.pause_usb_loss` / `audio.pause_bt_loss`, or resumes on the next output (also after an MPD error pause). For 3 s after start it does not step down, while MPD restores outputs and Bluetooth comes up. | One place knows every output (it replaced the `discbt` shell loop), so volume, EQ, toasts and the internal DAC's power-down follow the same decision. |
| USB host | discd (`usbhost.c`, 250 ms tick, Player mode only): `typec_state` `AttachedSource` for 2 ticks → role `host`. The first ALSA card with `usbid` and a playback PCM, the same for 2 ticks (7 after it vanished with the cable still attached: a plug wobbling on the way out re-enumerates the DAC), is renamed `DiscUSB` and its mixer probed (playback dB range ≥ 30 dB; PCM, Master, Headphone, Speaker first). Detach → role `device` and 5 V off (`_IO('I',0x29)`). A non-audio device, or no card in 10 s → role `device`, 5 V off until unplugged. discsys sends the volume (`usbvol`) and keeps MPD at 100; discd sets the control in dB with the internal DAC's curve. | The kernel powers the port on a sink attach but never powers it off ([STOCK_KERNEL.md](STOCK_KERNEL.md#usb-host)). The fixed card id gives ALSA a stable name whatever the card index. The mixer is opened per change, so discd never holds the card when it goes away. |
| USB buttons | discsys (`usbkeys.c`): while a USB DAC is ready, it opens each `/dev/input/event*` on the USB bus that has a media key, and scans again 2 s later. It maps kernel key codes (`KEY_VOLUMEUP`, `KEY_PLAYPAUSE`, `KEY_NEXTSONG`…), counts play/pause presses itself and repeats held volume keys. | DACs, dongles and USB-C headsets send the standard HID consumer usages, which the kernel maps to the same key codes for every device. One-button remotes leave multi-press to the host, and not every device repeats a held key. |
| Shutdown | `S95audio stop` pauses MPD (position kept), stops it, then powers the DAC down | no pop at power-off |
| Charge limit | `discd`, every 5 s ([STOCK_KERNEL.md](STOCK_KERNEL.md#charger-sgm41513)) | The stock ioctls also force a 2.4 A input limit. Unplugged → charging on, so a dead `discd` never blocks charging. |
| Radios | see [below](#radios) | |
| Kernel modules | stock, from the recovery partition (`/fiio`), with V2.57's parameters ([list](STOCK_KERNEL.md#fiio-files-discfw-uses)) | |
| UI | `discui`, LVGL 9.6 (static). Own fbdev flush with 180° rotation, own touch reader and gestures, a `poll()` loop that sleeps while the screen is off, recycled list rows, cover art in a worker thread (libjpeg-turbo DCT scaling, libpng). DejaVu Sans through tiny_ttf for accented names. | The panel is mounted upside down. |
| Long lists | see [below](#long-lists) | |
| Formats | MPD: FLAC, MP3 (mpg123), Ogg/Opus, WAV/AIFF (libsndfile), and ffmpeg with only the AAC, ALAC, APE, WavPack, WMA and TTA decoders | the stock formats without a full ffmpeg |
| USB | configfs gadget per boot mode (`S14usbgadget`, mode from `/run/discfw.mode`): Player, Bluetooth receiver and AirPlay receiver = ACM (device class `0xef/02/01`, IAD, so Windows binds its in-box `usbser.sys`); USB storage = ACM + `mass_storage` on `/dev/mmcblk0`; USB DAC = `uac2` alone, bridged to the DAC by `discuac` | FiiO's kernel drops every other function from a config with `uac2`, and unbinding it mid-stream is unsafe. So each gadget is built once per boot, and modes switch by restart: `S13data` reads `mode.next` once, else `mode.default`. |
| S/PDIF | `audio.spdif`: MPD plays to `hw:0,4` (DMA4 → `LO2_MUX`), 24-bit, ≤ 192 kHz; discd keeps the DAC powered down | as stock: the 3.5 mm jack carries S/PDIF while the DAC amps are off |
| Bluetooth receiver | boot mode `btrx`: bluez-alsa as A2DP sink (SBC, AAC, aptX, aptX HD), `bluealsa-aplay` into `default` (→ `disc`) with no software volume; MPD sleeps. discsys follows the connected phone (A2DP Source UUID), its `MediaPlayer1` for track and controls, and its transport `Volume` for the DAC volume | same path as the USB DAC: discd gets the rate from the hook, the DAC attenuates once. LDAC cannot be received (no decoder in the build). |
| AirPlay receiver | boot mode `airplay`: shairport-sync 4.3.7 built for AirPlay 2 (OpenSSL, avahi, D-Bus interface), nqptp for PTP timing (UDP 319/320), avahi-daemon instead of mdnsd for mDNS; ALSA output into `default` (→ `disc`) or `disc_spdif24`, 44.1 kHz S32, periods of 2048 frames in a 16384-frame buffer, precision timing, `interpolation = "basic"`, the sender's volume as software attenuation (`volume_range_db = 60`, `dasl_tapered`); MPD sleeps, Wi-Fi forced on, Bluetooth off. `mode-run` writes `/run/shairport-sync.conf` (name from `net.airplay_name`, device ID from the Wi-Fi MAC). discsys `airplay.c` reads `org.gnome.ShairportSync` over D-Bus: `Active`, `RemoteControl.PlayerState`, `ClientName` and `Metadata`; the player's keys set the DAC volume (`vol.airplay`), apart from the sender's | only avahi can publish `_airplay._tcp` and update its TXT records (shairport-sync's other mDNS backends register one service), so the mode swaps the responder; mdnsd and its NSEC patch stay for Player. AirPlay 2 has no remote control in shairport-sync (`AIRPLAY2.md`), so keys can't drive the sender and the player can't move the sender's slider; the two volumes stay separate, like a speaker with its own knob. The sleep timer calls `DropSession`. AirPlay 1 senders work through shairport-sync's classic fallback. Patch `shairport-sync/0001`: a flush or an underrun reopens the PCM (the stale DMA pointer below left the output stalled and silent). |
| Display engine | discsys stops the DPU's scan-out after panel sleep and restarts it before wake, by reading `/sys/class/graphics/fb0/device/debug/test_fb_disable` / `test_fb_enable`; `/run/dpu.stopped` marks it stopped | 3.0 mA less while paused, 4.4 mA while playing. Never FBIOBLANK: POWERDOWN leaves the panel dark until reboot. |
| Reboot | `/sbin/reboot` wrapper → `discreset` (watchdog reset) | the kernel's restart path hangs |

### Supervision

- inittab `respawn`: `discd`, `discsys`, `mpd-run`, `mode-run` (USB DAC, Bluetooth receiver and AirPlay bridges; in AirPlay mode it also starts avahi-daemon and nqptp under `respawn`), `discui`, `guard`.
- The `respawn` helper restarts a daemon 2 s after it exits. Used for the daemons that init scripts start and stop: `dbus-daemon`, `bluetoothd`, `wpa_supplicant`, `wpa_cli`, `udhcpc`, `dropbear`. bluealsa has its own loop.
- When bluetoothd comes back, discsys reconnects the headset it lost.
- discsys pings the UI every 5 s and kills it after 3 missed answers. Two UI crashes in 10 s → safe mode.
- `guard` drops the page cache when crashes or restarts pile up (3 in 10 s), and saves the log of the first such burst of a boot to `crash.log`.
- `mpd-run` counts only deaths by a signal other than HUP, INT or TERM as crashes. After 3 in a minute it moves the database aside (`database.bad`).

### Equalizer

- ALSA `extplug` `disc_eq` (`libasound_module_pcm_disc_eq.so`) in front of every output: `disc` → `disc_dac` (the hooks PCM), `disc_spdif` → `disc_spdif_hw`, `disc_bt` → `bluealsa`, `disc_usb` → `disc_usb_hw` (card `DiscUSB`).
- discsys resolves the preset for each output and writes it to `/run/eq.dac`, `eq.spdif`, `eq.bt`, `eq.usb`. The plugin checks the file 20 times per second of audio and applies changes live.
- Both jacks share `disc`, so `/run/eq.dac` gets `eq.jack35` or `eq.jack44`, by discsys's active jack (`hw.c` `jack_update`, from discd's `!jack` and `status`; saved as state `audio.jack`). With `--fake-hw`: `discfw jack plug|unplug 35|44`. A settings file with the old `eq.dac` loads it into both jack keys.
- Core in libdisc (`eq.c`): parser, RBJ biquads in double precision, auto preamp, DSP.
- Format and channels pass through (S16, S24, S24_3, S32). No filters and 0 dB preamp → bit-exact copy.
- Same filter count → coefficients swap, filter state kept. Otherwise a 5 ms fade out and in.
- Tiny filter state is zeroed after each block: MIPS traps denormals into slow kernel emulation.

### Radios

- `S35radio` loads `bcmdhd` with stock parameters at every boot. It also owns the Bluetooth power line and needs a 1 MB contiguous buffer, so it loads early and stays loaded. The chip stays off until used. Wi-Fi and Bluetooth then start in parallel.
- Wi-Fi: wpa_supplicant + udhcpc. `wpa_cli` runs `wifi-event`, which gets a new lease when the network changes (udhcpc alone keeps the old one until renewal).
- Bluetooth: `brcm_patchram_plus` on `ttyS0` (the patch at 3 Mbaud, 0.7 s to `hci0`; if `hci0` is not there in 3 s, a power cycle and stock's 115200 baud, 4.9 s), bluetoothd, bluez-alsa as A2DP source (as A2DP sink in the Bluetooth receiver mode). `bt.autoreconnect=0` runs bluetoothd on a copy of `main.conf` with `ReconnectAttempts = 0` and skips the auto-connect at `bt on`.
- bluez-alsa codecs: SBC and AAC (fdk-aac) by default, plus `-c aptx -c aptx-hd -c ldac -c opus`. LDAC comes from `package/libldac` (float build: the fixed-point build costs more CPU). Flags from settings: `--sbc-quality` from `bt.sbc_quality`, `--ldac-quality`/`--ldac-abr` from `bt.ldac_quality`. With `bt.battery`, also HFP-AG for the headphone battery.
- Codec choice: discsys watches bluez-alsa's PCMs over D-Bus. When a headset's codec is not the chosen one (`GetCodecs` lists what it supports), it calls `PCM1.SelectCodec` and pauses MPD around the switch. bluez-alsa rebuilds the transport, so the PCM goes away and comes back.
- discsys waits 2 s after a PCM appears before `SelectCodec`, and retries once. Earlier, it cancels BlueZ's AVDTP Open and crashed bluetoothd 5.79.
- Headphone buttons: discsys registers with BlueZ as a media player (`Media1.RegisterPlayer`), so no `uinput` is needed.

### Long lists

- Songs, Recently added and Hi-res read MPD's database file (`mpd/database`: simple plugin, uncompressed, format 2) with `mpddb.c`. With 54,501 songs this takes 0.55 s; the MPD protocol takes about 15 s. Without the file, discui uses `find` in pages of 1000: MPD drops a client whose reply passes 8 MiB.
- Recently added keeps the newest 2,000 songs (a min-heap on `added`). Hi-res filters by `Format`. Shuffle all is a single `add ""`.
- The Queue and playlist screens read 100-song ranges on demand (`pager.c`: `playlistinfo`/`listplaylistinfo` with a range). Sort loads the whole list in ranges of 1000. Save as playlist is MPD's `save`.
- Never use MPD's `sort`: it copies every match before it applies the window. Over 54k songs MPD was OOM-killed, and again on each restart while the view stayed open.

## Test without flashing

All of these need the player running discfw and connected over USB.

- **USB shell:** `scripts/disc-sh 'cmd' ...` runs commands. `scripts/disc-sh --push LOCAL /tmp/FILE` copies a file (about 16 MB/s, SHA-256 checked). Device: `/dev/serial/by-id/usb-discfw_discfw_Serial_discfw-if00` (change it with `DISC_TTY`). Your user needs access to serial ports (often the `dialout` or `uucp` group).
- **Single files:** `make br-<pkg>-rebuild`, then `scripts/disc-hotpatch usr/bin/mpd usr/sbin/discd ...`. It copies each file from `output/target` into RAM and bind-mounts it over the original. Then restart the daemon (`killall discd discsys discui mpd`; init starts them again). Gone after a reboot.
- **Whole image in the running system:** `make && scripts/disc-tryimage`. It copies `rootfs.squashfs` into RAM, mounts it, binds its `/bin /sbin /lib /usr /etc /var` over the running ones and restarts the services. Gone after a reboot.
- **Boot an image once:** `make && scripts/disc-tryboot`. It stores `rootfs.squashfs` in `/usr/data/discfw/boot`, arms a one-time flag and reboots. `/linuxrc` loop-mounts it. The next boot uses the NAND image again.
- **Write the NAND from discfw:** `make && scripts/disc-update`. A trial boot as above, then `discflash` on the player writes only the `mtd2` blocks that differ. It reads all of them back through `/dev/mtdblock_bbt_ro2` (the kernel's boot path) and, on success, deletes the trial copy. It refuses while `mtd2` is mounted (a NAND boot). Blocks past the image keep old data; squashfs never reads them. `discflash -n FILE` counts the differing blocks and writes nothing; `discflash -b` lists `mtd2`'s bad blocks as the kernel sees them. For the first install, for stock, and when the player does not boot, use `disc-flash`.
- **Check the flash:** `scripts/disc-verify` reads `mtd2` back and compares every 128 KiB block with the image. `NODROP=1` checks what is already in the page cache.
- **Screenshot:** `scripts/disc-shot FILE.png`.
- **Boot timeline:** `/run/boot.log` lists each init script's start and end (seconds since the kernel started) and discui's first frame.
- **USB modes:** they restart the player, so test them from a trial boot and arm it again before each switch: `touch /usr/data/discfw/boot/try`, then `discfw mode storage|usbdac|btrx|airplay|player`. USB DAC mode has no serial shell; use SSH.

## PC build

`scripts/host-build [test|test-asan|discsys|discui|all]` builds into `output/host-discfw` (`HOST_OUT_NAME` changes the folder name):

- `test`: libdisc and its unit tests (they run on every call), and the discui unit tests (`src/discui/test`).
- `test-asan`: the libdisc unit tests with ASan and UBSan.
- `discsys`: `discsys` with ASan and UBSan. `DISC_FAKE_HW=1` (or `--fake-hw`) runs it without the player's hardware.
- `discui`: a headless `discui --host` (or `DISCUI_HOST=1`) with ASan and UBSan, drawing into memory. Drive it through its debug socket; `shot` saves screenshots.
- `all`: all of the above plus `discd` and `discctl`.

Environment: `DISC_RUN_DIR` (sockets, default `/run`), `DISC_DATA_DIR` (settings and state, default `/usr/data/discfw`), `DISC_MUSIC_ROOT`, `DISCUI_FONT`, `DISCUI_ROTATE=0` (no 180° rotation), `DISC_MINUTE_MS` (with fake hardware: the length of a minute for the Wi-Fi and Bluetooth idle-off and the sleep timer). Point them at a PC MPD to test with real music. `echo btrx > $DISC_RUN_DIR/discfw.mode` starts discsys and discui in the Bluetooth receiver mode, with a fake phone; `echo airplay` starts the AirPlay mode with a fake source (`discfw airplay fake start|stop|remote 0|1|meta …`).

`scripts/host-foldertest` tests folder playback end to end. It makes a small music tree, runs a PC MPD (null output) and the headless UI, taps and uses menus, and checks the queue: start track, rejected files, play through folders, end of card, recursive order, shuffle, CUE sheets, the Library Songs, Hi-res and Recently added menus, and the order of a playlist created from a folder. Also needs mpd, mpc, socat and ffmpeg. Run it after any change to folder or library playback.

`scripts/host-outputtest` tests output routing: a PC MPD with null outputs named like the player's (DAC, BT, USB) and `discsys --fake-hw` (`discfw usb attach [hw] | detach`, `discfw bt connect | disconnect`). It checks the priority, pause or resume on a USB or Bluetooth loss, MPD pinned at 100 with hardware volume, the per-device software volume, and an output MPD restored that is gone. Needs mpd, mpc and ffmpeg. Run it after any change to routing or volume.

`scripts/host-airplaytest [SHOTDIR]` tests the AirPlay mode with `discsys --fake-hw` and the headless UI: the Wi-Fi check before the mode, the player's volume untouched by the sender's, `!airplay` events, keys with and without remote control, the sleep timer, and the waiting and playing screens (screenshots into SHOTDIR); then the D-Bus path against a stand-in for shairport-sync on a private bus (`DISC_AIRPLAY_DBUS=1` makes `--fake-hw` use D-Bus for AirPlay), including its restart. Needs socat, dbus-daemon, gdbus and python3-gi.

`scripts/host-lyricstest [SHOT_DIR]` tests lyrics end to end the same way: generated files carry lyrics in every tag format (ID3 USLT/SYLT/TXXX, Vorbis, Opus, MP4, ASF, Matroska, APE, Lyrics3, WAV/AIFF chunks) and sidecars in legacy encodings (KOI8-R, CP866, CP1251, UTF-16, GBK, Shift-JIS, RTF and HTML documents, a CUE image), then it taps, swipes and holds in the cover/lyrics overlay. Also needs python3-mutagen. `--fixtures DIR` only writes the files (small ones, for the player). `make -C src/common test/lyricsdump` builds a host tool that runs the lookup on files or on `path\ttitle\tartist\talbumartist\ttrack\talbum` lines from stdin and prints the source, encoding and time per file.

Needs: a C compiler with ASan/UBSan, make, cmake, ninja, pkg-config, rsync, curl, and the development packages of glib-2.0 (with gio-unix), libmpdclient ≥ 2.23, libpng, libjpeg and zlib. The LVGL source is downloaded and checked against `package/lvgl/lvgl.hash` if `dl/lvgl` lacks it.

### PC tests

`scripts/host-test [--container] [all|unit|shell|ui|crawl|monkey] [--full] [-- PYTEST_ARGS]` runs them all; GitHub Actions runs the same on every push and pull request (`.github/workflows/test.yml`), with the long crawl and monkey runs nightly.

- `--container` runs inside `docker/hosttest.Dockerfile` (Ubuntu 24.04 with libmpdclient 2.23 and MPD 0.24.8 with the player's patches, so the CUE checks pass), with podman or docker. Its objects go to `output/host-ctr`.
- `unit`: `host-build test` and `test-asan`. `shell`: the four `host-*test` scripts above.
- `ui`: the pytest suite in `test/`: every screen, menu, settings page and mode, against a PC MPD with null outputs, `discsys --fake-hw` and the headless UI, one fresh stack per test. A test also fails on a sanitizer report, an LVGL or GLib warning in a log, an unexpected exit, or a process that does not exit cleanly on SIGTERM. The PC builds link a sanitized libdisc. Needs python3-pytest (python3-pytest-xdist for 4 parallel workers), ffmpeg and the fonts named in the Dockerfile.
- `crawl`: from the home screen, each screen and each settings page, taps and holds the rows and buttons it finds (a sample of long lists) and records every state it reaches. It skips actions that end the session or delete data (`DENY` in `test/harness/crawl.py`; `test_destructive.py` covers them) and resets the screen-timer and power settings it changes.
- `monkey`: random taps, holds, swipes and rotations from a seed (`--seed N`, `MONKEY_SEED`) for 60 s (`--full`: 4 seeds × 5 min).
- `--full`: the nightly run, deeper crawl and longer monkey.

Results go to `output/host-test`: `summary.md`, JUnit files, and per test `artifacts/<test>/` with the process logs, a screenshot of every state reached, and on a failure the UI tree (`dump.txt`) and `state.txt`. `index.html` shows all screenshots; `crawl.json` lists states, edges and taps that changed nothing.

The tests drive the UI through its debug socket (`discfw ui`, `src/discui/dbg.c`): besides `tap`, `swipe` and `shot`, `idle` waits until input and scrolling are done, `rows` lists the current list's rows from its model, `row N tap|hold` scrolls a row into view and presses it, `tapt`/`holdt TEXT` find a row or a visible label by text, `targets` lists what can be pressed, `at X Y` says what a press there would hit, `type TEXT` fills a text prompt, and `state` reports the screen stack, settings page, list, modal and toast. `discfw schema [PREFIX]` lists every setting with its type, page, label, range, choices, default and value.

## Tests on the player

Installed in `/usr/libexec/discfw-test/` (source in `scripts/device/`). Run them over `scripts/disc-sh` or SSH.

| Script | Tests |
|---|---|
| `skipstress.sh` | random next/previous bursts; checks DMA pace, MPD time, DAC state |
| `skiplat.sh` | skip latency |
| `ratetest.sh DIR` | every file in DIR: PCM rate, DMA pace, `SP_SRATE` on both chips |
| `transport.sh DIR` | gapless, seek, pause, stop |
| `soak.sh SECONDS` | long playback |
| `loadtest.sh FILE` | playback under CPU, SD and memory load |
| `radiotest.sh` | Wi-Fi and Bluetooth bring-up, as stock does it |
| `uitest.sh [DIR]` | discsys + discui + MPD through their sockets (plays DIR, then pauses) |
| `lyricstest.sh LIST [OUT]` | plays each URI in LIST and prints the lyrics discui found: lines, synced, source, encoding, lookup ms (changes the queue) |
| `hwprobe.sh` | read-only hardware overview |
| `msctest.sh` | USB mass storage next to the serial port, from a RAM disk; run it detached, it reverts by itself |
| `usbdactest.sh [URI]` | external USB DAC over SSH: asks you to plug and unplug it; role, 5 V, card, routing, rate, volume, pause on loss, battery current |

## Measurements

The skip, boot, memory and stability rows are from 2026-11-25, before the current UI and discsys. They need measuring again.

| What | Result |
|---|---|
| Skip, same sample rate (from `mpc next` until the PCM runs again, ~10 ms resolution) | 29–49 ms |
| Skip, rate change | about 300 ms |
| Services up after kernel start (2026-12-02, NAND boot, `/run/boot.log`) | 4.3 s (was 9.8 s); `rcS` 1.25 s, of which the card mount 0.5 s |
| First UI frame after kernel start (same) | 4.6 s (before: about 12.8 s, waiting for MPD's database) |
| Bluetooth ready, bluealsa running (same) | 5.8 s (was 19.3 s); `hci0` 0.7 s after `brcm_patchram_plus` starts (was 8.7 s) |
| Reboot until USB is back | about 7 s |
| `S95audio stop` | 0.35 s |
| Memory use (RSS) | mpd 12.6 MB, bluetoothd 2.9 MB, discui 2.6 MB, dbus 1.1 MB, discd 0.4 MB |
| MPD memory with a 54,501-song database and a 16k queue (2026-11-28) | 33–35 MB RSS |
| Equalizer CPU (2026-11-27) | 10 filters: 2.1 % at 44.1 kHz, 18 % at 384 kHz. 30 filters: 4.9 % / 44 % |
| Bluetooth encoder, 48 kHz stereo, % of one core (2026-11-29) | LDAC 990 kbps 3.0 (fixed point 3.7), aptX HD 8.3, AAC 220 kbps 4.2 |
| `disc-update`, 20.6 MB image (2026-11-29) | 155 of 158 blocks written and checked in 8.4 s, unchanged image 2.0 s; push into `/usr/data` 1.6 MB/s; whole run 55–103 s |
| Stability | rates 20/20, transport 8/8, skip bursts 60/60, load test clean, no pops at start, stop, skip or power-off |

## Roadmap

- **USB DAC:** native DSD (the gadget's alt setting 2) and DoP.
- **4.4 mm plug detect:** test with a real plug (ADC channel 2, stock thresholds).
- **AirPlay receiver:** test with an iPhone, battery current while playing, dropouts with Wi-Fi power save on.
- **Bluetooth receiver:** test with phones (pairing, volume both ways: BlueZ 5.79 offers the phone volume notifications only to controllers without absolute volume, `avrcp.c` `target_init`), delay reporting, LDAC decoding.
- **Power:** measure the display-engine stop and the radio idle-off on the player. Calibrate the battery current reading ([STOCK_KERNEL.md](STOCK_KERNEL.md#fuel-gauge-cw2217)).
- **Ideas the open user space allows:** audio streaming over the network (RTP), more MPD plugins.
- **Mainline kernel:** [MAINLINE.md](MAINLINE.md).
