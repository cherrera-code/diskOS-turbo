# Using discfw

The UI, buttons, settings, network, Bluetooth and command-line tools. "On the player" commands run in the player's shell (`scripts/disc-sh` over USB, or SSH). `scripts/...` commands run on the PC, in this repository, with the player on USB.

## UI

- **Screens:** Home, Folders, Now playing, Queue, Playlists, Library, Settings.
- **Home layout:** `ui.home_layout` sets the layout of the Home screen: grid (default), ring, dial, pills or wheel.
- **Back:** swipe right from the left edge. Works on every screen except the lock screen, also in menus and dialogs. A bulge shows how far you are.
- **Shade:** pull down from the top edge. It has the current song (tap it for Now playing), player controls, volume, brightness, Wi-Fi and Bluetooth toggles, Home and Settings. Hold the Wi-Fi or Bluetooth toggle to open its settings.
- **Lock screen:** shows when the screen wakes (`lock.*` settings). Swipe up to unlock.
- **Long names** scroll by themselves (`ui.marquee`: all, only the playing item, off). Hold a row and drag sideways to scroll its name by hand.
- **Playing song:** tap it in any list (Folders, Library, Queue, playlists) to open Now playing. It keeps playing where it is; a paused song resumes.
- **Now playing:** hold the cover and turn it to seek (one turn = 1 minute). Cover style (`ui.cover_mode`): none, static, rotating or vinyl. ≡ opens the menu.
- **Cover and lyrics:** tap the cover to see it full screen. If the song has [lyrics](#lyrics), swipe left for them (or tap the dots); the view remembers the last page. Synced lyrics follow playback; drag to read ahead (following resumes after 4 s) and hold a line to jump there. `ui.lyrics_awake` (off by default) keeps the screen on while lyrics show and a song plays; the power button still turns the screen off. Tap or swipe back to close. "Lyrics" in the ≡ menu opens the lyrics page directly; "Song info" shows where they came from.
- **Screen rotation:** `ui.rotation` turns the picture and touch by 0°, 90°, 180° or 270°, like stock. The boot logo and the buttons do not turn.
- **Accent color:** `ui.accent` (teal, cyan, blue, purple, pink, red, orange, amber, green). Changing it or `ui.font` restarts the UI.
- If the UI crashes twice in 10 s, it starts in safe mode.

### Folders

- A letter strip on the side scrolls fast. Each folder remembers its scroll position.
- Hold a row for its menu: play, shuffle (starts at a random song), add to queue, create playlist, add to playlist.
- Folders not yet in the library play at once. They are scanned in the background.
- `play.recursive`: subfolders play after the folder's own songs, in screen order.
- `play.through_folders` (on by default): with the Sequential or "Sequential, no loop" order, the next folder is queued while the last song of a folder plays. The played folder leaves the queue. At the end of the card, Sequential starts again from the first folder; "Sequential, no loop" stops.

### Library

- Sections: Search, Artists (tag from `lib.artist_tag`), Albums, Songs (all, by title), Genres, Composers, Years, Recently added, Hi-res (above 48 kHz, or 24/32-bit). Scan for changes shows the song count or the scan progress.
- An album = album name + album artist (or artist, if there is no album artist).
- Search looks in artist, album and title. It ignores case for Latin letters only.
- Recently added uses MPD's "added" time, so after a full scan or reset it is in scan order.
- Hold a row, or tap the title, for its menu: play, shuffle, add to queue, add to playlist, open folder. Hold Songs, Recently added or Hi-res to act on all their songs.

### Queue and playlists

- Playlists are MPD stored playlists, each with its own play order.
- The queue holds up to 65,536 songs.
- The Queue and playlists load 100 songs at a time while you scroll, so even a whole-library queue opens at once. Album or folder headers (`pl.group`) show for lists up to 2,000 songs. Sort works up to 5,000.
- A playlist created from a folder (Create playlist, or Add to playlist → New playlist) keeps the folder order, or with `lib.playlist_sort` = Tags is sorted by folder, disc and track number (up to 5,000 songs). Playlists from the Library are always in album, disc and track order.

## Buttons

Defaults:

| Button | Press | Double press | Hold |
|---|---|---|---|
| Play | play / pause | next track | previous track |
| Volume + | volume up | next track | volume up, repeating |
| Volume − | volume down | previous track | volume down, repeating |
| Power | screen off / on | — | power off (after release) |

Each button, press type and screen state is a setting: `keys.<play|volup|voldown|power>.<short|double|long>.<on|off>` (`on` = screen on). Power has no `long` setting: holding it for `keys.power_long_ms` (1.5–4 s) always powers off. Timing: `keys.double_ms`, `keys.long_ms`, `keys.repeat_ms`. On the player, `discfw list keys.` lists them.

## Settings

Settings are stored in `/usr/data/discfw/settings` (`key=value`, only values that differ from the default). Full list with ranges and choices: [`src/common/settings_schema.c`](../src/common/settings_schema.c). Changes apply at once.

On the player:

```
discfw list [PREFIX]      # all settings, or those that start with PREFIX
discfw get KEY
discfw set KEY VALUE
discfw reset KEY
discfw cfg KEY            # read the file directly, without the daemon
```

Settings → About: the build time and git commit (also in `/etc/discfw-release` and `/etc/os-release`), the source link (tap for a QR code), the license, the kernel, host name, IP, Wi-Fi MAC and Bluetooth address, uptime, free memory and storage, the FiiO parts discfw uses with their licenses, and every open-source package in the image with its version and license.

## Music and library

- Put music on a microSD card (exFAT or FAT32), with a card reader or in [USB storage mode](#modes). The player mounts it read-only at `/media/sd`.
- Formats: see [README](../README.md#formats). PCM from 32 kHz to 384 kHz; other rates are resampled to 44.1 kHz. M3U files on the card are not shown.
- The library is MPD's database in `/usr/data/discfw/mpd/`. `lib.scan` sets when it scans: when the card changes (default), on every mount, or only by hand. Scans run at low priority and never while the card is out.
- On the player: `discfw library scan` (new and changed files), `discfw library rescan` (everything), `discfw library reset` (delete the database).
- After an update that adds tags (`metadata_to_use` in `mpd-run`), MPD rebuilds the database once.
- The queue, position and current folder survive power-off.

### CUE sheets

- A `.cue` file, or a sheet inside a music file of 10 minutes or more. The tracks replace the big file in Folders and the Library.
- Sheets that are not UTF-8 are read with `lib.cue_charset` ("Auto" picks Western or Cyrillic).
- Common sheet errors are handled: wrong extension or letter case in FILE (`x.wav` for `x.flac`), renamed files, Windows paths, quotes in titles, "gaps appended" sheets.
- Embedded sheets in files that were already in the library show after one `discfw library rescan`.

### Lyrics

Lyrics are read from the card only (no internet). Synced lyrics win over plain text; within each, a file next to the song wins over tags.

- **Files:** `.lrc`, `.txt`, `.rtf`, `.htm`. Named like the song file (`01 - Song.lrc`) or after the title (`Song.txt`, `03. Song.rtf`, `Artist - Song.lrc`, `Song - Album.txt`), in the song's folder, in a `Lyrics`, `Text`, `LRC` or `Тексты` subfolder (also one level deeper, e.g. `Scans/Lyrics`), or in a parallel tree (`Album/Sound/CD1/03-Song.mp3` ↔ `Album/Text/CD1/03-Song.rtf`; `Songs/trck0107.mp3` ↔ `Text/Book0107.rtf`). Also `<card>/Lyrics/Artist - Song.lrc` and `<card>/Lyrics/Artist/Song.lrc`.
- **Album documents:** a file with all songs (`Lyrics.txt`, `BAND LYRICS - Album.txt`, `Тексты.txt`, `lyrics.htm`, or a file named like the album) is cut at the song's heading (`3. Song` or the title on its own line).
- **Tags:** ID3v2.2–2.4 (`USLT`, synced `SYLT`, `TXXX` LYRICS/UNSYNCEDLYRICS), Vorbis comments in FLAC, Ogg, Opus (`LYRICS`, `UNSYNCEDLYRICS`), MP4 `©lyr`, APEv2 `Lyrics`, Lyrics3, WMA `WM/Lyrics`, Matroska `LYRICS`, ID3 in WAV and AIFF. CUE images: per-track `CUE_TRACKnn_LYRICS`, or the image's own synced lyrics cut to the track.
- **LRC:** `[mm:ss.xx]` stamps (several per line, `[offset:]`, word stamps), lines with the same stamp shown together (translations). Credits and "pure music" placeholders are dropped.
- **Encodings:** UTF-8/16/32 with or without BOM, and legacy code pages detected from the text: Windows Cyrillic, KOI8-R/U, DOS 866, ISO-8859-5, Western (Windows, DOS 850), Central European, Greek, Turkish, Baltic, Shift-JIS/EUC-JP, GBK/GB18030, Big5, Korean. RTF and HTML files use their declared code pages. If a file comes out garbled, set `lyrics.charset` (Settings → Library → Lyrics encoding); it also offers Mac, DOS 437, Hebrew and Arabic.
- Chinese, Japanese and Korean use the Droid Sans Fallback font; Arabic and Hebrew are shaped and shown right to left.

## Wi-Fi

- On the player: Settings → Wi-Fi → Networks. Scan, connect (a keyboard opens for the password), change the password, forget, hidden networks, status. The password itself is never stored, only the WPA key made from it.
- The status page shows the IP address and the host name `snowsky-disk-XXXX` (XXXX = the last 4 hex digits of the Wi-Fi MAC address).
- mDNS announces `snowsky-disk-XXXX.local` with SSH, SFTP and MPD services, and `_discfw._tcp` with TXT `model` and `version` (the build time). `avahi-browse -rt _discfw._tcp` lists every player on the network.
- NTP sets the clock after each DHCP lease (`time.ntp`, on by default).
- From the PC over USB: `scripts/disc-wifi add "SSID"` (asks for the password), `scripts/disc-wifi remove SSID | list | status | on | off`.
- On the player: `discfw wifi status | scan | list | connect ssid=S [pass=P] [hidden=1] | forget ssid=S`.

## SSH and SFTP

- `ssh -4 root@snowsky-disk-XXXX.local`. The player has no IPv6, so use `-4` (or `AddressFamily inet`).
- Password: Settings → Wi-Fi → SSH password (`net.ssh_password`) allows root password logins. Empty (default) means keys only. Like the MPD password, it is stored as plain text in `settings`. The USB shell never asks for it.
- Keys, three ways:
  - `ssh-copy-id -o AddressFamily=inet root@snowsky-disk-XXXX.local`, once the SSH password is set.
  - Put the public key file (e.g. `id_ed25519.pub`) into a folder `SSH` on the card. When the card mounts, the player adds every new key from there. Remove the file to stop adding it.
  - `scripts/disc-ssh-key [PUBKEY]` over USB (default: `~/.ssh/id_ed25519.pub`, `id_ecdsa.pub` or `id_rsa.pub`).
- SFTP starts in `/root`, with links to the card (`sd`) and to the settings and state (`discfw`). KDE Dolphin shows the player under Network with kio-zeroconf (openSUSE package `kdnssd`).
- `net.ssh` turns the SSH server off.

## MPD

- MPD listens on TCP port 6600 (`net.mpd`, optional password `net.mpd_password`) and on `/run/mpd.sock`. Any MPD client can control the player.
- The volume is MPD's volume, so every client controls it. `audio.dac_range` (dB) and `audio.vol_max` map it to the DAC. The volume is kept per output, per Bluetooth device and per USB DAC. With Bluetooth absolute volume or a USB DAC's own volume control, MPD's volume stays at 100 % (see below).
- On the player: `mpc -h /run/mpd.sock status`.

## Bluetooth headphones

- On the player: Settings → Bluetooth → Devices. Search, pair, connect, disconnect, forget. Pairing also trusts and connects.
- Pairing works only in the 35 s after you start it on the player.
- When headphones connect, MPD switches to them (not while a [USB DAC](#external-usb-dac) is connected). When they disconnect, playback pauses, so no sound comes from the jack unexpectedly (`audio.pause_bt_loss`; off: playback goes on through the DAC).
- `bt.autoreconnect` (on by default): at Bluetooth start the player connects the first paired headphones that are on, BlueZ reconnects after a lost link, and discsys reconnects after a bluetoothd restart. Off: the player never connects by itself, but headphones can still connect to it. Changing it restarts bluetoothd, which drops the connection.
- Headphone battery: in the status bar, on the lock screen and in the device list, with a warning at 20 %. Headphones send it over the hands-free link (HFP), so `bt.battery` (on by default) also opens an HFP link, never call audio. Turn it off for A2DP only.
- Headphone buttons (AVRCP): play, pause, next and previous track.
- **Absolute volume** (`bt.abs_volume`, off by default): the volume goes to the headphones' own amplifier over AVRCP (0–127) instead of scaling the audio, and the headphones' volume buttons move the player's volume. It starts about 3 s after connecting, once the headphones report their volume. Turning it on can make the sound louder at the same percentage (the software attenuation goes away), so lower the volume first. MPD's Bluetooth volume then stays at 100 %, so other MPD clients show 100; a volume they set still reaches the headphones. Headphones without it fall back to software volume ("no absolute volume" toast). Turning the setting off sets the headphones to full and returns to software volume. Devices → Details shows the state; on the player: `discfw bt absvol`.

### Codecs

Default is "Best available": aptX HD, then aptX, then AAC, then SBC (never LDAC or Opus). To pick another, hold the headset in Devices → Codec. The menu lists what it supports. Playback pauses for about a second while the codec changes. Each headset keeps its codec (`bt.codec.<MAC>` in `state`). The link runs at 48 kHz stereo; MPD resamples other rates, so tracks at different rates play without a gap.

| Codec | Quality |
|---|---|
| SBC | `bt.sbc_quality`: High (default, 345 kbps), XQ (452 kbps), XQ+ (551 kbps, not every headset takes it) |
| AAC | FDK AAC, 220 kbps |
| aptX, aptX HD | |
| LDAC | 48 kHz. `bt.ldac_quality`: Adaptive (default: 990 kbps, steps down to 330 kbps or lower when the link is weak), High (990 kbps), Standard (660 kbps), Mobile (330 kbps) |
| Opus | |

Changing `bt.sbc_quality` or `bt.ldac_quality` restarts Bluetooth.

### Commands

- From the PC over USB: `scripts/disc-bt on | off | scan [SECS] | pair MAC | connect MAC | disconnect [MAC] | forget MAC | list | status`.
- On the player: `discfw bt list | scan [SECS] | pair|connect|disconnect|forget MAC | codec MAC auto|SBC|AAC|aptX|aptX-HD|LDAC|Opus`.

## Modes

Besides Player, there are four modes: USB storage, USB DAC, Bluetooth receiver and AirPlay receiver. The player restarts into a mode:

- **Once:** any restart or power-off returns to Player.
- **Always:** it starts in that mode at every power-on, until you leave with "Back to player".

Enter: Settings → System → USB storage…, USB DAC…, Bluetooth receiver… or AirPlay receiver…, or `discfw mode storage|usbdac|btrx|airplay [once|always]` on the player. `discfw mode player` goes back.

- **USB storage:** the PC sees the whole microSD card as a removable drive, read-write. The USB shell stays. Nothing plays. To leave, eject on the PC, then tap "Back to player". In Once mode it also leaves when the PC ejects the drive or the cable is unplugged. Then it scans the library (`lib.scan_after_usb`, on by default).
- **USB DAC:** a USB Audio Class 2 sound card "discfw USB DAC": stereo, 32-bit, 32–384 kHz, no DSD. The volume keys and the slider on the screen set the DAC volume. The PC's volume scales the signal. Output goes to the DAC, or to S/PDIF with `audio.spdif` (352.8 and 384 kHz are halved for S/PDIF). There is no USB shell in this mode, so use SSH. Leave with "Back to player".
- **Bluetooth receiver:** a phone plays through the player, like Bluetooth headphones. Codecs: SBC, AAC, aptX, aptX HD (no LDAC). Bluetooth is on in this mode whatever `bt.enabled` says.
  - Pairing: with no phone paired yet, the player is visible for 3 minutes after the start; otherwise tap "Pair a phone". Pick the player's name on the phone. Paired phones connect without that.
  - The screen shows the phone, codec, sample rate and the song from the phone, with previous, play/pause and next. The Play button and its double press and hold do the same.
  - Volume: the DAC sets it, once. The phone's volume (absolute volume) and the player's keys and slider move the same level (`vol.btrx` in `state`).
  - A second phone that connects replaces the first; headphones that try to connect are disconnected.
  - Output goes to the DAC with the active jack's Headphones EQ preset, or to S/PDIF with `audio.spdif` (then at the phone's volume). Unplugging the headphones pauses the phone (`audio.pause_jack_out`). The sleep timer pauses the phone.
  - It never powers off while a phone is connected. The USB shell stays.
  - On the player: `discfw bt visible on|off`.
- **AirPlay receiver:** a Mac, iPhone or iPad on the same Wi-Fi plays through the player, as to any AirPlay 2 speaker ([below](#airplay-receiver)).
- While on USB power, these modes never power off when idle.

### AirPlay receiver

- Needs a saved Wi-Fi network (the mode has no settings screens). Wi-Fi is on and Bluetooth off in this mode, whatever `wifi.enabled` and `bt.enabled` say.
- The player shows up as "Snowsky Disc XXXX" (the end of its Wi-Fi MAC address); `net.airplay_name` (Settings → Wi-Fi → AirPlay name) changes it. AirPlay 1 senders work too, such as PipeWire's RAOP sink on Linux (`pactl load-module module-raop-discover`). No password.
- The screen shows the name, the sender, the song (from apps that send it, such as Music) and the Wi-Fi network.
- Volume: two separate levels, as on any AirPlay speaker. The player's keys and slider set the headphone level (`vol.airplay` in `state`). The sender's slider turns the sound down from there (full slider = the player's level, half ≈ −10 dB) and never moves the player's volume. Kept as `vol.airplay` in `state`.
- Playback is controlled on the sender: AirPlay 2 gives the receiver no remote control, so the player's play, next and previous show a hint. The sleep timer ends the session.
- Output goes to the DAC with the active jack's Headphones EQ preset, or to S/PDIF with `audio.spdif`. 44.1 kHz, as AirPlay sends it.
- It powers off when idle only while no sender plays. The USB shell stays.
- On the player: `discfw airplay` shows the state.

Try it from a Mac (no Mac or AirPlay experience needed):

1. Same network: the Mac and the player on the same Wi-Fi router, not a guest network (those often hide devices from each other). On the Mac, use Wi-Fi only: unplug any Ethernet adapter.
2. On the player: Settings → System → AirPlay receiver… → Once. It restarts and shows "Waiting for a Mac or iPhone".
3. Optional check on the Mac: open Terminal (⌘ Space, type `Terminal`, Enter) and run `dns-sd -B _airplay._tcp local.`; a line with "Snowsky Disc XXXX" appears. Ctrl+C stops it. From a Linux PC: `avahi-browse -rt _airplay._tcp`.
4. Whole Mac sound: click the Control Center icon (two small switches, top right of the screen), then the arrow or AirPlay icon next to Sound, then "Snowsky Disc XXXX". Or Apple menu  → System Settings → Sound → Output. Play anything (a video in Safari): sound comes from the player about 2 s late; that delay is normal for this kind of AirPlay stream. The Mac's volume keys (F11, F12) turn the sound down from the player's level; set the headphone level with the player's keys. Back: Control Center → Sound → the Mac's own speakers.
5. Music app: play a song, click the AirPlay button in the Music window's toolbar (a triangle under curved lines), tick "Snowsky Disc XXXX". The song title shows on the player. Tick the Mac's speakers too to play on both in sync.
6. iPhone: Control Center → AirPlay icon on the music card → "Snowsky Disc XXXX".
7. Not in the list: check both are on the same network (`ip addr show wlan0` on the player) and `logread | grep -E 'avahi|nqptp|shairport'` on the player. "Unable to connect": turn off the Mac's firewall for a test (System Settings → Network → Firewall). Music doesn't list it but Control Center does: System Settings → Privacy & Security → Local Network, allow Music.

On the player, `/usr/libexec/discfw-test/airplaytest.sh` (over SSH) walks through the same steps and checks each one.

## Battery and power

- The battery indicator is at the top of the screen. Details: Settings → Battery.
- Charge limit `battery.limit` (50–100 %). While plugged in, charging starts again when the charge falls by `battery.resume_drop` %.
- With a limit set, the ⚡ button in the shade charges to 100 % once. The limit is back after you unplug (`discfw charge full|limit`).
- `battery.current`: normal (1.3 A) or reduced (0.6 A). `battery.temp_max`: stop charging above this battery temperature (0 = off). How it works: [STOCK_KERNEL.md](STOCK_KERNEL.md#charger-sgm41513).
- Low battery: a warning at `power.lowbat_warn` %. At `power.lowbat_off` % or below `power.lowbat_mv`, a 30 s countdown, then power-off.
- Power profiles: `power.battery` and `power.charger` pick saver, balanced, performance or custom (`power.<profile>.*`: dim and off timeouts, idle power-off, Wi-Fi and Bluetooth off when unused, DAC power-down, animations). `dac_off_s` powers the DAC down after that many seconds without a DAC stream (Saver 60, others 0 = never); the first track after it starts ~1.3 s late, the time a full DAC init takes.
- `wifi_idle_min` / `bt_idle_min` (0 = never) turn Wi-Fi or Bluetooth off, like the shade toggle, after that many minutes unused (Player mode only). Wi-Fi is in use while an SSH, SFTP or MPD (with `net.mpd`) client is connected or its settings screen is open; Bluetooth while headphones are connected, a search or pairing runs, or its settings screen is open. A toast says when it happens; turn it on again in the shade.
- While the screen is off, the display engine stops too (3–4 mA less).
- Standby is a clean power-off. The next start restores the queue, position, folder and screen.
- Sleep timer: `discfw sleep MIN` on the player. `play.sleep_action` picks pause or power-off.
- On the player: `discctl battery` prints `cap mv ma temp limit skip state vbus stage cycles health typec ichg`. States: `battery`, `charging`, `full`, `held` (stopped at the limit), `hot`, `idle`.

## DAC and outputs

- Unplugging the last headphone plug (3.5 mm or 4.4 mm) pauses playback (`audio.pause_jack_out`, on by default). Plugging it in again does not resume. Bluetooth is not affected.
- `audio.balance`, `audio.filter`, `audio.dre`: DAC balance, digital filter and DRE. Switching output to Bluetooth or a USB DAC powers the internal DAC down at once.
- **S/PDIF:** `audio.spdif` sends coaxial S/PDIF out of the 3.5 mm jack instead of analog audio. Use a 3.5 mm to RCA coax cable to an external DAC. Unplug headphones first. The internal DAC is off, so the 4.4 mm jack is silent too. Output is 24-bit, 44.1–192 kHz (MPD resamples higher rates), at a fixed level: the volume does not change it. Changing the setting restarts MPD.
- On the player, `discctl` talks to `discd`:

```
discctl status | rate HZ | mute | unmute | release | vol 0..255|+|- | volpct 0..100 | off | reload | watch | battery | charge full|limit | usbdac | usbvol 0..100
```

- `discctl status` shows `jack=1` while any plug is in, `jack35`/`jack44` per jack, and `jack44mv`, the 4.4 mm detect voltage (about 1240 empty, 1660 with a plug). `vol` is attenuation in 0.5 dB steps.

## External USB DAC

Plug a USB DAC (USB Audio Class 1 or 2, for example a USB-C dongle) into the USB-C port in Player mode. Not to be confused with [USB DAC mode](#modes), where the player is the DAC for a PC.

- One or two seconds after it is plugged in, playback moves to it ("USB DAC: NAME" toast), and goes on if it was playing. Priority: USB DAC, then Bluetooth headphones, then the internal DAC.
- Unplugging it pauses playback (`audio.pause_usb_loss`, on by default). Off: playback goes on through Bluetooth or the internal DAC.
- Volume: the player's volume sets the DAC's own volume control, with the internal DAC's curve (`audio.vol_max`, `audio.dac_range`) and `audio.balance`; MPD's volume stays at 100 %. A DAC without a volume control in dB (at least 30 dB range) gets MPD's software volume ("software volume" in the toast). Each DAC keeps its own level (`vol.usb.<VID:PID>` in `state`).
- MPD sends every file at its own rate and format if the DAC takes it. 16-bit files arrive as 24-bit (the same samples), since MPD's software volume stays in the chain.
- The player powers the DAC from its battery and does not charge while it is connected. With a FiiO KA5: about 250 mA idle and 340 mA playing, against about 100 mA without it.
- There is no USB serial shell while the DAC is connected; use SSH. After unplugging, a PC works as before (shell, charging).
- A device that is not a sound card (or no sound card within 10 s) is refused: "USB device not supported", and the port stays off until it is unplugged.
- Buttons on the DAC or its cable (standard USB media keys) control the player, also with the screen off. Volume moves by `audio.vol_step` and repeats while held (after `keys.long_ms`, every `keys.repeat_ms`). Play/pause: press twice for the next track, three times for the previous one (`keys.double_ms`). Next and previous as labeled; stop and mute pause (mute again resumes). A DAC that handles its volume buttons itself sends nothing.
- EQ: the "USB DAC" row (`eq.usb`), see [Equalizer](#equalizer).
- On the player: `discfw usb` (state, name, hardware volume), `discctl usbdac` (also the card and its volume control).
- ALSA test: `aplay -D disc FILE.wav`, `speaker-test -D disc -c 2 -r 44100 -F S32_LE`.

## Equalizer

Settings → Audio → Equalizer.

- **Per output:** Headphones 3.5 mm, Headphones 4.4 mm, S/PDIF, USB DAC and Bluetooth each get a preset or Off (`eq.jack35`, `eq.jack44`, `eq.spdif`, `eq.usb`, `eq.bt`). Both jacks play the same signal, so one jack's preset applies at a time: the jack plugged in last, or the only one plugged in. It stays when both are unplugged and is kept across reboots; `discfw jack` shows it. With "Remember per headset" (`eq.bt_per_device`, on by default), the connected headset gets its own row. Its choice is stored by the headset's name and used whenever it connects. "Bluetooth default" covers headsets without their own choice. USB DAC mode uses the active jack's Headphones preset or the S/PDIF preset; set it to Off for bit-perfect output.
- **AutoEQ presets:** download the "Parametric EQ" file for your headphones from [autoeq.app](https://autoeq.app/) (or the AutoEq repository). Copy it to the `EQ` folder on the card, directly or one folder deep (the layout of AutoEQ downloads). Any EqualizerAPO `ParametricEQ.txt` works: `Preamp:` plus `Filter N: ON PK|LSC|HSC|LPQ|HPQ Fc … Hz Gain … dB Q …`. `GraphicEQ.txt` files are skipped. Folders hides the `EQ` folder.
- **My presets:** "Customize…" on an AutoEQ preset makes a copy you can edit. "New preset" starts flat. A preset has up to 20 parametric filters plus a 10-band graphic EQ on top (31.5 Hz–16 kHz, ±12 dB). So you can keep the AutoEQ correction and add your own bass or treble. Hold a preset to rename, duplicate or delete it.
- **Editing:** tap + or −, hold to repeat. "Parametric" lists the filters: tap one to edit it, hold it to switch it off, duplicate or delete it. The curve shows the total response. The dim line is the parametric part alone. You hear changes at once.
- **Preamp:** Auto (default) lowers the level by the highest boost of the curve, so the EQ never clips. + or − switches to a manual preamp (samples that would clip are limited). Tap its value to go back to Auto.
- Presets are stored in `/usr/data/discfw/eq/NAME.txt` in EqualizerAPO format, so mpz and EqualizerAPO load them too. The EQ runs inside ALSA, so it works for every player: MPD, USB DAC mode, `aplay`.

## Other commands on the player

```
discfw state | watch
discfw screen on|off|lock|unlock|toggle
discfw key KEY [short|double|long]      # act as if a button was pressed
discfw vol PCT|+N|-N
discfw toast TEXT
discfw poweroff | reboot
discfw ui state | dump [top] | tap X Y | hold X Y [MS] | swipe X1 Y1 X2 Y2 [MS] | back | home | goto SCREEN | folder PATH | shot PATH
```

`discfw mode`: see [Modes](#modes). `discfw ui` talks to the UI's debug socket `/run/discui.sock` (`shot` saves a PNG). From the PC, `scripts/disc-shot FILE.png` takes a screenshot.

## Time

- Time zone: `time.zone` (list in `/usr/share/discfw/zones.tsv`).
- NTP sets the clock (`time.ntp`). The RTC keeps it while the player is off.
- Set it by hand: Settings → Time → Set date and time… (local time; on the player `discfw time set EPOCH`). It goes to the RTC and counts as set, so no `?`. The earliest time is the image's build time; a connected Wi-Fi with NTP on corrects it at the next lease.
- The RTC stops in mask-ROM mode and resets after a 6 s Power hold. Then the player uses the last saved time (at least the image's build time) and shows `?` until the next NTP sync. `clock.log` shows which time each boot used.

## Logs and state

- `logread`: the system log, a 256 KB ring in RAM.
- `crash.log`: when programs keep crashing, the log and kernel messages of the first such burst in a boot.

State lives in `/usr/data/discfw/` (UBIFS, mounted `sync`; FiiO's files there stay untouched). If the partition does not mount, a RAM disk is used and nothing is formatted.

| Path | Content |
|---|---|
| `settings` | settings |
| `state` | discsys state: volume per output and headset, codec per headset, … |
| `wifi/` | Wi-Fi networks |
| `bluetooth/`, `bluealsa/` | pairings, bluez-alsa state |
| `ssh/` | host keys, `root/authorized_keys` |
| `mpd/` | library database, playback state, playlists |
| `eq/` | your EQ presets |
| `hostname`, `TZ` | host name, time zone |
| `clock` | last known time: saved at shutdown, after each NTP sync and every 10 minutes |
| `clock.log` | the clock decision of the last 20 boots |
| `clock.rtc` | present when the RTC holds network time |
| `mode.next`, `mode.default` | USB mode for the next boot (used once) or for every boot |
| `boot/` | one-time test boot ([DEVELOPMENT.md](DEVELOPMENT.md#test-without-flashing)) |
