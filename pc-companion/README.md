# diskOS-turbo PC Companion (`disc-companion`)

Deterministic Python 3.12+ / Pydantic v2 companion tool for **FiiO Snowsky DISC** running `diskOS-turbo`.

## Setup (`uv`)

```bash
cd pc-companion
uv sync --group dev
uv run pytest -q
```

Optional ReplayGain 2.0 tagging requires [`rsgain`](https://github.com/complexlogic/rsgain):

```bash
paru -S rsgain
```

## CLI Usage

Default target is `snowsky-disk-fa08.local:6600` (override with `--host`, `--port`, `--password`).

```bash
# Live MPD status
uv run disc-companion status

# Playback control (play, pause, toggle, stop, next, prev, volume, seek, crossfade, update)
uv run disc-companion control toggle
uv run disc-companion control volume 45

# Ingest album directory: ReplayGain 2.0 (rsgain easy) + circular covers + upload + MPD update
uv run disc-companion ingest ~/Music/Album --transport dry-run
uv run disc-companion ingest ~/Music/Album --transport sftp --prepare-covers
uv run disc-companion ingest ~/Music/Album --transport usb --remote-subdir Albums
uv run disc-companion ingest ~/Music/Music --transport usb --watchlist bastion

# Sync AEGIS Watchlist tagged playlists (e.g. Karaoke) to Echo MPD playlists
uv run disc-companion sync-playlists --watchlist bastion --transport dry-run
uv run disc-companion sync-playlists --watchlist bastion --transport usb

# Synthesize deterministic .m3u mixes (Daily Mix, Heavy Rotation, Forgotten Gems, Favorites)
uv run disc-companion mixes --pull --out-dir ./playlists --dry-run
uv run disc-companion mixes --pull --push

# Cold-start artist/track affinity seeding from Google Takeout YouTube Music history
uv run disc-companion seed-takeout ~/Vault/GoogleDrive_Essential/current/Takeout/takeout-20261127T132838Z-1-001.zip --dry-run --top 15

# Lightweight local web dashboard (http://127.0.0.1:8765)
uv run disc-companion serve --bind 127.0.0.1 --http-port 8765
```
