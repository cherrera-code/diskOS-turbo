# diskOS-turbo — Milestone 1 Vertical-Slice Plan

Follows **ADR-008** (one verified vertical slice committed at a time) and **`[REF:DOC_DISKOS_TURBO]` v1.1** (4-role `/swarm` split).

> **Safety Gate (All Slices & Workers):** Never touch `scripts/disc-flash`, `scripts/disc_flash.py`, `flasher-app/`, `mtd0`/`mtd1`/`mtd3`/`mtd4`/`mtd5`/`mtd6`, or the V2.57 version check. Never run `make flash`, `scripts/disc-flash`, or `sudo`.

---

## Upstream Audit Summary (`olegantonyan/discfw` @ `88eea8f`)

Already present in upstream — **reuse rather than rewrite**:
- `src/discui/disp.c`: `LV_DISPLAY_RENDER_MODE_PARTIAL` + 180° flush rotation.
- `src/discui/nav.c`: instant 0 ms `lv_screen_load` transitions (zero heavy slide/blur animations).
- `src/discui/scr_np.c`: `ui.cover_mode` (`none`, `static`, `rotating`, `vinyl`), `ui.anim_fps`, `animate()` auto-pause on pause/dim/modal/hidden.
- `src/discui/coverview.c`: synced `.lrc` lyrics + tap/swipe cover toggle.
- `src/common/settings_schema.c` + `board/disc/rootfs-overlay/usr/libexec/discfw/mpd-run`: `play.replaygain`, `audio.pause_jack_out`, `power.<profile>.dac_off_s`, `eq.jack35`/`eq.jack44`, `pl.sort_presets` (`YEAR` included), `ui.index` letter scrubber.
- `configs/disc_defconfig`: `BR2_CCACHE=y` already enabled.

Gaps targeted by Milestone 1:
1. `-mmsa` SIMD flag audit/verification on X2000 Buildroot target.
2. `cd` transparent-spindle cover mode, `ui.accent="auto"` cover-palette color extraction, `play.replaygain="auto"` default, `play.crossfade_s`.
3. Persistent play-history + favorites store (`/usr/data/discfw/history.tsv`, `favorites.txt`), 1-tap favorite heart + button actions, and "Jump Back In" feed.
4. Offline "Start Radio" similarity auto-queuing (`Genre -> Artist -> Decade/Year`) and `>= 15 min` long-track resume bookmarks.
5. `pc-companion/` Python 3.12+ / Pydantic v2 CLI (`snowsky-disk-fa08.local:6600`, `rsgain`, SFTP/USB push, `.m3u` auto-mixes, optional `[REF:DATA_YT_MUSIC_HISTORY]` cold-start seeding).

---

## Worker Role Mapping (`/swarm`)

| Role | Primary Ownership |
|---|---|
| **Worker 1 — Performance & Rendering** | `configs/disc_defconfig`, `package/lvgl/lv_conf.h`, `src/discui/disp.c`, `src/discui/cover.c`, `board/disc/check-abi.sh` verification |
| **Worker 2 — Streaming UX & Circular UI** | `src/common/history.c`, `src/discui/scr_np.c`, `src/discui/scr_home.c`, `src/discui/scr_queue.c`, `src/discui/scr_library.c`, `test/` |
| **Worker 3 — Audio, Power & PC Companion** | `src/common/settings_schema.c`, `src/discsys/keys.c`, `src/discsys/mpdc.c`, `board/disc/rootfs-overlay/usr/libexec/discfw/mpd-run`, `pc-companion/` |
| **Worker 4 — Verifier / Gatekeeper** | Git diff safety audit, `scripts/host-test --container unit|ui`, `bastion` `scripts/docker-build`, live `scripts/disc-hotpatch` + `scripts/disc-shot` |

---

## Vertical Slices

### Slice 1 — Performance, CD Spindle Mode & Audio Defaults
**Owner:** Worker 1 + Worker 3 (with Worker 4 gate)

- **Files:**
  - `configs/disc_defconfig` (`BR2_TARGET_OPTIMIZATION="-ffp-contract=off -mmsa"`)
  - `src/common/settings_schema.c` (`ui.cover_mode` add `cd=CD`; `ui.accent` add `auto=Auto`; `play.replaygain` default `"auto"`; add `play.crossfade_s`)
  - `src/discui/cover.c`, `src/discui/ui.c`, `src/discui/scr_np.c` (transparent spindle overlay for `cd` mode; fast RGB565/XRGB8888 dominant-accent extraction for `ui.accent=auto`)
  - `board/disc/rootfs-overlay/usr/libexec/discfw/mpd-run` (emit `crossfade "$(cfg play.crossfade_s)"` when `> 0`)
  - `src/common/test/test_settings.c`, `test/` (update schema/UI assertions)
- **Verification:**
  1. `scripts/host-test --container unit`
  2. `scripts/host-test --container ui`
  3. On `bastion`: `scripts/docker-build make` (confirms `-mmsa` compiles cleanly with uClibc-ng + `board/disc/check-abi.sh` passes)
  4. On `snowsky-disk-fa08.local`: `scripts/disc-hotpatch usr/bin/discui` + `scripts/disc-shot output/slice1-cd.png`
- **Acceptance:** Zero sanitizer errors, ABI check green, `cd` mode renders transparent spindle in `disc-shot`, `play.replaygain` defaults to `auto`.

### Slice 2 — Play History, Favorites & "Jump Back In" Home Feed
**Owner:** Worker 2 + Worker 3 (with Worker 4 gate)

- **Files:**
  - `src/common/include/disc/history.h`, `src/common/history.c`, `src/common/Makefile`, `src/common/test/test_history.c`
  - `src/common/settings_schema.c`, `src/discsys/keys.c`, `src/discsys/mpdc.c` (track play-completion threshold `>= 30s` or `>= 50%`; add `favorite` and `start_radio` key actions)
  - `src/discui/scr_np.c` (1-tap heart favorite toggle + visual state)
  - `src/discui/scr_home.c`, `src/discui/scr_jump.c` (or section inside `scr_home.c` / `scr_library.c`), `src/discui/ui.h` (Recently Played, Heavy Rotation, Favorites, Recently Added, 1-tap Quick Mixes)
- **Verification:**
  1. `scripts/host-test --container unit` (includes `test_history.c` under ASan/UBSan)
  2. `scripts/host-test --container ui` (covers heart toggle, home feed navigation, `discfw schema`)
  3. On `bastion`: `scripts/docker-build make br-libdisc-rebuild br-discsys-rebuild br-discui-rebuild` + `make`
  4. Live check: `scripts/disc-hotpatch` + `scripts/disc-shot output/slice2-home.png`
- **Acceptance:** `history.tsv` and `favorites.txt` persist cleanly across restarts; zero memory leaks in `test_history.c`; Home screen surfaces Jump Back In cleanly on 360×360 display.

### Slice 3 — Offline "Start Radio" & Long-Track Bookmarks
**Owner:** Worker 2 + Worker 3 (with Worker 4 gate)

- **Files:**
  - `src/common/include/disc/radio.h`, `src/common/radio.c`, `src/common/test/test_radio.c` (`Genre -> Artist -> Decade/Year` selection over `mpddb`, anti-repeat filter against recent `history.tsv`)
  - `src/common/settings_schema.c` (`play.autoplay_radio` boolean, `play.bookmark_min` integer default `15`)
  - `src/discsys/mpdc.c`, `src/discsys/keys.c` (auto-append radio tracks on queue end when enabled; `start_radio` action; save/restore `bookmarks.tsv` for tracks `>= play.bookmark_min`)
  - `src/discui/scr_np.c` / queue menu ("Start Radio" action)
- **Verification:**
  1. `scripts/host-test --container unit` (includes `test_radio.c`)
  2. `scripts/host-test --container shell` (`host-foldertest` + `host-outputtest`) and `scripts/host-test --container ui`
  3. On `bastion`: `scripts/docker-build make` + `scripts/disc-tryboot` on hardware
- **Acceptance:** Empty queue triggers contextual local tracks without repeating recent plays; tracks `>= 15 min` resume at saved timestamp.

### Slice 4 — `pc-companion/` Python 3.12+ / Pydantic v2 CLI & Auto-Mix Engine
**Owner:** Worker 3 (with Worker 4 gate)

- **Files:**
  - `pc-companion/pyproject.toml` (`python-mpd2`, `pydantic>=2`, `pillow`, `typer` or `argparse`, `pytest`)
  - `pc-companion/src/disc_companion/models.py` (Pydantic v2 models for `HistoryEntry`, `TakeoutPlay`, `MixConfig`, `DeviceTarget`)
  - `pc-companion/src/disc_companion/mpd_client.py` (live control + DB fetch over `snowsky-disk-fa08.local:6600`)
  - `pc-companion/src/disc_companion/ingest.py` (`rsgain easy` ReplayGain 2.0 tagging wrapper, thumbnail pre-masking, SFTP / `scripts/disc-sh --push` upload, `mpc update`)
  - `pc-companion/src/disc_companion/mixes.py` (deterministic `.m3u` generation: `Daily Mix`, `Heavy Rotation`, `Forgotten Gems`, `Favorites`)
  - `pc-companion/src/disc_companion/takeout.py` (optional cold-start parser for `[REF:DATA_YT_MUSIC_HISTORY]` zip at `~/Vault/GoogleDrive_Essential/current/Takeout/takeout-20261127T132838Z-1-001.zip`)
  - `pc-companion/src/disc_companion/cli.py`
  - `pc-companion/tests/test_models.py`, `pc-companion/tests/test_mixes.py`, `pc-companion/tests/test_takeout.py`
- **Verification:**
  1. `pytest -q pc-companion/tests` (isolated mocked MPD/SFTP + real Takeout fixture format tests)
  2. Dry-run mix generation + live `snowsky-disk-fa08.local:6600` status check
- **Acceptance:** `pytest -q` passes 100%; `rsgain` subprocess wrapper never alters audio samples; Takeout cold-start seeding handles real archive format cleanly.

---

## Commit & Sync Cadence (ADR-008)
1. Complete one slice end-to-end → pass all host container tests → `git diff` safety audit → commit slice on `master` (local commit; push only when user requests).
2. Sync `bastion` (`git pull` or `rsync`) and run incremental `scripts/docker-build` (`BR2_CCACHE=y`).
3. Trial on `snowsky-disk-fa08.local` with `scripts/disc-hotpatch` / `scripts/disc-tryboot` + `scripts/disc-shot` before starting the next slice.
