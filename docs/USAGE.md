# Using discfw

How to use the player with discfw: the UI, buttons, settings, network, Bluetooth and the command-line tools. Commands marked "on the player" run in the player's shell (`scripts/disc-sh` over USB, or SSH). `scripts/...` commands run on the PC, inside this repository, with the player connected over USB.

## UI

- **Screens:** Home, Folders, Now playing, Queue, Playlists, Library, Settings.
- **Back:** swipe right from the left edge, on every screen except the lock screen, also out of menus and dialogs. A bulge shows how far you are.
- **Shade:** pull down from the top edge: the current song (tap it for Now playing), player controls, volume, brightness, Wi-Fi and Bluetooth toggles, Home, Settings. Hold the Wi-Fi or Bluetooth toggle to open its settings.
- **Lock screen:** comes on when the screen wakes (`lock.*` settings). Swipe up to unlock.
- **Folders:** a letter strip for fast scrolling. Each folder remembers its position. Hold a row for its menu: play, shuffle (starts at a random song), add to queue, create playlist, add to playlist. With `play.recursive`, subfolders come after a folder's own songs, in the same order as on screen. Folders that are not in the library yet play at once and are scanned in the background. With `play.through_folders` (on by default) and the Sequential or "Sequential, no loop" order, the next folder (in the order Folders shows) is queued while a folder's last song plays, and the played folder leaves the queue. At the end of the card, Sequential starts again from the first folder; "Sequential, no loop" stops.
- **Library:** Search, Artists (`lib.artist_tag`; sorted by ArtistSort/AlbumArtistSort), Albums, Songs (every song by title, headed by Shuffle all), Genres, Composers, Years, Recently added, Hi-res (above 48 kHz, or 24/32-bit), and apart from them a Scan for changes shortcut that shows the song count or the scan in progress, with a rough percentage (the top-level card folder MPD reads now, by its position on the card). An album is its album name plus album artist (or artist, when the album artist tag is missing), shown with artist and year; album tracks show disc headers. Hold a row, or tap the title, for its menu: play, shuffle, add to queue, add to playlist, open folder. Holding Songs, Recently added or Hi-res acts on all of their songs. The queue holds up to 65,536 songs. Search matches artist, album and title, ignoring case for Latin letters only. Recently added follows MPD's "added" time, so right after a full scan or a library reset it is in scan order.
- **Long names** scroll by themselves (`ui.marquee`: all, only the playing item, off). Hold a row and drag sideways to scroll its name by hand.
- **Now playing:** to seek, hold the cover and turn it (one turn = 1 minute). Cover style: none, static, rotating or vinyl (`ui.cover_mode`). ≡ opens the menu.
- **Screen rotation:** `ui.rotation` turns the picture and touch by 0°, 90°, 180° or 270°, as on stock; it applies at once. The boot logo and the buttons stay as they are.
- **Accent color:** `ui.accent` (teal, cyan, blue, purple, pink, red, orange, amber, green). Changing it or `ui.font` restarts the UI.
- **Playlists:** MPD stored playlists, each with its own play order.
- **Long lists:** the Queue and playlists load 100 songs at a time as you scroll, so even a whole-library queue opens at once. Album or folder headers (`pl.group`) show for lists up to 2,000 songs, and Sort works up to 5,000.
- **Settings:** made from the settings list below: battery, power profiles, library, buttons, screen, time zone, system.
- If the UI crashes twice within 10 s, it starts in a safe mode.

## Buttons

Defaults:

| Button | Press | Double press | Hold |
|---|---|---|---|
| Play | play / pause | next track | previous track |
| Volume + | volume up | next track | volume up, repeating |
| Volume − | volume down | previous track | volume down, repeating |
| Power | screen off / on | — | power off (after release) |

Every button × press type × screen state is a setting: `keys.<play|volup|voldown|power>.<short|double|long>.<on|off>` (`on` = screen on). Power has no `long` setting: holding it for `keys.power_long_ms` (1.5–4 s) always powers off. Timing: `keys.double_ms`, `keys.long_ms`, `keys.repeat_ms`. List them with `discfw list keys.` on the player.

## Settings

Settings are stored in `/usr/data/discfw/settings` (`key=value`, only values that differ from the default). The full list with ranges and choices is in [`src/common/settings_schema.c`](../src/common/settings_schema.c). Changes apply at once.

On the player:

```
discfw list [PREFIX]      # all settings, or those that start with PREFIX
discfw get KEY
discfw set KEY VALUE
discfw reset KEY
discfw cfg KEY            # read the file directly, without the daemon
```

These settings are shown but **do nothing yet**: `time.ntp`, `audio.pause_bt_loss`, `lib.playlist_sort`, `bt.autoreconnect`, `power.<profile>.wifi_idle_min`, `power.<profile>.bt_idle_min`.

## Music and library

- Put music on a microSD card (exFAT or FAT32), with a card reader or in [USB storage mode](#usb-storage-and-usb-dac). The card is mounted read-only at `/media/sd`. The boot screen keeps FiiO's logo with a progress bar under it.
- Formats: FLAC, MP3, MP2, Ogg Vorbis, Opus, WAV, AIFF, AAC, ALAC, APE, WavPack, WMA, TTA, Matroska audio (MKA). PCM from 32 kHz to 384 kHz. Other rates are resampled to 44.1 kHz. No DSD (DSF, DFF), SACD ISO or DTS. M3U files on the card are not shown.
- CUE sheets: a `.cue` file, or a sheet inside a file of 10 minutes or more (FLAC, APE, WavPack and others). In Folders and the Library, the tracks replace the big file. Sheets that are not UTF-8 are read with `lib.cue_charset` ("Auto" picks Western or Cyrillic); changing it reads every `.cue` file again. Also handled: a FILE name with another extension or letter case (`x.wav` in the sheet, `x.flac` on the card), a renamed track file (the only file with the same track number), Windows paths, two sheets for the same files (the one with more accented text is kept), one file per track with the gaps at the end of the previous file, and quotes inside titles. Sheets inside files that were already in the library show after one `discfw library rescan`.
- The library is MPD's database in `/usr/data/discfw/mpd/`. When it is scanned depends on `lib.scan`: when the card changes (default), on every mount, or only by hand. Scans run at low priority and never while the card is out. On the player: `discfw library scan` (new and changed files), `discfw library rescan` (everything), `discfw library reset` (delete the database). MPD rebuilds the database from scratch when its tag list changes (`metadata_to_use` in `mpd-run`), as after an update that adds tags.
- Playback state (queue, position, current folder) survives power-off.

## Wi-Fi

- On the player: Settings → Wi-Fi → Networks. Scan, connect (a keyboard opens for the password), change the password, forget, hidden networks, status details. The password itself is never stored, only the WPA key made from it.
- The status page shows the IP address and the host name `snowsky-disk-XXXX` (the last 4 hex digits of the Wi-Fi MAC address). The player announces itself by mDNS as `snowsky-disk-XXXX.local` with SSH, SFTP and MPD services, and as `_discfw._tcp` with TXT `model` and `version` (the build time): `avahi-browse -rt _discfw._tcp` lists every player on the network. The clock is set by NTP after each DHCP lease.
- From the PC over USB: `scripts/disc-wifi add "SSID"` (asks for the password), `scripts/disc-wifi remove SSID | list | status | on | off`.
- On the player: `discfw wifi status | scan | list | connect ssid=S [pass=P] [hidden=1] | forget ssid=S`.
- Turning Wi-Fi on or off restarts only Wi-Fi.

## SSH and SFTP

- Keys, three ways:
  - `ssh-copy-id -o AddressFamily=inet root@snowsky-disk-XXXX.local`, once the SSH password is set.
  - Copy the public key file (e.g. `id_ed25519.pub`) into a folder `SSH` on the microSD card. The player adds every key it finds there when the card mounts, and skips keys it already has. Keys stay on the card: remove the file to stop it from being added again.
  - `scripts/disc-ssh-key [PUBKEY]` over the USB shell (default: `~/.ssh/id_ed25519.pub`, `id_ecdsa.pub` or `id_rsa.pub`).
- Password: Settings → Wi-Fi → SSH password (setting `net.ssh_password`) allows root password logins. Empty (the default) means keys only. Like the MPD password, it is stored in plain text in `settings`. The USB shell never asks for it.
- `ssh -4 root@snowsky-disk-XXXX.local`. Use `-4` (or `AddressFamily inet`) because the player has no IPv6.
- SFTP works with any client. It starts in `/root`, which links to the card (`sd`) and to the player's settings and state (`discfw`). KDE Dolphin lists the player under Network with kio-zeroconf installed (openSUSE package `kdnssd`). Setting `net.ssh` turns the SSH server off.

## MPD

- MPD listens on TCP port 6600 (setting `net.mpd`, optional password `net.mpd_password`) and on `/run/mpd.sock`. Any MPD client can control the player.
- Volume is MPD's volume, so every client controls it. discsys maps it to the DAC's attenuation with `audio.dac_range` dB of range and `audio.vol_max`. It remembers the volume per output and per Bluetooth device.
- On the player: `mpc -h /run/mpd.sock status`.

## Bluetooth headphones

- On the player: Settings → Bluetooth → Devices. Search, pair (then trust and connect), connect, disconnect, forget.
- Headphone battery: shown in the status bar, on the lock screen and in the device list, with a warning at 20 %. Headphones report it over the hands-free link (HFP), so with `bt.battery` on (default) bluez-alsa also runs as an HFP audio gateway; the player itself never opens a call audio channel. Turn it off for A2DP only.
- Pairing is accepted only within 35 s after you start it on the player.
- Codecs: SBC, AAC (FDK AAC, 220 kbps), aptX, aptX HD, LDAC (libldac, 48 kHz), Opus (bluez-alsa). Each headset uses "Best available" (aptX HD, then aptX, then AAC, then SBC; never LDAC or Opus) unless you pick a codec in its menu (hold it in Devices → Codec); the menu lists what the connected headset supports. A change applies at once: playback pauses for about a second while the link reconfigures, then resumes. The choice is kept per headset (`bt.codec.<MAC>` in `state`), and the headset reconnects with the codec it used last. `bt.sbc_quality`: High (default, 345 kbps), XQ (452 kbps) or XQ+ (551 kbps, not every headset takes it). `bt.ldac_quality`: Adaptive (default: starts at 990 kbps and steps down to 330 kbps or lower while the link struggles), High (990 kbps), Standard (660 kbps) or Mobile (330 kbps). Changing either restarts Bluetooth. When headphones connect, MPD switches to them; when they disconnect, playback pauses, so no sound comes out of the jack by surprise. Paired headphones reconnect by themselves.
- From the PC over USB: `scripts/disc-bt on | off | scan [SECS] | pair MAC | connect MAC | disconnect [MAC] | forget MAC | list | status`.
- On the player: `discfw bt list | scan [SECS] | pair|connect|disconnect|forget MAC | codec MAC auto|SBC|AAC|aptX|aptX-HD|LDAC|Opus`.
- Headphone buttons (AVRCP): play, pause, next and previous track. discsys registers with BlueZ as a media player (`Media1.RegisterPlayer`), so no `uinput` is needed.

## USB storage and USB DAC

Besides Player, the player has two USB modes. It restarts into a mode, either **Once** (any restart or power-off returns to Player) or **Always** (it starts in that mode at every power-on until you leave with "Back to player").

- **Enter:** Settings → System → USB storage… or USB DAC…, or `discfw mode storage|usbdac [once|always]` on the player. Once is stored in `/usr/data/discfw/mode.next` and Always in `mode.default`; `discfw mode player` clears both.
- **USB storage:** the computer sees the whole microSD card as a removable drive, read-write, next to the serial shell. Nothing plays meanwhile. The player returns to Player with "Back to player" (eject on the computer first) and, in Once mode, also when the computer ejects the drive or the cable is unplugged. Then it scans the library (`lib.scan_after_usb`, on by default).
- **USB DAC:** a USB Audio Class 2 sound card "discfw USB DAC": stereo, 32-bit, 32–384 kHz. The player measures the rate from the incoming audio. The volume keys and the slider on its screen set the DAC volume; the computer's volume scales the signal. Output goes to the DAC, or to S/PDIF with `audio.spdif` (352.8 and 384 kHz are halved for S/PDIF). Clock drift between the computer and the player is absorbed by dropping or repeating single samples, at most 500 ppm. There is no USB serial shell in this mode (the kernel allows UAC2 only as the sole USB function), so use SSH. Leave with "Back to player". No DSD.
- While USB power is present, these modes never power off when idle.

## Battery and power

- The battery indicator is at the top of the screen. More details: Settings → Battery.
- Charge limit `battery.limit` (50–100 %). While the player stays plugged in, charging starts again when the charge falls by `battery.resume_drop` %. While plugged in with a limit set, the ⚡ button in the pull-down charges to 100 % once; the limit is back on after unplugging (`discfw charge full|limit`). `battery.current`: normal (1.3 A) or reduced (0.6 A). `battery.temp_max`: stop charging above this battery temperature (0 = off). How it works: [STOCK_KERNEL.md](STOCK_KERNEL.md#charger-sgm41513).
- Low battery: a warning at `power.lowbat_warn` %, then a 30 s countdown and power-off at `power.lowbat_off` % or below `power.lowbat_mv`.
- Power profiles: `power.battery` and `power.charger` pick saver, balanced, performance or custom (`power.<profile>.*`: dim and off timeouts, idle power-off, animations).
- Standby is a clean power-off. The next start restores the queue, position, folder and screen.
- Sleep timer: `discfw sleep MIN` on the player; `play.sleep_action` chooses pause or power-off.
- On the player: `discctl battery` prints `cap mv ma temp limit skip state vbus stage cycles health typec ichg`. States: `battery`, `charging`, `full`, `held` (stopped at the limit), `hot`, `idle`.

## DAC

On the player, `discctl` talks to `discd`:

```
discctl status | rate HZ | mute | unmute | release | vol 0..255|+|- | volpct 0..100 | off | reload | watch | battery | charge full|limit
```

`vol` is attenuation in 0.5 dB steps. `release` mutes after 500 ms unless a new stream unmutes first. `audio.balance`, `audio.filter` and `audio.dre` use the stock driver's ioctls (applied only after you change them from the default). `audio.dac_idle_off` powers the DAC down after that many seconds of idle (experimental).

Unplugging the last headphone plug (3.5 mm or 4.4 mm) pauses playback (`audio.pause_jack_out`, on by default); plugging it back in does not resume. It applies to the jack output only, not to Bluetooth. `discctl status` shows `jack=1` while any plug is in, and `jack35`/`jack44` per jack.

ALSA test: `aplay -D disc FILE.wav`, `speaker-test -D disc -c 2 -r 44100 -F S32_LE`.

**S/PDIF:** `audio.spdif` sends coaxial S/PDIF out of the 3.5 mm jack instead of analog audio; connect it to an external DAC with a 3.5 mm to RCA coax cable. The internal DAC is powered down meanwhile, so the 4.4 mm jack is silent too. Unplug headphones first. Output is 24-bit, 44.1–192 kHz (MPD resamples higher rates), at a fixed level: volume does not change it. Changing the setting restarts MPD.

## Equalizer

Settings → Audio → Equalizer.

- **Per output:** Headphones, S/PDIF and Bluetooth each get a preset or Off. With "Remember per headset" (`eq.bt_per_device`, on by default) the connected headset gets its own row; its choice is stored by the headset's name and used whenever it connects. "Bluetooth default" covers headsets without their own choice. USB DAC mode uses the Headphones or S/PDIF preset; set it to Off for bit-perfect output.
- **AutoEQ presets:** download the "Parametric EQ" file for your headphones from [autoeq.app](https://autoeq.app/) (or the AutoEq repository) and copy it to the `EQ` folder on the card, directly or one folder deep (the layout of AutoEQ downloads). Any EqualizerAPO-style `ParametricEQ.txt` works: `Preamp:` plus `Filter N: ON PK|LSC|HSC|LPQ|HPQ Fc … Hz Gain … dB Q …`. `GraphicEQ.txt` files are skipped. The `EQ` folder is hidden in Folders.
- **My presets:** "Customize…" on an AutoEQ preset makes an editable copy; "New preset" starts flat. A preset is the parametric filters (up to 20) plus a 10-band graphic EQ on top (31.5 Hz–16 kHz, ±12 dB; shelves at both ends). So you can keep the AutoEQ correction and still add your own bass or treble. Hold a preset to rename, duplicate or delete it.
- **Editing:** the graphic editor scrolls sideways; tap + or −, hold to repeat (it speeds up). "Parametric" lists the filters: tap one to edit type, frequency, gain, Q, on/off (tap the type or On to switch them); hold it to switch it off, duplicate or delete it. The curve shows the total response (the dim line is the parametric part alone). Changes are heard at once while playing.
- **Preamp:** Auto (default) lowers the level by the curve's highest boost, so the EQ never clips. + or − switches to a manual preamp (samples that would clip are limited); tap its value to go back to Auto.
- Presets are stored in `/usr/data/discfw/eq/NAME.txt` in the same EqualizerAPO format, so they also load in mpz or EqualizerAPO. The EQ runs inside ALSA (`disc_eq` plugin, double-precision biquads), for every player: MPD, the USB DAC bridge, `aplay`.

## Other commands on the player

```
discfw state | watch
discfw screen on|off|lock|unlock|toggle
discfw key KEY [short|double|long]      # act as if a button was pressed
discfw vol PCT|+N|-N
discfw toast TEXT
discfw poweroff | reboot
discfw mode player|storage|usbdac       # restart into a mode
discfw ui state | dump [top] | tap X Y | hold X Y [MS] | swipe X1 Y1 X2 Y2 [MS] | back | home | goto SCREEN | folder PATH | shot PATH
```

`discfw ui` talks to the UI's debug socket `/run/discui.sock` (`shot` saves a PNG). From the PC, `scripts/disc-shot FILE.png` takes a screenshot.

- **Time zone:** `time.zone` (list in `/usr/share/discfw/zones.tsv`). The clock is set by NTP and kept by the RTC while the player is off. It shows `?` until NTP has set it once; the RTC stops while the player is in mask-ROM mode (flashing) and resets after a 6 s Power hold, so after either it falls back to the last known time (the saved `clock`, at least the image's build time) and shows `?` until the next sync. `/usr/data/discfw/clock.log` shows which case applied at each boot.
- **Logs:** `logread` (a 256 KB ring in RAM). When programs keep crashing, the log and kernel messages of the first burst in a boot are saved to `/usr/data/discfw/crash.log`.
- **State on the data partition** (`/usr/data/discfw/`, UBIFS, mounted `sync`; FiiO's files there stay untouched): `settings`, `wifi/`, `bluetooth/` (pairings), `bluealsa/`, `ssh/` (host keys, `root/authorized_keys`), `mpd/` (database, state, playlists), `hostname`, `clock` (last known time: saved at shutdown, after each NTP sync and every 10 minutes), `clock.log` (the clock decision of the last 20 boots), `clock.rtc` (the RTC holds network time), `TZ`, `mode.next` (the mode for the next boot, used once), `mode.default` (the mode at every boot), `boot/` (one-time test boot, see [DEVELOPMENT.md](DEVELOPMENT.md#test-without-flashing)). If the partition does not mount, a RAM disk is used instead and nothing is formatted.
