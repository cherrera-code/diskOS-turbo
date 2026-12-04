# diskOS-turbo — Milestone 1 Specification

**Canonical Ref:** `[REF:DOC_DISKOS_TURBO]` v1.1 | **Base:** `olegantonyan/discfw` (`88eea8f`)  
**Target:** FiiO Snowsky DISC (Ingenic X2000 MIPS32r5 NaN2008/FP64, 360×360 round IPS, 2× CS43131 DAC, 128 MiB RAM)  
**Device:** `snowsky-disk-fa08.local` (V2.57 NAND base verified) | **Build:** `bastion` Buildroot Docker + Framework 12 Simulator Docker

## 1. Hard Safety Guardrails (Immutable)
- **NEVER edit** `scripts/disc-flash`, `scripts/disc_flash.py`, `flasher-app/`, mask-ROM tools, `mtd0`/`mtd1`/`mtd3`/`mtd4`/`mtd5`/`mtd6` partition maps, or the V2.57 base gate.
- **NEVER execute** `make flash`, `scripts/disc-flash`, `discfw-flasher`, or `sudo` from `agy` / `/swarm`.
- **Allowed scope:** `src/`, `configs/`, `package/`, `board/disc/rootfs-overlay/`, `pc-companion/`, `test/`, `docs/`, `SPEC.md`, `PLAN.md`.
- **ABI invariant:** All target ELFs must stay NaN2008 + FP64 (`-ffp-contract=off`) and pass `board/disc/check-abi.sh`.

## 2. Upstream Baseline Already Implemented (Do Not Duplicate)
- **Display & UI:** `LV_DISPLAY_RENDER_MODE_PARTIAL` (`src/discui/disp.c`), 0 ms `lv_screen_load` cuts (`src/discui/nav.c`), `ui.cover_mode` (`none|static|rotating|vinyl`) + `ui.anim_fps` + auto-paused anim timer (`src/discui/scr_np.c`), synced `.lrc` lyrics (`src/discui/coverview.c`), `ui.index` A–Z scrubber, `pl.sort_presets` with `YEAR`.
- **Audio & Hardware:** MPD gapless playback + `play.replaygain` (`board/disc/rootfs-overlay/usr/libexec/discfw/mpd-run`), 4.4 mm balanced jack detection & per-jack EQ (`src/discd/jack.c`, `eq.jack35`/`eq.jack44`), power profiles (`saver`/`balanced`/`performance`/`custom`), AirPlay 2 & Bluetooth LDAC/aptX HD/Opus.

## 3. Milestone 1 Vertical Slices

### Slice 1 — Performance, CD Spindle Mode & Audio Defaults
- **MIPS 128-bit MSA SIMD:** Test `-mmsa` in `configs/disc_defconfig` (`BR2_TARGET_OPTIMIZATION="-ffp-contract=off -mmsa"`), keeping `-ffp-contract=off` and verifying `board/disc/check-abi.sh` passes on `bastion`.
- **CD Mode & Auto Accent:** Add `cd` (transparent inner spindle ring) to `ui.cover_mode` (`src/common/settings_schema.c`, `src/discui/scr_np.c`) and `auto` cover-palette accent extraction to `ui.accent` (`src/discui/cover.c`, `src/discui/ui.c`).
- **MPD Defaults:** Default `play.replaygain` to `"auto"` and add `play.crossfade_s` (`0–12` s, default `0`) wired into `mpd-run` (`crossfade` directive).

### Slice 2 — Play History, Favorites & "Jump Back In" Home Feed
- **Persistent Store (`/usr/data/discfw/`):** Add `src/common/history.c` (+ unit tests) managing `history.tsv` (`ts\turi\tartist\talbum\ttitle\tgenre\tdate\tms_played`) and `favorites.txt` (deduped URIs), atomic temp-write + rename.
- **Recording & Actions:** `discsys` records a play once a track reaches `>= 30 s` or `>= 50%` duration; add `favorite` and `start_radio` key actions (`src/common/settings_schema.c`, `src/discsys/keys.c`).
- **UI Integration:** Add 1-tap favorite heart toggle on `scr_np.c` and a **Jump Back In** section/screen reachable from `scr_home.c` surfacing **Recently Played**, **Heavy Rotation**, **Favorites**, **Recently Added**, and **1-Tap Quick Mixes**.

### Slice 3 — Offline "Start Radio" & Long-Track Bookmarks
- **Local Radio Engine:** When queue ends with `play.autoplay_radio=1` (or on `start_radio`), query `mpddb` (`src/common/mpddb.c`) in priority order `Genre -> Artist -> Decade/Year`, filtering tracks played within an anti-repeat window from `history.tsv`, and append to MPD queue.
- **Long-Track Resume:** Persist per-URI playback position in `/usr/data/discfw/bookmarks.tsv` for tracks `>= 15 min` (podcasts/mixes) and restore on load.

### Slice 4 — `pc-companion/` Python 3.12+ / Pydantic v2 CLI & Mix Engine
- **Architecture (ADR-002):** Deterministic Python 3.12+ / Pydantic v2 package under `pc-companion/` with `pytest -q` unit tests; zero LLM math or state mutation.
- **Features:**
  1. **MPD Remote:** Live playback/queue control against `snowsky-disk-fa08.local:6600`.
  2. **Ingest & Tagging:** Standardize ReplayGain 2.0 tagging via `rsgain easy <dir>`, pre-mask/scale square/circular thumbnails, push over SFTP (`wlan0`) or `scripts/disc-sh --push` (16 MB/s USB), and trigger incremental `mpc update`.
  3. **Auto-Mix Engine:** Pull `/usr/data/discfw/history.tsv` + `favorites.txt` and synthesize `.m3u` mixes (`Daily Mix`, `Heavy Rotation`, `Forgotten Gems`, `Favorites`) into `/usr/data/discfw/mpd/playlists/`.
  4. **Cold-Start Seeding:** Optional Day-1 artist/track affinity seeding from `[REF:DATA_YT_MUSIC_HISTORY]` (`~/Vault/GoogleDrive_Essential/current/Takeout/takeout-20261127T132838Z-1-001.zip`, 11,658 archived YouTube Music plays) matched against the DISC's MPD DB.

## 4. Verification Gates (Every Slice)
1. **Host Sanitizers & Unit Tests:** `scripts/host-test --container unit` (passes `libdisc` ASan/UBSan + `discui` unit tests).
2. **UI / Python Suites:** `scripts/host-test --container ui` (or targeted `pytest`) for UI changes; `pytest -q pc-companion/tests` for Python changes.
3. **Target MIPS & Hardware:** Rebuild on `bastion` via `scripts/docker-build` (`check-abi.sh` clean), then test non-destructively on `snowsky-disk-fa08.local` via `scripts/disc-hotpatch` / `scripts/disc-tryboot` and inspect via `scripts/disc-shot`.
