"""Build and push MPD .m3u playlists on Echo from AEGIS watchlist playlist tags."""

from __future__ import annotations

import csv
import io
import re
import shutil
import subprocess
import tempfile
import unicodedata
from collections.abc import Callable
from pathlib import Path
from typing import Literal

from .mixes import push_playlists, write_playlists
from .models import (
    DeviceTarget,
    MixPlaylist,
    TrackInfo,
    WatchlistMusicItem,
    WatchlistPlaylistResult,
)
from .mpd_client import DiscMpdClient

AUDIO_EXTS = {
    ".flac",
    ".mp3",
    ".ogg",
    ".opus",
    ".m4a",
    ".aac",
    ".wav",
    ".aiff",
    ".wv",
    ".ape",
    ".dsf",
    ".dff",
}

_TRACK_PREFIX_RE = re.compile(r"^\s*\d{1,3}[\s._\-]+")
_FEAT_SPLIT_RE = re.compile(r"(?i)\s+(?:feat\.?|ft\.?|featuring|with)\b")
_NON_WORD_RE = re.compile(r"[^\w]+", re.UNICODE)
_INSTRUMENTAL_RE = re.compile(
    r"(?i)(?:[\(\[\-]\s*|\b)(?:instrumental|off[\s\-]?vocal|karaoke\s+ver(?:sion)?)(?:\s*[\)\]]|\b)"
)
_UNSAFE_PLAYLIST_CHARS_RE = re.compile(r'[/\\<>:"|?*\x00-\x1f]')


def normalize_match_key(value: str) -> str:
    """Normalize text for deterministic cross-source track/artist matching."""
    if not value:
        return ""
    norm = unicodedata.normalize("NFKC", value).casefold()
    norm = norm.replace("_", " ")
    return _NON_WORD_RE.sub("", norm)


def primary_artist_key(artist: str) -> str:
    """Return normalized primary artist before feat./ft./featuring qualifiers."""
    if not artist:
        return ""
    head = _FEAT_SPLIT_RE.split(artist, maxsplit=1)[0]
    return normalize_match_key(head)


def sanitize_playlist_name(name: str) -> str:
    cleaned = _UNSAFE_PLAYLIST_CHARS_RE.sub("_", name.strip()).strip(" .")
    return cleaned or "Playlist"


def infer_playlist_from_notes(notes: str, explicit_playlist: str = "") -> str:
    """Derive a playlist name from explicit Playlist column or Notes field."""
    if explicit_playlist.strip():
        return explicit_playlist.strip()
    cleaned = notes.strip()
    if not cleaned:
        return ""
    low = cleaned.lower()
    if low.startswith("playlist:"):
        return cleaned.split(":", 1)[1].strip()
    if "karaoke" in low:
        return "Karaoke"
    return ""


def is_instrumental_track(track: TrackInfo) -> bool:
    """Return True if track title or filename indicates an instrumental/off-vocal version."""
    stem = Path(track.uri).stem
    return bool(_INSTRUMENTAL_RE.search(track.title) or _INSTRUMENTAL_RE.search(stem))


def _unquote_yaml_scalar(raw: str) -> str:
    val = raw.strip()
    if len(val) >= 2 and val[0] == "'" and val[-1] == "'":
        return val[1:-1].replace("''", "'")
    if len(val) >= 2 and val[0] == '"' and val[-1] == '"':
        inner = val[1:-1]
        return inner.replace('\\"', '"').replace("\\\\", "\\")
    return val


def parse_watchlist_yaml(text: str) -> list[WatchlistMusicItem]:
    """Parse music entries from AEGIS watchlist.yaml without external YAML dependencies."""
    items: list[WatchlistMusicItem] = []
    in_music = False
    current: dict[str, str] | None = None

    def flush() -> None:
        nonlocal current
        if current and current.get("title"):
            items.append(
                WatchlistMusicItem(
                    title=current["title"],
                    artist=current.get("artist", ""),
                    item_type=current.get("type", ""),
                    playlist=current.get("playlist", ""),
                )
            )
        current = None

    for raw_line in text.splitlines():
        stripped = raw_line.strip()
        if not stripped or stripped.startswith("#"):
            continue

        indent = len(raw_line) - len(raw_line.lstrip(" "))
        if indent == 0 and stripped.endswith(":"):
            section = stripped[:-1].strip()
            if in_music:
                flush()
            in_music = section == "music"
            continue

        if not in_music:
            continue

        if stripped.startswith("- "):
            flush()
            current = {}
            rest = stripped[2:].strip()
            if ":" in rest:
                key, val = rest.split(":", 1)
                current[key.strip()] = _unquote_yaml_scalar(val)
            continue

        if current is not None and ":" in stripped:
            key, val = stripped.split(":", 1)
            current[key.strip()] = _unquote_yaml_scalar(val)

    if in_music:
        flush()
    return items


def parse_watchlist_csv(text: str) -> list[WatchlistMusicItem]:
    """Parse music entries directly from an AEGIS Watchlist CSV export."""
    cleaned = text.lstrip("\ufeff").replace("\r\n", "\n").replace("\r", "\n")
    reader = csv.DictReader(io.StringIO(cleaned))
    if not reader.fieldnames:
        return []
    header_map = {col: col.strip().lower() for col in reader.fieldnames if col and col.strip()}

    items: list[WatchlistMusicItem] = []
    for raw_row in reader:
        row = {
            header_map[k]: (v or "").strip()
            for k, v in raw_row.items()
            if k is not None and k in header_map
        }
        if row.get("category", "").lower() != "music":
            continue
        enabled = row.get("enabled", "").lower()
        if enabled in {"false", "no", "0", "off"}:
            continue
        title = row.get("title", "")
        if not title:
            continue
        playlist = infer_playlist_from_notes(row.get("notes", ""), row.get("playlist", ""))
        items.append(
            WatchlistMusicItem(
                title=title,
                artist=row.get("artist", ""),
                item_type=row.get("type", ""),
                playlist=playlist,
            )
        )
    return items


def fetch_watchlist_from_bastion(
    ssh_host: str = "bastion",
    remote_path: str = "/opt/aegis/config/watchlist.yaml",
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> str:
    """Fetch watchlist.yaml text from bastion over SSH."""
    proc = runner(
        ["ssh", ssh_host, f"cat -- {remote_path}"],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Failed to fetch watchlist from {ssh_host}:{remote_path} ({proc.returncode}): {proc.stderr.strip()}"
        )
    return proc.stdout


def load_watchlist_items(
    source: str | Path,
    remote_path: str = "/opt/aegis/config/watchlist.yaml",
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[WatchlistMusicItem]:
    """Load music watchlist entries from 'bastion', 'host:/path', or a local YAML/CSV file."""
    src_str = str(source).strip()
    local = Path(src_str).expanduser()
    if local.is_file():
        raw = local.read_text(encoding="utf-8")
        if local.suffix.lower() == ".csv":
            return parse_watchlist_csv(raw)
        return parse_watchlist_yaml(raw)

    if src_str.lower() == "bastion":
        raw = fetch_watchlist_from_bastion("bastion", remote_path=remote_path, runner=runner)
        return parse_watchlist_yaml(raw)

    if ":" in src_str and not src_str.startswith("/"):
        host, rpath = src_str.split(":", 1)
        raw = fetch_watchlist_from_bastion(host, remote_path=rpath or remote_path, runner=runner)
        if rpath.lower().endswith(".csv"):
            return parse_watchlist_csv(raw)
        return parse_watchlist_yaml(raw)

    raise FileNotFoundError(f"Watchlist source not found: {source}")


def scan_local_catalog(
    source_dir: Path,
    uri_prefix: str = "Music",
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> list[TrackInfo]:
    """Build TrackInfo entries from a local music tree (metaflac tags + filename fallback)."""
    root = Path(source_dir)
    metaflac_exe = which_fn("metaflac")
    tracks: list[TrackInfo] = []
    prefix = uri_prefix.strip("/")

    for path in sorted(p for p in root.rglob("*") if p.is_file() and p.suffix.lower() in AUDIO_EXTS):
        rel = path.relative_to(root).as_posix()
        uri = f"{prefix}/{rel}" if prefix else rel
        tags: dict[str, str] = {}
        if path.suffix.lower() == ".flac" and metaflac_exe:
            probe = runner(
                [
                    metaflac_exe,
                    "--show-tag=TITLE",
                    "--show-tag=ARTIST",
                    "--show-tag=ALBUMARTIST",
                    "--show-tag=ALBUM",
                    str(path),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            if probe.returncode == 0:
                for ln in probe.stdout.splitlines():
                    k, sep, v = ln.partition("=")
                    if sep and v.strip() and k.strip().upper() not in tags:
                        tags[k.strip().upper()] = v.strip()

        parts = path.relative_to(root).parts
        fallback_artist = parts[0] if len(parts) >= 3 else ""
        fallback_album = parts[1] if len(parts) >= 3 else (parts[0] if len(parts) == 2 else "")
        fallback_title = _TRACK_PREFIX_RE.sub("", path.stem).strip() or path.stem

        tracks.append(
            TrackInfo(
                uri=uri,
                title=tags.get("TITLE") or fallback_title,
                artist=tags.get("ARTIST") or tags.get("ALBUMARTIST") or fallback_artist,
                album_artist=tags.get("ALBUMARTIST") or fallback_artist,
                album=tags.get("ALBUM") or fallback_album,
            )
        )
    return tracks


def list_echo_catalog_usb(
    disc_sh_path: Path,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[TrackInfo]:
    """Read Echo's live MPD catalog over USB serial console via scripts/disc-sh."""
    if not disc_sh_path.exists():
        raise FileNotFoundError(f"disc-sh not found at {disc_sh_path}")
    cmd = [
        str(disc_sh_path),
        "mpc listall -f '%file%\t%artist%\t%albumartist%\t%album%\t%title%'",
    ]
    proc = runner(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"disc-sh mpc listall failed ({proc.returncode}): {proc.stderr.strip()}")

    tracks: list[TrackInfo] = []
    for raw_line in proc.stdout.splitlines():
        if "\t" not in raw_line:
            continue
        cols = raw_line.split("\t")
        if len(cols) < 5:
            continue
        uri = cols[0].strip()
        if not uri or uri.startswith("$ "):
            continue
        tracks.append(
            TrackInfo(
                uri=uri,
                artist=cols[1].strip(),
                album_artist=cols[2].strip(),
                album=cols[3].strip(),
                title=cols[4].strip(),
            )
        )
    return tracks


def _artist_matches(want_artist: str, track: TrackInfo) -> bool:
    if not want_artist.strip():
        return True
    want_full = normalize_match_key(want_artist)
    want_primary = primary_artist_key(want_artist)

    candidates = [track.artist, track.album_artist]
    uri_parts = Path(track.uri).parts
    if len(uri_parts) >= 3 and uri_parts[0].lower() == "music":
        candidates.append(uri_parts[1])
    elif len(uri_parts) >= 2:
        candidates.append(uri_parts[0])

    for cand in candidates:
        c_full = normalize_match_key(cand)
        c_primary = primary_artist_key(cand)
        if not c_full:
            continue
        if want_full in (c_full, c_primary) or (want_primary and want_primary in (c_full, c_primary)):
            return True
        if want_primary and len(want_primary) >= 4 and (want_primary in c_full or c_primary in want_full):
            return True
    return False


def _title_matches(want_title: str, track: TrackInfo) -> bool:
    want = normalize_match_key(want_title)
    if not want:
        return False
    stem_clean = _TRACK_PREFIX_RE.sub("", Path(track.uri).stem)
    for cand in (track.title, stem_clean):
        c_key = normalize_match_key(cand)
        if not c_key:
            continue
        if c_key == want:
            return True
        # Handle remaster/feat suffixes like "Too Sweet (2024 Remaster)"
        if len(want) >= 4 and c_key.startswith(want):
            return True
    return False


def _album_matches(want_album: str, track: TrackInfo) -> bool:
    want = normalize_match_key(want_album)
    if not want:
        return False
    c_key = normalize_match_key(track.album)
    if c_key and (c_key == want or (len(want) >= 4 and want in c_key)):
        return True
    parent_name = Path(track.uri).parent.name
    parent_clean = re.sub(r"^\d{4}\s*-\s*", "", parent_name)
    p_key = normalize_match_key(parent_clean)
    return bool(p_key and (p_key == want or (len(want) >= 4 and want in p_key)))


def match_watchlist_item(item: WatchlistMusicItem, catalog: list[TrackInfo]) -> list[TrackInfo]:
    """Match a WatchlistMusicItem against catalog tracks (excluding instrumental versions)."""
    want_inst = "instrumental" in item.title.lower()
    kind = item.item_type.strip().lower()
    matched: list[TrackInfo] = []

    for track in catalog:
        if not want_inst and is_instrumental_track(track):
            continue
        if not _artist_matches(item.artist, track):
            continue
        if kind in {"album", "ep"}:
            if _album_matches(item.title, track):
                matched.append(track)
        else:
            if _title_matches(item.title, track):
                matched.append(track)

    matched.sort(key=lambda t: t.uri)
    return matched


def build_watchlist_playlists(
    items: list[WatchlistMusicItem],
    catalog: list[TrackInfo],
) -> tuple[list[MixPlaylist], dict[str, list[str]]]:
    """Synthesize deterministic .m3u MixPlaylists for all playlist-tagged watchlist items."""
    grouped: dict[str, list[WatchlistMusicItem]] = {}
    for item in items:
        pl = item.playlist.strip()
        if not pl:
            continue
        grouped.setdefault(pl, []).append(item)

    playlists: list[MixPlaylist] = []
    unmatched: dict[str, list[str]] = {}

    for pl_name, pl_items in grouped.items():
        safe_name = sanitize_playlist_name(pl_name)
        seen_uris: set[str] = set()
        uris: list[str] = []
        missing: list[str] = []

        for item in pl_items:
            hits = match_watchlist_item(item, catalog)
            if not hits:
                label = f"{item.artist} - {item.title}" if item.artist else item.title
                missing.append(label)
                continue
            for hit in hits:
                if hit.uri not in seen_uris:
                    seen_uris.add(hit.uri)
                    uris.append(hit.uri)

        playlists.append(
            MixPlaylist(
                name=safe_name,
                filename=f"{safe_name}.m3u",
                uris=uris,
            )
        )
        if missing:
            unmatched[safe_name] = missing

    return playlists, unmatched


def push_playlists_usb(
    playlists: list[MixPlaylist],
    target: DeviceTarget,
    disc_sh_path: Path,
    local_dir: Path,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[str]:
    """Write .m3u playlists locally and push them to Echo over USB serial via disc-sh --push."""
    if not playlists:
        return []
    if not disc_sh_path.exists():
        raise FileNotFoundError(f"disc-sh not found at {disc_sh_path}")

    written = write_playlists(playlists, local_dir)
    remote_dir = target.remote_playlist_dir.rstrip("/")
    mkdir_proc = runner(
        [str(disc_sh_path), f"mkdir -p {remote_dir}"],
        capture_output=True,
        text=True,
        check=False,
    )
    if mkdir_proc.returncode != 0:
        raise RuntimeError(
            f"disc-sh mkdir failed ({mkdir_proc.returncode}): {mkdir_proc.stderr.strip()}"
        )

    pushed: list[str] = []
    for path in written:
        remote_path = f"{remote_dir}/{path.name}"
        proc = runner(
            [str(disc_sh_path), "--push", str(path), remote_path],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"disc-sh --push failed for {path.name} ({proc.returncode}): {proc.stderr.strip()}"
            )
        pushed.append(path.name)
    return pushed


def merge_catalogs(*catalogs: list[TrackInfo]) -> list[TrackInfo]:
    """Merge multiple TrackInfo catalogs deduplicating by URI."""
    by_uri: dict[str, TrackInfo] = {}
    for cat in catalogs:
        for track in cat:
            if track.uri not in by_uri:
                by_uri[track.uri] = track
    return sorted(by_uri.values(), key=lambda t: t.uri)


def sync_watchlist_playlists(
    watchlist_source: str | Path = "bastion",
    target: DeviceTarget | None = None,
    transport: Literal["sftp", "usb", "dry-run"] = "dry-run",
    catalog: list[TrackInfo] | None = None,
    local_dir: Path | None = None,
    uri_prefix: str = "Music",
    out_dir: Path | None = None,
    disc_sh_path: Path | None = None,
    push_empty: bool = False,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
    mpd_factory: Callable[[DeviceTarget], DiscMpdClient] = DiscMpdClient,
) -> WatchlistPlaylistResult:
    """Load AEGIS watchlist playlists, match tracks against Echo catalog, and push .m3u files."""
    tgt = target or DeviceTarget()
    items = load_watchlist_items(watchlist_source, runner=runner)

    resolved_catalog = list(catalog or [])
    if local_dir is not None:
        local_tracks = scan_local_catalog(local_dir, uri_prefix=uri_prefix, runner=runner, which_fn=which_fn)
        resolved_catalog = merge_catalogs(resolved_catalog, local_tracks)

    if not resolved_catalog:
        sh_path = disc_sh_path or (Path(__file__).resolve().parents[3] / "scripts" / "disc-sh")
        if (transport == "usb" or (transport == "dry-run" and sh_path.exists())) and sh_path.exists():
            try:
                resolved_catalog = list_echo_catalog_usb(sh_path, runner=runner)
            except RuntimeError:
                resolved_catalog = []
        if not resolved_catalog:
            try:
                with mpd_factory(tgt) as mpd:
                    resolved_catalog = mpd.list_catalog()
            except Exception:
                resolved_catalog = []

    playlists, unmatched = build_watchlist_playlists(items, resolved_catalog)
    to_emit = [pl for pl in playlists if pl.uris or push_empty]

    pushed: list[str] = []
    if out_dir is not None and transport != "dry-run":
        write_playlists(to_emit, out_dir)

    if transport != "dry-run" and to_emit:
        with tempfile.TemporaryDirectory() as td:
            stage_dir = out_dir or Path(td)
            if transport == "sftp":
                pushed = push_playlists(to_emit, tgt, stage_dir, runner=runner)
            elif transport == "usb":
                sh_path = disc_sh_path or (Path(__file__).resolve().parents[3] / "scripts" / "disc-sh")
                pushed = push_playlists_usb(to_emit, tgt, sh_path, stage_dir, runner=runner)

    return WatchlistPlaylistResult(
        playlists_generated={pl.name: list(pl.uris) for pl in playlists},
        unmatched_items=unmatched,
        pushed_files=pushed,
        transport=transport,
    )
