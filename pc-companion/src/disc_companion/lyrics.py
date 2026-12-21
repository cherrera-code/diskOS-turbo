"""LRCLIB synced/plain lyrics fetcher for diskOS-turbo PC Companion."""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import time
import urllib.error
import urllib.parse
import urllib.request
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

from .ingest import find_audio_files
from .models import LyricsResult

LRCLIB_USER_AGENT = "diskOS-turbo-companion/0.2 (+https://github.com/cherrera-code/diskOS-turbo)"
LRCLIB_SEARCH_V2 = "https://lrclib.net/api/v2/search"
LRCLIB_SEARCH_V1 = "https://lrclib.net/api/search"
LRCLIB_GET_URL = "https://lrclib.net/api/get"

_TRACK_PREFIX_RE = re.compile(r"^\d{1,3}[\s._-]+")
_INSTRUMENTAL_RE = re.compile(r"\((?:inst(?:rumental)?|off\s*vocal)\)|\[(?:inst(?:rumental)?|off\s*vocal)\]", re.IGNORECASE)
_TITLE_SUFFIX_RE = re.compile(
    r"\s*(?:\([^)]*(?:remaster(?:ed)?|feat\.?|ft\.?|radio\s+edit|album\s+version|single\s+version|deluxe|bonus\s+track|live|acoustic|mono|stereo|mix)[^)]*\)|"
    r"\[[^\]]*(?:remaster(?:ed)?|feat\.?|ft\.?|radio\s+edit|album\s+version|single\s+version|deluxe|bonus\s+track|live|acoustic|mono|stereo|mix)[^\]]*\])\s*",
    re.IGNORECASE,
)
_SYMBOL_TRANSLATION = str.maketrans({
    "∀": "A",
    "∃": "E",
    "Ø": "O",
    "ø": "o",
    "×": "x",
    "’": "'",
    "‘": "'",
    "“": '"',
    "”": '"',
})


def _strip_title_variants(title: str) -> str:
    cleaned = title.translate(_SYMBOL_TRANSLATION)
    prev = None
    while prev != cleaned:
        prev = cleaned
        cleaned = _TITLE_SUFFIX_RE.sub(" ", cleaned).strip()
    return re.sub(r"\s+", " ", cleaned).strip() or title.translate(_SYMBOL_TRANSLATION).strip() or title


def _artist_fallbacks(meta: TrackMetadata) -> list[str]:
    seeds = [meta.artist, meta.album_artist]
    out: list[str] = []
    seen: set[str] = set()
    for raw in seeds:
        val = raw.strip()
        if not val:
            continue
        candidates = [val]
        primary = re.split(r"\s*(?::|\bfeat\.?\b|\bft\.?\b|,|&)\s*", val, maxsplit=1, flags=re.IGNORECASE)[0].strip()
        if primary and primary != val:
            candidates.append(primary)
        for cand in candidates:
            key = cand.casefold()
            if key not in seen:
                seen.add(key)
                out.append(cand)
    return out


@dataclass(frozen=True)
class TrackMetadata:
    path: Path
    title: str
    artist: str
    album_artist: str
    album: str
    duration_s: float | None = None


def _clean_stem_title(stem: str) -> str:
    return _TRACK_PREFIX_RE.sub("", stem).strip() or stem


def is_instrumental_track(meta: TrackMetadata) -> bool:
    return bool(_INSTRUMENTAL_RE.search(meta.title) or _INSTRUMENTAL_RE.search(meta.path.stem))


def probe_track_metadata(
    audio_path: Path,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> TrackMetadata:
    """Read artist, album, title, and duration using metaflac (FLAC) or ffprobe."""
    tags: dict[str, str] = {}
    duration_s: float | None = None

    metaflac_exe = which_fn("metaflac")
    if audio_path.suffix.lower() == ".flac" and metaflac_exe:
        proc = runner(
            [
                metaflac_exe,
                "--show-total-samples",
                "--show-sample-rate",
                "--show-tag=TITLE",
                "--show-tag=ARTIST",
                "--show-tag=ALBUMARTIST",
                "--show-tag=ALBUM",
                str(audio_path),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode == 0:
            lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
            nums: list[int] = []
            for ln in lines:
                if "=" in ln:
                    k, _, v = ln.partition("=")
                    key = k.strip().upper()
                    val = v.strip()
                    if val and key not in tags:
                        tags[key] = val
                elif ln.isdigit():
                    nums.append(int(ln))
            if len(nums) >= 2 and nums[1] > 0:
                duration_s = round(nums[0] / nums[1], 3)

    if duration_s is None or not tags.get("TITLE"):
        ffprobe_exe = which_fn("ffprobe")
        if ffprobe_exe:
            proc = runner(
                [
                    ffprobe_exe,
                    "-v",
                    "quiet",
                    "-print_format",
                    "json",
                    "-show_format",
                    str(audio_path),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            if proc.returncode == 0 and proc.stdout.strip():
                try:
                    info = json.loads(proc.stdout)
                    fmt = info.get("format") or {}
                    if duration_s is None and fmt.get("duration"):
                        duration_s = float(fmt["duration"])
                    for k, v in (fmt.get("tags") or {}).items():
                        uk = str(k).upper()
                        if str(v).strip() and uk not in tags:
                            tags[uk] = str(v).strip()
                except (ValueError, TypeError):
                    pass

    return TrackMetadata(
        path=audio_path,
        title=tags.get("TITLE") or _clean_stem_title(audio_path.stem),
        artist=tags.get("ARTIST") or tags.get("ALBUMARTIST") or "",
        album_artist=tags.get("ALBUMARTIST") or "",
        album=tags.get("ALBUM") or "",
        duration_s=duration_s,
    )


def _norm(text: str) -> str:
    return re.sub(r"\s+", " ", re.sub(r"[^\w\s]", "", text.lower())).strip()


def score_candidate(candidate: dict[str, object], meta: TrackMetadata, synced_only: bool = False) -> float:
    """Score an LRCLIB candidate by lyrics availability, metadata match, and duration proximity."""
    if bool(candidate.get("instrumental")):
        return -1000.0
    synced = str(candidate.get("syncedLyrics") or "").strip()
    plain = str(candidate.get("plainLyrics") or "").strip()
    if synced_only and not synced:
        return -1000.0
    if not synced and not plain:
        return -500.0

    score = 100.0 if synced else 40.0
    cand_title = _norm(str(candidate.get("trackName") or candidate.get("name") or ""))
    cand_artist = _norm(str(candidate.get("artistName") or ""))
    cand_album = _norm(str(candidate.get("albumName") or ""))
    want_title = _norm(_strip_title_variants(meta.title))
    want_raw_title = _norm(meta.title)
    want_artist = _norm(_artist_fallbacks(meta)[0] if _artist_fallbacks(meta) else (meta.artist or meta.album_artist))
    want_album = _norm(meta.album)

    if (want_title or want_raw_title) and cand_title:
        if cand_title == want_raw_title or cand_title == want_title:
            score += 40.0
        elif (want_title and (want_title in cand_title or cand_title in want_title)) or (
            want_raw_title and (want_raw_title in cand_title or cand_title in want_raw_title)
        ):
            score += 20.0
        else:
            score -= 25.0

    if want_artist and cand_artist:
        if cand_artist == want_artist:
            score += 30.0
        elif want_artist in cand_artist or cand_artist in want_artist:
            score += 18.0
        else:
            score -= 15.0

    if want_album and cand_album:
        if cand_album == want_album:
            score += 12.0
        elif want_album in cand_album or cand_album in want_album:
            score += 6.0

    cand_dur = candidate.get("duration")
    if meta.duration_s is not None and isinstance(cand_dur, (int, float)):
        diff = abs(float(cand_dur) - meta.duration_s)
        if diff <= 2.0:
            score += 25.0
        elif diff <= 4.0:
            score += 15.0
        elif diff <= 10.0:
            score -= 5.0
        else:
            score -= 35.0
    return score


class LrclibClient:
    """Minimal stdlib HTTP client for LRCLIB with v2->v1 fallback, throttle, and Retry-After."""

    def __init__(
        self,
        delay_s: float = 0.35,
        max_retries: int = 3,
        timeout_s: float = 15.0,
        opener: Callable[..., object] = urllib.request.urlopen,
        sleep_fn: Callable[[float], None] = time.sleep,
    ) -> None:
        self.delay_s = max(0.0, delay_s)
        self.max_retries = max(1, max_retries)
        self.timeout_s = timeout_s
        self._opener = opener
        self._sleep = sleep_fn
        self._last_req_at: float | None = None

    def _throttle(self) -> None:
        if self._last_req_at is not None and self.delay_s > 0:
            elapsed = time.monotonic() - self._last_req_at
            if elapsed < self.delay_s:
                self._sleep(self.delay_s - elapsed)
        self._last_req_at = time.monotonic()

    def _get_json(self, url: str) -> object:
        for attempt in range(self.max_retries):
            self._throttle()
            req = urllib.request.Request(url, headers={"User-Agent": LRCLIB_USER_AGENT, "Accept": "application/json"})
            try:
                with self._opener(req, timeout=self.timeout_s) as resp:  # type: ignore[attr-defined]
                    raw = resp.read().decode("utf-8")
                    return json.loads(raw)
            except urllib.error.HTTPError as exc:
                if exc.code == 429 and attempt + 1 < self.max_retries:
                    retry_after = exc.headers.get("Retry-After") if exc.headers else None
                    try:
                        wait_s = max(self.delay_s, float(retry_after)) if retry_after else 1.5 * (attempt + 1)
                    except ValueError:
                        wait_s = 1.5 * (attempt + 1)
                    self._sleep(min(wait_s, 30.0))
                    continue
                raise

    def search(self, track_name: str, artist_name: str = "", album_name: str = "") -> list[dict[str, object]]:
        params: dict[str, str] = {"track_name": track_name}
        if artist_name:
            params["artist_name"] = artist_name
        if album_name:
            params["album_name"] = album_name
        qs = urllib.parse.urlencode(params)
        for base in (LRCLIB_SEARCH_V2, LRCLIB_SEARCH_V1):
            try:
                data = self._get_json(f"{base}?{qs}")
                return [item for item in data if isinstance(item, dict)] if isinstance(data, list) else []
            except urllib.error.HTTPError as exc:
                if exc.code == 404 and base == LRCLIB_SEARCH_V2:
                    continue
                if exc.code == 404:
                    return []
                raise
        return []

    def get_by_id(self, record_id: int) -> dict[str, object] | None:
        try:
            data = self._get_json(f"{LRCLIB_GET_URL}/{record_id}")
            return data if isinstance(data, dict) else None
        except urllib.error.HTTPError as exc:
            if exc.code == 404:
                return None
            raise


def _pick_lyrics_text(record: dict[str, object], synced_only: bool) -> tuple[str | None, bool]:
    synced = str(record.get("syncedLyrics") or "").strip()
    if synced:
        return synced.replace("\r\n", "\n").replace("\r", "\n") + "\n", True
    if not synced_only:
        plain = str(record.get("plainLyrics") or "").strip()
        if plain:
            return plain.replace("\r\n", "\n").replace("\r", "\n") + "\n", False
    return None, False


def fetch_lyrics_for_directory(
    source_dir: Path,
    dry_run: bool = False,
    overwrite: bool = False,
    synced_only: bool = False,
    delay_s: float = 0.35,
    client: LrclibClient | None = None,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
    which_fn: Callable[[str], str | None] = shutil.which,
) -> LyricsResult:
    """Fetch UTF-8 .lrc sidecars from LRCLIB for audio files under source_dir."""
    root = Path(source_dir)
    if not root.is_dir():
        raise FileNotFoundError(f"Source directory not found: {root}")

    api = client or LrclibClient(delay_s=delay_s)
    fetched: list[str] = []
    skipped_existing: list[str] = []
    skipped_instrumental: list[str] = []
    not_found: list[str] = []
    errors: list[str] = []

    for audio in find_audio_files(root):
        rel_audio = str(audio.relative_to(root))
        lrc_path = audio.with_suffix(".lrc")
        if lrc_path.is_file() and not overwrite:
            skipped_existing.append(rel_audio)
            continue

        meta = probe_track_metadata(audio, runner=runner, which_fn=which_fn)
        if is_instrumental_track(meta):
            skipped_instrumental.append(rel_audio)
            continue

        try:
            clean_title = _strip_title_variants(meta.title)
            artists = _artist_fallbacks(meta)
            primary_artist = artists[0] if artists else ""

            queries: list[tuple[str, str, str]] = [(meta.title, primary_artist, meta.album)]
            if primary_artist:
                queries.append((meta.title, primary_artist, ""))
            if clean_title != meta.title:
                if primary_artist:
                    queries.append((clean_title, primary_artist, meta.album))
                    queries.append((clean_title, primary_artist, ""))
                else:
                    queries.append((clean_title, "", ""))
            for alt_artist in artists[1:]:
                queries.append((meta.title, alt_artist, ""))
                if clean_title != meta.title:
                    queries.append((clean_title, alt_artist, ""))
            if not primary_artist:
                queries.append((meta.title, "", ""))

            dedup_queries: list[tuple[str, str, str]] = []
            seen_q: set[tuple[str, str, str]] = set()
            for q in queries:
                if q not in seen_q:
                    seen_q.add(q)
                    dedup_queries.append(q)

            best: dict[str, object] | None = None
            best_score = -1000.0
            for q_title, q_artist, q_album in dedup_queries:
                candidates = api.search(q_title, q_artist, q_album)
                if not candidates:
                    continue
                ranked = sorted(candidates, key=lambda c: score_candidate(c, meta, synced_only=synced_only), reverse=True)
                top = ranked[0]
                top_score = score_candidate(top, meta, synced_only=synced_only)
                if top_score < 0:
                    rec_id = top.get("id")
                    if isinstance(rec_id, int):
                        full = api.get_by_id(rec_id)
                        if full is not None:
                            top = full
                            top_score = score_candidate(top, meta, synced_only=synced_only)
                if top_score > best_score:
                    best = top
                    best_score = top_score
                if best_score >= 100.0:
                    break

            if best is None or best_score < 0:
                not_found.append(rel_audio)
                continue

            text, _ = _pick_lyrics_text(best, synced_only=synced_only)
            if text is None and isinstance(best.get("id"), int):
                full = api.get_by_id(int(best["id"]))
                if full is not None:
                    text, _ = _pick_lyrics_text(full, synced_only=synced_only)
            if text is None:
                not_found.append(rel_audio)
                continue

            rel_lrc = str(lrc_path.relative_to(root))
            if not dry_run:
                lrc_path.write_text(text, encoding="utf-8", newline="\n")
            fetched.append(rel_lrc)
        except Exception as exc:
            errors.append(f"{rel_audio}: {exc}")

    return LyricsResult(
        source_dir=str(root),
        fetched=fetched,
        skipped_existing=skipped_existing,
        skipped_instrumental=skipped_instrumental,
        not_found=not_found,
        errors=errors,
        dry_run=dry_run,
    )
