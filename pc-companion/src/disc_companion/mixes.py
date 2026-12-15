"""Deterministic Auto-Mix .m3u synthesizer for diskOS-turbo."""

from __future__ import annotations

import random
import subprocess
import time
from collections import defaultdict
from collections.abc import Callable
from pathlib import Path

from .models import AffinityWeights, DeviceTarget, HistoryEntry, MixConfig, MixPlaylist, TrackFeatures, TrackInfo
from .takeout import normalize_key, score_track_affinity


def parse_history_tsv(text: str) -> list[HistoryEntry]:
    """Parse /usr/data/discfw/history.tsv lines into HistoryEntry models."""
    out: list[HistoryEntry] = []
    for raw in text.splitlines():
        line = raw.strip("\r\n")
        if not line:
            continue
        cols = line.split("\t")
        if len(cols) < 8:
            continue
        try:
            ts = int(cols[0])
            ms = int(cols[7])
        except ValueError:
            continue
        uri = cols[1].strip()
        if not uri or ts < 0 or ms < 0:
            continue
        out.append(
            HistoryEntry(
                ts=ts,
                uri=uri,
                artist=cols[2],
                album=cols[3],
                title=cols[4],
                genre=cols[5],
                date=cols[6],
                ms_played=ms,
            )
        )
    return out


def load_history_tsv(path: Path) -> list[HistoryEntry]:
    if not path.exists():
        return []
    return parse_history_tsv(path.read_text(encoding="utf-8", errors="replace"))


def parse_favorites_txt(text: str) -> list[str]:
    """Parse /usr/data/discfw/favorites.txt into deduplicated URIs preserving order."""
    seen: set[str] = set()
    out: list[str] = []
    for raw in text.splitlines():
        uri = raw.strip()
        if uri and uri not in seen:
            seen.add(uri)
            out.append(uri)
    return out


def load_favorites_txt(path: Path) -> list[str]:
    if not path.exists():
        return []
    return parse_favorites_txt(path.read_text(encoding="utf-8", errors="replace"))


def _interleave_by_artist(
    scored_tracks: list[tuple[TrackInfo, float]],
    limit: int,
    rng: random.Random,
) -> list[str]:
    """Pick up to `limit` URIs while avoiding consecutive tracks by the same artist."""
    if not scored_tracks or limit <= 0:
        return []

    # Deterministic small jitter within tiny tie bands, preserving primary ranking
    buckets: dict[str, list[tuple[TrackInfo, float]]] = defaultdict(list)
    for track, score in scored_tracks:
        key = normalize_key(track.effective_artist) or track.uri
        buckets[key].append((track, score))

    # Order artists by their top track score (desc) then artist key (asc)
    artist_order = sorted(
        buckets.keys(),
        key=lambda k: (-buckets[k][0][1], k),
    )

    result: list[str] = []
    last_artist: str | None = None
    while len(result) < limit:
        picked_round = False
        # Rotate slightly on later rounds only among equal-score tiers
        for a in list(artist_order):
            q = buckets[a]
            if not q:
                continue
            if a == last_artist and any(buckets[o] for o in artist_order if o != a):
                continue
            track, _ = q.pop(0)
            result.append(track.uri)
            last_artist = a
            picked_round = True
            if len(result) >= limit:
                break
        if not picked_round:
            # Remaining tracks all belong to last_artist
            for a in artist_order:
                while buckets[a] and len(result) < limit:
                    result.append(buckets[a].pop(0)[0].uri)
            break
        # Keep deterministic ordering; use rng only if needed for tie-breaking (noop here)
        _ = rng
    return result


def _smooth_order_by_features(
    uris: list[str],
    cat_by_uri: dict[str, TrackInfo],
    features: dict[str, TrackFeatures],
) -> list[str]:
    """Reorder selected tracks greedily for smooth BPM/energy transitions and artist spacing."""
    if len(uris) < 3:
        return uris
    covered = [u for u in uris if u in features]
    if len(covered) < 2:
        return uris

    remaining = list(uris)
    ordered = [remaining.pop(0)]
    while remaining:
        cur_uri = ordered[-1]
        cur_f = features.get(cur_uri)
        cur_t = cat_by_uri.get(cur_uri)
        cur_artist = normalize_key(cur_t.effective_artist) if cur_t else ""

        best_idx = 0
        best_cost = float("inf")
        for i, cand_uri in enumerate(remaining):
            cand_f = features.get(cand_uri)
            cand_t = cat_by_uri.get(cand_uri)
            cand_artist = normalize_key(cand_t.effective_artist) if cand_t else ""
            same_artist = 2.5 if (cur_artist and cand_artist == cur_artist) else 0.0
            if cur_f is not None and cand_f is not None:
                cost = abs(cur_f.bpm - cand_f.bpm) / 40.0 + abs(cur_f.energy - cand_f.energy) * 2.0 + same_artist
            else:
                cost = 1.5 + same_artist
            cost += i * 1e-4
            if cost < best_cost:
                best_cost = cost
                best_idx = i
        ordered.append(remaining.pop(best_idx))
    return ordered


def generate_mixes(
    catalog: list[TrackInfo],
    history: list[HistoryEntry],
    favorites: list[str],
    config: MixConfig | None = None,
    affinity: AffinityWeights | None = None,
    features: dict[str, TrackFeatures] | None = None,
) -> list[MixPlaylist]:
    """Synthesize Daily Mix, Heavy Rotation, Forgotten Gems, and Favorites .m3u playlists."""
    cfg = config or MixConfig()
    rng = random.Random(cfg.seed)
    now_ts = cfg.now_ts if cfg.now_ts is not None else (max((h.ts for h in history), default=int(time.time())))

    cat_by_uri = {t.uri: t for t in catalog}
    catalog_present = bool(catalog)

    # Aggregate play counts & recency per URI
    play_counts: dict[str, int] = defaultdict(int)
    last_played: dict[str, int] = {}
    artist_plays: dict[str, float] = defaultdict(float)
    genre_plays: dict[str, float] = defaultdict(float)

    for h in history:
        play_counts[h.uri] += 1
        if h.ts > last_played.get(h.uri, -1):
            last_played[h.uri] = h.ts
        a = normalize_key(h.artist)
        g = normalize_key(h.genre)
        if a:
            artist_plays[a] += 1.0
        if g:
            genre_plays[g] += 1.0

    fav_set = set(favorites)
    for uri in favorites:
        t = cat_by_uri.get(uri)
        if t:
            a = normalize_key(t.effective_artist)
            g = normalize_key(t.genre)
            if a:
                artist_plays[a] += 3.0
            if g:
                genre_plays[g] += 1.5

    # 1. Favorites
    fav_uris = [u for u in favorites if (not catalog_present or u in cat_by_uri)]

    # 2. Heavy Rotation
    ranked_hist = [
        u for u in play_counts if (not catalog_present or u in cat_by_uri)
    ]
    ranked_hist.sort(key=lambda u: (-play_counts[u], -last_played.get(u, 0), u))
    heavy_uris = ranked_hist[: cfg.heavy_rotation_size]
    if not heavy_uris and affinity and catalog:
        # Cold-start Day-1 Heavy Rotation from Takeout affinity
        scored_cold = [
            (t, score_track_affinity(t, affinity))
            for t in catalog
        ]
        scored_cold = [x for x in scored_cold if x[1] > 0.0]
        scored_cold.sort(key=lambda x: (-x[1], x[0].uri))
        heavy_uris = [t.uri for t, _ in scored_cold[: cfg.heavy_rotation_size]]

    # 3. Forgotten Gems
    cutoff_ts = now_ts - cfg.forgotten_min_age_days * 86400
    forgotten_uris = [
        u
        for u, lp in last_played.items()
        if lp <= cutoff_ts and (not catalog_present or u in cat_by_uri)
    ]
    forgotten_uris.sort(key=lambda u: (-play_counts[u], last_played[u], u))
    forgotten_uris = forgotten_uris[: cfg.forgotten_gems_size]

    # 4. Daily Mix
    recent_uris = sorted(last_played.keys(), key=lambda u: (-last_played[u], u))[: cfg.recent_exclude_count]
    recent_set = set(recent_uris)

    pool = catalog if catalog else [
        TrackInfo(uri=u, artist="", title="") for u in sorted(set(play_counts) | fav_set)
    ]
    candidates = [t for t in pool if t.uri not in recent_set]
    if len(candidates) < min(cfg.daily_mix_size, len(pool)):
        candidates = list(pool)

    scored_daily: list[tuple[TrackInfo, float]] = []
    for t in candidates:
        score = 0.0
        if t.uri in fav_set:
            score += 4.0
        score += min(5.0, float(play_counts.get(t.uri, 0))) * 0.8
        a = normalize_key(t.effective_artist)
        g = normalize_key(t.genre)
        if a and a in artist_plays:
            score += artist_plays[a] * 0.6
        if g and g in genre_plays:
            score += genre_plays[g] * 0.35
        if affinity is not None:
            score += score_track_affinity(t, affinity) * 0.5
        # Small deterministic tie-breaker
        score += rng.random() * 1e-4
        scored_daily.append((t, score))

    scored_daily.sort(key=lambda item: (-item[1], item[0].uri))
    daily_uris = _interleave_by_artist(scored_daily, cfg.daily_mix_size, rng)
    if features:
        daily_uris = _smooth_order_by_features(daily_uris, cat_by_uri, features)

    return [
        MixPlaylist(name="Daily Mix", filename="Daily Mix.m3u", uris=daily_uris),
        MixPlaylist(name="Heavy Rotation", filename="Heavy Rotation.m3u", uris=heavy_uris),
        MixPlaylist(name="Forgotten Gems", filename="Forgotten Gems.m3u", uris=forgotten_uris),
        MixPlaylist(name="Favorites", filename="Favorites.m3u", uris=fav_uris),
    ]


def write_playlists(playlists: list[MixPlaylist], out_dir: Path) -> list[Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    written: list[Path] = []
    for pl in playlists:
        dest = out_dir / pl.filename
        dest.write_text(pl.to_m3u(), encoding="utf-8")
        written.append(dest)
    return written


def pull_device_data(
    target: DeviceTarget,
    dest_dir: Path,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> tuple[Path | None, Path | None]:
    """Pull history.tsv and favorites.txt from the DISC over SSH/SCP."""
    dest_dir.mkdir(parents=True, exist_ok=True)
    results: list[Path | None] = []
    for name in ("history.tsv", "favorites.txt"):
        local = dest_dir / name
        remote = f"{target.ssh_user}@{target.host}:{target.remote_data_dir}/{name}"
        proc = runner(["scp", "-q", remote, str(local)], capture_output=True, text=True, check=False)
        results.append(local if proc.returncode == 0 and local.exists() else None)
    return results[0], results[1]


def push_playlists(
    playlists: list[MixPlaylist],
    target: DeviceTarget,
    local_dir: Path,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[str]:
    """Write .m3u playlists locally and upload them to the DISC playlist directory."""
    written = write_playlists(playlists, local_dir)
    if not written:
        return []
    remote_dir = f"{target.ssh_user}@{target.host}:{target.remote_playlist_dir}/"
    cmd = ["scp", "-q", *[str(p) for p in written], remote_dir]
    proc = runner(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"scp failed ({proc.returncode}): {proc.stderr.strip()}")
    return [p.name for p in written]
