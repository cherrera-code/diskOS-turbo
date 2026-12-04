"""Streaming Google Takeout YouTube Music history parser & cold-start affinity scorer."""

from __future__ import annotations

import html
import json
import re
import unicodedata
import zipfile
from collections.abc import Iterable, Iterator
from datetime import datetime, timezone
from pathlib import Path
from typing import BinaryIO

from .models import AffinityWeights, TakeoutPlay, TrackInfo

_CHUNK_BYTES = 1024 * 1024
_CELL_SPLIT = '<div class="outer-cell '
_WATCH_RE = re.compile(
    r'Watched[\s\xa0]+<a\s+href="https?://(?:music\.)?youtube\.com/watch\?v=([^"&]+)"[^>]*>(.*?)</a>',
    re.S,
)
_CHANNEL_RE = re.compile(
    r'<a\s+href="https?://www\.youtube\.com/channel/[^"]*"[^>]*>(.*?)</a>',
    re.S,
)
_DATE_RE = re.compile(
    r"([A-Z][a-z]{2}\s+\d{1,2},\s+\d{4},\s+\d{1,2}:\d{2}:\d{2}[\s\u202f\xa0]+(?:AM|PM))(?:\s+[A-Z]{2,5})?",
)
_TOPIC_SUFFIX_RE = re.compile(r"\s*-\s*Topic\s*$", re.I)
_NOISE_SUFFIX_RE = re.compile(
    r"\s*[\(\[](?:official\s+(?:audio|video|music\s+video|lyric\s+video)|lyrics?|remastered(?:\s+\d{4})?|audio|hd|hq|feat\.?[^\)\]]*)[\)\]]",
    re.I,
)
_NON_ALNUM_RE = re.compile(r"[^a-z0-9]+")
_GENERIC_ARTISTS = {"", "release", "various artists", "unknown artist"}


def normalize_key(text: str) -> str:
    """Normalize artist/title text for deterministic cross-catalog matching."""
    if not text:
        return ""
    s = unicodedata.normalize("NFKC", text)
    s = s.replace("\u2019", "'").replace("\u2018", "'").replace("\u201c", '"').replace("\u201d", '"')
    s = _TOPIC_SUFFIX_RE.sub("", s)
    s = _NOISE_SUFFIX_RE.sub("", s)
    s = s.lower()
    s = _NON_ALNUM_RE.sub(" ", s).strip()
    return s


def _clean_artist(raw: str) -> str:
    cleaned = _TOPIC_SUFFIX_RE.sub("", html.unescape(raw).strip()).strip()
    return cleaned


def _parse_html_date(raw: str) -> datetime | None:
    norm = raw.replace("\u202f", " ").replace("\xa0", " ").strip()
    norm = re.sub(r"\s+", " ", norm)
    try:
        return datetime.strptime(norm, "%b %d, %Y, %I:%M:%S %p").replace(tzinfo=timezone.utc)
    except ValueError:
        return None


def _parse_iso_date(raw: str | None) -> datetime | None:
    if not raw:
        return None
    try:
        dt = datetime.fromisoformat(raw.replace("Z", "+00:00"))
        return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)
    except ValueError:
        return None


def _parse_html_cell(cell: str, only_music: bool = True) -> TakeoutPlay | None:
    is_ytm = ">YouTube Music<" in cell or "music.youtube.com/watch?v=" in cell
    if only_music and not is_ytm:
        return None
    m_watch = _WATCH_RE.search(cell)
    if not m_watch:
        return None
    video_id = html.unescape(m_watch.group(1)).strip()
    title = html.unescape(m_watch.group(2)).strip()
    if not title:
        return None
    m_chan = _CHANNEL_RE.search(cell, m_watch.end())
    artist = _clean_artist(m_chan.group(1)) if m_chan else ""
    date_search_start = m_chan.end() if m_chan else m_watch.end()
    m_date = _DATE_RE.search(cell, date_search_start)
    watched_at = _parse_html_date(m_date.group(1)) if m_date else None
    return TakeoutPlay(
        title=title,
        artist=artist,
        video_id=video_id,
        watched_at=watched_at,
        source="youtube_music" if is_ytm else "youtube",
    )


def iter_html_stream(stream: BinaryIO, only_music: bool = True) -> Iterator[TakeoutPlay]:
    """Stream-parse a Takeout watch-history.html file in 1 MiB chunks."""
    buf = ""
    while True:
        chunk = stream.read(_CHUNK_BYTES)
        if not chunk:
            break
        text = buf + chunk.decode("utf-8", errors="replace")
        parts = text.split(_CELL_SPLIT)
        buf = parts[-1]
        for cell in parts[:-1]:
            play = _parse_html_cell(cell, only_music=only_music)
            if play is not None:
                yield play
    if buf:
        play = _parse_html_cell(buf, only_music=only_music)
        if play is not None:
            yield play


def iter_json_stream(stream: BinaryIO, only_music: bool = True) -> Iterator[TakeoutPlay]:
    """Parse Takeout watch-history.json fallback format."""
    data = json.load(stream)
    if not isinstance(data, list):
        return
    for item in data:
        if not isinstance(item, dict):
            continue
        header = str(item.get("header", ""))
        title_url = str(item.get("titleUrl", ""))
        is_ytm = "YouTube Music" in header or "music.youtube.com" in title_url
        if only_music and not is_ytm:
            continue
        title = str(item.get("title", "")).strip()
        if title.startswith("Watched "):
            title = title[len("Watched ") :].strip()
        if not title:
            continue
        subs = item.get("subtitles") or []
        raw_artist = str(subs[0].get("name", "")) if subs and isinstance(subs[0], dict) else ""
        artist = _clean_artist(raw_artist)
        vid = ""
        if "watch?v=" in title_url:
            vid = title_url.split("watch?v=", 1)[1].split("&", 1)[0]
        yield TakeoutPlay(
            title=title,
            artist=artist,
            video_id=vid,
            watched_at=_parse_iso_date(item.get("time")),
            source="youtube_music" if is_ytm else "youtube",
        )


def iter_takeout_plays(path: Path, only_music: bool = True) -> Iterator[TakeoutPlay]:
    """Yield TakeoutPlay entries from a Takeout .zip archive, .html, or .json file."""
    path = Path(path)
    if path.suffix.lower() == ".zip":
        with zipfile.ZipFile(path, "r") as zf:
            names = zf.namelist()
            html_members = [n for n in names if n.lower().endswith("watch-history.html")]
            json_members = [n for n in names if n.lower().endswith("watch-history.json")]
            if html_members:
                with zf.open(html_members[0], "r") as fp:
                    yield from iter_html_stream(fp, only_music=only_music)
            elif json_members:
                with zf.open(json_members[0], "r") as fp:
                    yield from iter_json_stream(fp, only_music=only_music)
            else:
                raise FileNotFoundError(f"No watch-history.html or watch-history.json found in {path}")
    elif path.suffix.lower() == ".json":
        with path.open("rb") as fp:
            yield from iter_json_stream(fp, only_music=only_music)
    else:
        with path.open("rb") as fp:
            yield from iter_html_stream(fp, only_music=only_music)


def compute_affinity(
    plays: Iterable[TakeoutPlay],
    half_life_days: float = 180.0,
    now: datetime | None = None,
) -> AffinityWeights:
    """Compute deterministic recency-decayed artist and track affinity weights."""
    play_list = list(plays)
    if not play_list:
        return AffinityWeights()

    if now is None:
        dated = [p.watched_at for p in play_list if p.watched_at is not None]
        ref_now = max(dated) if dated else datetime(2026, 1, 1, tzinfo=timezone.utc)
    else:
        ref_now = now if now.tzinfo else now.replace(tzinfo=timezone.utc)

    artist_w: dict[str, float] = {}
    track_w: dict[str, float] = {}
    title_w: dict[str, float] = {}

    for p in play_list:
        if p.watched_at is not None and half_life_days > 0:
            age_days = max(0.0, (ref_now - p.watched_at).total_seconds() / 86400.0)
            weight = 0.5 ** (age_days / half_life_days)
        else:
            weight = 1.0

        na = normalize_key(p.artist)
        nt = normalize_key(p.title)
        if na and na not in _GENERIC_ARTISTS:
            artist_w[na] = artist_w.get(na, 0.0) + weight
            if nt:
                tk = f"{na}::{nt}"
                track_w[tk] = track_w.get(tk, 0.0) + weight
        if nt:
            title_w[nt] = title_w.get(nt, 0.0) + weight

    artist_w = {k: round(v, 6) for k, v in sorted(artist_w.items(), key=lambda kv: (-kv[1], kv[0]))}
    track_w = {k: round(v, 6) for k, v in sorted(track_w.items(), key=lambda kv: (-kv[1], kv[0]))}
    title_w = {k: round(v, 6) for k, v in sorted(title_w.items(), key=lambda kv: (-kv[1], kv[0]))}

    return AffinityWeights(
        artist_weights=artist_w,
        track_weights=track_w,
        title_weights=title_w,
        total_plays=len(play_list),
        unique_artists=len(artist_w),
        unique_tracks=len(track_w) if track_w else len(title_w),
    )


def score_track_affinity(track: TrackInfo, affinity: AffinityWeights) -> float:
    """Score an MPD catalog track against Takeout cold-start affinity weights."""
    na = normalize_key(track.effective_artist)
    nt = normalize_key(track.title)
    score = 0.0
    if na and nt:
        tk = f"{na}::{nt}"
        if tk in affinity.track_weights:
            score += 3.0 * affinity.track_weights[tk]
    if na and na in affinity.artist_weights:
        score += 1.0 * affinity.artist_weights[na]
    if score == 0.0 and nt and nt in affinity.title_weights:
        score += 0.75 * affinity.title_weights[nt]
    return round(score, 6)


def match_catalog_affinity(
    catalog: list[TrackInfo],
    affinity: AffinityWeights,
) -> list[tuple[TrackInfo, float]]:
    """Return catalog tracks with positive affinity score, sorted deterministically."""
    scored: list[tuple[TrackInfo, float]] = []
    for t in catalog:
        s = score_track_affinity(t, affinity)
        if s > 0.0:
            scored.append((t, s))
    scored.sort(key=lambda item: (-item[1], item[0].uri))
    return scored
