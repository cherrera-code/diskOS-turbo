"""Deterministic Auto-Mix .m3u synthesizer for diskOS-turbo."""

from __future__ import annotations

import base64
import binascii
import os
import random
import re
import shlex
import subprocess
import time
from collections import defaultdict
from collections.abc import Callable
from pathlib import Path

from .ingest import default_disc_sh_path
from .models import AffinityWeights, DeviceTarget, HistoryEntry, MixConfig, MixPlaylist, TrackFeatures, TrackInfo
from .takeout import normalize_key, score_track_affinity

_DISC_SH_RC_RE = re.compile(r"^\[(?:rc=(\d+)|TIMEOUT)\]$")
_MPC_CATALOG_FMT = r"%file%\t%artist%\t%albumartist%\t%album%\t%title%\t%genre%\t%date%"


def resolve_seed(seed: int | str, now_ts: int | None = None) -> int:
    """Resolve an integer seed or 'daily' (local YYYYMMDD integer)."""
    if isinstance(seed, bool):
        raise ValueError(f"Invalid seed {seed!r}: expected an integer or 'daily'")
    if isinstance(seed, int):
        return seed
    cleaned = seed.strip().lower()
    if cleaned == "daily":
        lt = time.localtime(now_ts) if now_ts is not None else time.localtime()
        return lt.tm_year * 10000 + lt.tm_mon * 100 + lt.tm_mday
    try:
        return int(cleaned)
    except ValueError as exc:
        raise ValueError(f"Invalid seed {seed!r}: expected an integer or 'daily'") from exc


def mix_rng_seed(seed: int, salt: int = 0) -> int:
    """Mix a base seed with a remix salt using the golden-ratio constant (matches on-device mix.c)."""
    if salt == 0:
        return seed
    mixed = ((seed & 0xFFFFFFFF) ^ ((salt * 0x9E3779B9) & 0xFFFFFFFF)) & 0xFFFFFFFF
    return mixed or 1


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


def parse_mpc_catalog_tsv(text: str) -> list[TrackInfo]:
    """Parse tab-separated `mpc -f '%file%\\t%artist%\\t%albumartist%\\t%album%\\t%title%\\t%genre%\\t%date%' listall` output."""
    tracks: list[TrackInfo] = []
    seen: set[str] = set()
    for raw in text.splitlines():
        line = raw.strip("\r\n")
        if not line or "\t" not in line:
            continue
        cols = line.split("\t")
        if len(cols) < 7:
            cols.extend([""] * (7 - len(cols)))
        uri = cols[0].strip()
        if not uri or uri in seen:
            continue
        seen.add(uri)
        tracks.append(
            TrackInfo(
                uri=uri,
                artist=cols[1].strip(),
                album_artist=cols[2].strip(),
                album=cols[3].strip(),
                title=cols[4].strip(),
                genre=cols[5].strip(),
                date=cols[6].strip(),
            )
        )
    return tracks


def _strip_disc_sh_output(stdout: str) -> tuple[str, int | None]:
    """Strip disc-sh '$ <cmd>' and '[rc=<n>]' / '[TIMEOUT]' wrapper lines."""
    body_lines: list[str] = []
    remote_rc: int | None = None
    for raw in stdout.splitlines():
        line = raw.rstrip("\r")
        if line.startswith("$ "):
            continue
        match = _DISC_SH_RC_RE.match(line.strip())
        if match:
            remote_rc = int(match.group(1)) if match.group(1) is not None else -1
            continue
        body_lines.append(line)
    return "\n".join(body_lines), remote_rc


def _energy_tempo_score(feat: TrackFeatures) -> float:
    """Compute unified energy/tempo score matching on-device C mix.c."""
    tempo_norm = max(0.0, min(1.0, (feat.bpm - 60.0) / 130.0))
    return feat.energy * 0.65 + tempo_norm * 0.35


def _interleave_by_artist(
    scored_tracks: list[tuple[TrackInfo, float]],
    limit: int,
    rng: random.Random,
) -> list[str]:
    """Pick up to `limit` URIs while avoiding consecutive tracks by the same artist."""
    if not scored_tracks or limit <= 0:
        return []

    buckets: dict[str, list[tuple[TrackInfo, float]]] = defaultdict(list)
    for track, score in scored_tracks:
        key = normalize_key(track.effective_artist) or track.uri
        buckets[key].append((track, score))

    artist_order = sorted(
        buckets.keys(),
        key=lambda k: (-buckets[k][0][1], k),
    )

    result: list[str] = []
    last_artist: str | None = None
    while len(result) < limit:
        picked_round = False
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
            for a in artist_order:
                while buckets[a] and len(result) < limit:
                    result.append(buckets[a].pop(0)[0].uri)
            break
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


def _build_daily_mix(
    pool: list[TrackInfo],
    cat_by_uri: dict[str, TrackInfo],
    play_counts: dict[str, int],
    artist_plays: dict[str, float],
    genre_plays: dict[str, float],
    fav_set: set[str],
    recent_set: set[str],
    cfg: MixConfig,
    affinity: AffinityWeights | None,
    features: dict[str, TrackFeatures] | None,
    rng: random.Random,
) -> list[str]:
    """Build Daily Mix with ~70% taste / ~30% unplayed discovery blend, artist-interleaved & BPM-smoothed."""
    candidates = [t for t in pool if t.uri not in recent_set]
    if len(candidates) < min(cfg.daily_mix_size, len(pool)):
        candidates = list(pool)
    if not candidates:
        return []

    target_n = min(cfg.daily_mix_size, len(candidates))
    disc_target = min(target_n, max(0, int(round(target_n * cfg.discovery_ratio))))
    taste_target = target_n - disc_target

    taste_scores: dict[str, float] = {}
    disc_scores: dict[str, float] = {}
    cand_by_uri = {t.uri: t for t in candidates}

    for t in candidates:
        t_score = 0.0
        if t.uri in fav_set:
            t_score += 4.0
        t_score += min(5.0, float(play_counts.get(t.uri, 0))) * 0.8
        a = normalize_key(t.effective_artist)
        g = normalize_key(t.genre)
        if a and a in artist_plays:
            t_score += artist_plays[a] * 0.6
        if g and g in genre_plays:
            t_score += genre_plays[g] * 0.35
        if affinity is not None:
            t_score += score_track_affinity(t, affinity) * 0.5
        t_score += rng.random() * 0.8
        taste_scores[t.uri] = t_score

        d_score = 0.0
        if a and a in artist_plays:
            d_score += min(3.0, artist_plays[a]) * 0.25
        if g and g in genre_plays:
            d_score += min(3.0, genre_plays[g]) * 0.20
        if affinity is not None:
            d_score += min(4.0, score_track_affinity(t, affinity)) * 0.25
        d_score += rng.random() * 1.5
        disc_scores[t.uri] = d_score

    played_or_fav = [t for t in candidates if play_counts.get(t.uri, 0) > 0 or t.uri in fav_set]
    taste_cands = played_or_fav if played_or_fav else list(candidates)
    scored_taste = sorted(((t, taste_scores[t.uri]) for t in taste_cands), key=lambda item: (-item[1], item[0].uri))
    selected_uris = _interleave_by_artist(scored_taste, taste_target, rng)
    selected_set = set(selected_uris)

    if disc_target > 0:
        unplayed_nonfav = [
            t for t in candidates if play_counts.get(t.uri, 0) == 0 and t.uri not in fav_set and t.uri not in selected_set
        ]
        unplayed_any = [t for t in candidates if play_counts.get(t.uri, 0) == 0 and t.uri not in selected_set]
        disc_cands = unplayed_nonfav if len(unplayed_nonfav) >= disc_target else unplayed_any
        scored_disc = sorted(((t, disc_scores[t.uri]) for t in disc_cands), key=lambda item: (-item[1], item[0].uri))
        disc_picks = _interleave_by_artist(scored_disc, disc_target, rng)
        selected_uris.extend(disc_picks)
        selected_set.update(disc_picks)

    if len(selected_uris) < target_n:
        rem_taste = sorted(
            ((t, taste_scores[t.uri]) for t in candidates if t.uri not in selected_set),
            key=lambda item: (-item[1], item[0].uri),
        )
        fill = _interleave_by_artist(rem_taste, target_n - len(selected_uris), rng)
        selected_uris.extend(fill)

    combined_scored = sorted(
        ((cand_by_uri[u], taste_scores[u]) for u in selected_uris),
        key=lambda item: (-item[1], item[0].uri),
    )
    daily_uris = _interleave_by_artist(combined_scored, target_n, rng)
    if features:
        daily_uris = _smooth_order_by_features(daily_uris, cat_by_uri, features)
    return daily_uris


def _build_discovery_mix(
    pool: list[TrackInfo],
    cat_by_uri: dict[str, TrackInfo],
    play_counts: dict[str, int],
    artist_plays: dict[str, float],
    genre_plays: dict[str, float],
    recent_set: set[str],
    cfg: MixConfig,
    affinity: AffinityWeights | None,
    features: dict[str, TrackFeatures] | None,
    rng: random.Random,
) -> list[str]:
    """Build Discovery Mix prioritizing unplayed tracks, falling back to least-played."""
    if not pool:
        return []
    target_n = min(cfg.discovery_mix_size, len(pool))
    unplayed = [t for t in pool if play_counts.get(t.uri, 0) == 0]
    played = [t for t in pool if play_counts.get(t.uri, 0) > 0]

    def _disc_bonus(t: TrackInfo) -> float:
        bonus = 0.0
        a = normalize_key(t.effective_artist)
        g = normalize_key(t.genre)
        if a and a in artist_plays:
            bonus += min(3.0, artist_plays[a]) * 0.20
        if g and g in genre_plays:
            bonus += min(3.0, genre_plays[g]) * 0.15
        if affinity is not None:
            bonus += min(4.0, score_track_affinity(t, affinity)) * 0.20
        return bonus

    scored_unplayed = [
        (t, 100.0 + _disc_bonus(t) + rng.random() * 2.0)
        for t in unplayed
    ]
    scored_unplayed.sort(key=lambda item: (-item[1], item[0].uri))
    selected = _interleave_by_artist(scored_unplayed, target_n, rng)

    if len(selected) < target_n and played:
        scored_played = [
            (
                t,
                -float(play_counts[t.uri]) * 10.0
                - (1.5 if t.uri in recent_set else 0.0)
                + _disc_bonus(t)
                + rng.random() * 1.5,
            )
            for t in played
        ]
        scored_played.sort(key=lambda item: (-item[1], item[0].uri))
        selected_set = set(selected)
        extra_cands = [(t, s) for t, s in scored_played if t.uri not in selected_set]
        extra = _interleave_by_artist(extra_cands, target_n - len(selected), rng)
        if selected and extra:
            last_t = cat_by_uri.get(selected[-1])
            last_a = normalize_key(last_t.effective_artist) if last_t else ""
            first_t = cat_by_uri.get(extra[0])
            first_a = normalize_key(first_t.effective_artist) if first_t else ""
            if last_a and first_a == last_a:
                for idx in range(1, len(extra)):
                    cand_t = cat_by_uri.get(extra[idx])
                    cand_a = normalize_key(cand_t.effective_artist) if cand_t else ""
                    if cand_a != last_a:
                        extra[0], extra[idx] = extra[idx], extra[0]
                        break
        selected.extend(extra)

    if features:
        selected = _smooth_order_by_features(selected, cat_by_uri, features)
    return selected


def _build_mood_mixes(
    pool: list[TrackInfo],
    cat_by_uri: dict[str, TrackInfo],
    fav_set: set[str],
    recent_set: set[str],
    cfg: MixConfig,
    features: dict[str, TrackFeatures],
    rng: random.Random,
) -> list[MixPlaylist]:
    """Build quantile-adaptive High Energy (top ~40%) and Chill & Mellow (bottom ~35%) mixes."""
    featured = [(t, _energy_tempo_score(features[t.uri])) for t in pool if t.uri in features]
    if len(featured) < 2:
        return []

    desc = sorted(featured, key=lambda item: (-item[1], item[0].uri))
    asc = sorted(featured, key=lambda item: (item[1], item[0].uri))

    n_high = max(1, int(round(len(desc) * 0.40)))
    n_chill = max(1, int(round(len(asc) * 0.35)))

    high_pool = desc[:n_high]
    high_non_recent = [x for x in high_pool if x[0].uri not in recent_set]
    if len(high_non_recent) >= min(cfg.mood_mix_size, len(high_pool)):
        high_pool = high_non_recent
    scored_high = [
        (t, score + (0.25 if t.uri in fav_set else 0.0) + rng.random() * 0.35)
        for t, score in high_pool
    ]
    scored_high.sort(key=lambda item: (-item[1], item[0].uri))
    high_uris = _interleave_by_artist(scored_high, cfg.mood_mix_size, rng)
    high_uris = _smooth_order_by_features(high_uris, cat_by_uri, features)

    chill_pool = asc[:n_chill]
    chill_non_recent = [x for x in chill_pool if x[0].uri not in recent_set]
    if len(chill_non_recent) >= min(cfg.mood_mix_size, len(chill_pool)):
        chill_pool = chill_non_recent
    scored_chill = [
        (t, (1.0 - score) + (0.25 if t.uri in fav_set else 0.0) + rng.random() * 0.35)
        for t, score in chill_pool
    ]
    scored_chill.sort(key=lambda item: (-item[1], item[0].uri))
    chill_uris = _interleave_by_artist(scored_chill, cfg.mood_mix_size, rng)
    chill_uris = _smooth_order_by_features(chill_uris, cat_by_uri, features)

    return [
        MixPlaylist(name="High Energy", filename="High Energy.m3u", uris=high_uris),
        MixPlaylist(name="Chill & Mellow", filename="Chill & Mellow.m3u", uris=chill_uris),
    ]


def generate_mixes(
    catalog: list[TrackInfo],
    history: list[HistoryEntry],
    favorites: list[str],
    config: MixConfig | None = None,
    affinity: AffinityWeights | None = None,
    features: dict[str, TrackFeatures] | None = None,
) -> list[MixPlaylist]:
    """Synthesize deterministic Auto-Mix .m3u playlists (Daily, Discovery, Heavy, Forgotten, Favorites, and Mood mixes)."""
    cfg = config or MixConfig()
    base_seed = resolve_seed(cfg.seed, now_ts=cfg.now_ts)
    rng = random.Random(mix_rng_seed(base_seed, cfg.salt))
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

    recent_uris = sorted(last_played.keys(), key=lambda u: (-last_played[u], u))[: cfg.recent_exclude_count]
    recent_set = set(recent_uris)

    pool = catalog if catalog else [
        TrackInfo(uri=u, artist="", title="") for u in sorted(set(play_counts) | fav_set)
    ]

    # 1. Daily Mix (always index 0)
    daily_uris = _build_daily_mix(
        pool=pool,
        cat_by_uri=cat_by_uri,
        play_counts=play_counts,
        artist_plays=artist_plays,
        genre_plays=genre_plays,
        fav_set=fav_set,
        recent_set=recent_set,
        cfg=cfg,
        affinity=affinity,
        features=features,
        rng=rng,
    )

    # 2. Discovery Mix
    discovery_uris = _build_discovery_mix(
        pool=pool,
        cat_by_uri=cat_by_uri,
        play_counts=play_counts,
        artist_plays=artist_plays,
        genre_plays=genre_plays,
        recent_set=recent_set,
        cfg=cfg,
        affinity=affinity,
        features=features,
        rng=rng,
    )

    # 3. Heavy Rotation
    ranked_hist = [
        u for u in play_counts if (not catalog_present or u in cat_by_uri)
    ]
    ranked_hist.sort(key=lambda u: (-play_counts[u], -last_played.get(u, 0), u))
    heavy_uris = ranked_hist[: cfg.heavy_rotation_size]
    if not heavy_uris and affinity and catalog:
        scored_cold = [
            (t, score_track_affinity(t, affinity))
            for t in catalog
        ]
        scored_cold = [x for x in scored_cold if x[1] > 0.0]
        scored_cold.sort(key=lambda x: (-x[1], x[0].uri))
        heavy_uris = [t.uri for t, _ in scored_cold[: cfg.heavy_rotation_size]]

    # 4. Forgotten Gems (strict min age first; optional adaptive fallback when enabled)
    cutoff_ts = now_ts - cfg.forgotten_min_age_days * 86400
    forgotten_uris = [
        u
        for u, lp in last_played.items()
        if lp <= cutoff_ts and (not catalog_present or u in cat_by_uri)
    ]
    if not forgotten_uris and cfg.adaptive_forgotten:
        played_in_cat = [u for u in last_played if (not catalog_present or u in cat_by_uri)]
        if len(played_in_cat) >= 2:
            older = [u for u in played_in_cat if u not in recent_set]
            if not older:
                oldest_first = sorted(played_in_cat, key=lambda u: (last_played[u], u))
                older = oldest_first[: max(1, len(oldest_first) // 2)]
            forgotten_uris = older
    forgotten_uris.sort(key=lambda u: (-play_counts[u], last_played[u], u))
    forgotten_uris = forgotten_uris[: cfg.forgotten_gems_size]

    # 5. Favorites
    fav_uris = [u for u in favorites if (not catalog_present or u in cat_by_uri)]

    playlists = [
        MixPlaylist(name="Daily Mix", filename="Daily Mix.m3u", uris=daily_uris),
        MixPlaylist(name="Discovery Mix", filename="Discovery Mix.m3u", uris=discovery_uris),
        MixPlaylist(name="Heavy Rotation", filename="Heavy Rotation.m3u", uris=heavy_uris),
        MixPlaylist(name="Forgotten Gems", filename="Forgotten Gems.m3u", uris=forgotten_uris),
        MixPlaylist(name="Favorites", filename="Favorites.m3u", uris=fav_uris),
    ]

    # 6. Quantile-adaptive mood mixes when features are provided
    if features:
        playlists.extend(
            _build_mood_mixes(
                pool=pool,
                cat_by_uri=cat_by_uri,
                fav_set=fav_set,
                recent_set=recent_set,
                cfg=cfg,
                features=features,
                rng=rng,
            )
        )

    return playlists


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


def _disc_sh_kwargs(runner: Callable[..., subprocess.CompletedProcess[str]], timeout_s: int = 90) -> dict[str, object]:
    kwargs: dict[str, object] = {"capture_output": True, "text": True, "check": False}
    if runner is subprocess.run and "DISC_TIMEOUT" not in os.environ:
        env = dict(os.environ)
        env["DISC_TIMEOUT"] = str(timeout_s)
        kwargs["env"] = env
    return kwargs


def _run_disc_sh_base64(
    disc_sh_path: Path,
    remote_cmd: str,
    runner: Callable[..., subprocess.CompletedProcess[str]],
    allow_remote_missing: bool = False,
) -> bytes | None:
    """Execute a base64-producing command over scripts/disc-sh and decode its payload."""
    proc = runner([str(disc_sh_path), remote_cmd], **_disc_sh_kwargs(runner))
    if proc.returncode != 0:
        raise RuntimeError(f"disc-sh failed ({proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}")
    body, remote_rc = _strip_disc_sh_output(proc.stdout)
    if remote_rc == -1:
        raise RuntimeError(f"disc-sh command timed out: {remote_cmd}")
    if remote_rc is not None and remote_rc != 0:
        if allow_remote_missing:
            return None
        raise RuntimeError(f"disc-sh remote command failed (rc={remote_rc}): {body.strip()}")
    compact = "".join(body.split())
    if not compact:
        return b""
    try:
        return base64.b64decode(compact, validate=True)
    except (binascii.Error, ValueError) as exc:
        raise RuntimeError(f"Invalid base64 payload from disc-sh: {exc}") from exc


def pull_device_data_usb(
    target: DeviceTarget,
    dest_dir: Path,
    disc_sh_path: Path | None = None,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> tuple[Path | None, Path | None]:
    """Pull history.tsv and favorites.txt from DISC over USB serial via base64 + scripts/disc-sh."""
    sh_path = disc_sh_path or default_disc_sh_path()
    if not sh_path.exists():
        raise FileNotFoundError(f"disc-sh not found at {sh_path}")

    dest_dir.mkdir(parents=True, exist_ok=True)
    remote_dir = target.remote_data_dir.rstrip("/")
    results: list[Path | None] = []
    for name in ("history.tsv", "favorites.txt"):
        remote = f"{remote_dir}/{name}"
        q_remote = shlex.quote(remote)
        raw = _run_disc_sh_base64(
            sh_path,
            f"test -f {q_remote} && base64 {q_remote}",
            runner=runner,
            allow_remote_missing=True,
        )
        if raw is None:
            results.append(None)
            continue
        local = dest_dir / name
        local.write_bytes(raw)
        results.append(local)
    return results[0], results[1]


def pull_catalog_usb(
    disc_sh_path: Path | None = None,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[TrackInfo]:
    """Pull full MPD catalog over USB serial via mpc listall piped through base64."""
    sh_path = disc_sh_path or default_disc_sh_path()
    if not sh_path.exists():
        raise FileNotFoundError(f"disc-sh not found at {sh_path}")

    cmd = f"MPD_HOST=/run/mpd.sock mpc -f '{_MPC_CATALOG_FMT}' listall | base64"
    raw = _run_disc_sh_base64(sh_path, cmd, runner=runner, allow_remote_missing=False)
    if not raw:
        return []
    return parse_mpc_catalog_tsv(raw.decode("utf-8", errors="replace"))


def push_playlists(
    playlists: list[MixPlaylist],
    target: DeviceTarget,
    local_dir: Path,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[str]:
    """Write .m3u playlists locally and upload them to the DISC playlist directory over SSH/SCP."""
    written = write_playlists(playlists, local_dir)
    if not written:
        return []
    remote_dir = f"{target.ssh_user}@{target.host}:{target.remote_playlist_dir}/"
    cmd = ["scp", "-q", *[str(p) for p in written], remote_dir]
    proc = runner(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"scp failed ({proc.returncode}): {proc.stderr.strip()}")
    return [p.name for p in written]


def push_playlists_usb(
    playlists: list[MixPlaylist],
    target: DeviceTarget,
    local_dir: Path,
    disc_sh_path: Path | None = None,
    trigger_mpd_update: bool = True,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> list[str]:
    """Write .m3u playlists locally, push via scripts/disc-sh --push, and trigger `mpc update --wait`."""
    sh_path = disc_sh_path or default_disc_sh_path()
    if not sh_path.exists():
        raise FileNotFoundError(f"disc-sh not found at {sh_path}")

    written = write_playlists(playlists, local_dir)
    if not written:
        return []

    remote_dir = target.remote_playlist_dir.rstrip("/")
    mkdir_proc = runner(
        [str(sh_path), f"mkdir -p {shlex.quote(remote_dir)}"],
        capture_output=True,
        text=True,
        check=False,
    )
    if mkdir_proc.returncode != 0:
        raise RuntimeError(f"disc-sh mkdir failed ({mkdir_proc.returncode}): {mkdir_proc.stderr.strip()}")

    pushed: list[str] = []
    for path in written:
        remote_path = f"{remote_dir}/{path.name}"
        proc = runner(
            [str(sh_path), "--push", str(path), remote_path],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"disc-sh --push failed for {path.name} ({proc.returncode}): {proc.stderr.strip()}")
        pushed.append(path.name)

    if trigger_mpd_update:
        upd_proc = runner([str(sh_path), "MPD_HOST=/run/mpd.sock mpc update --wait"], **_disc_sh_kwargs(runner))
        if upd_proc.returncode != 0:
            raise RuntimeError(
                f"disc-sh mpc update failed ({upd_proc.returncode}): {upd_proc.stderr.strip() or upd_proc.stdout.strip()}"
            )
        _, remote_rc = _strip_disc_sh_output(upd_proc.stdout)
        if remote_rc is not None and remote_rc != 0:
            raise RuntimeError(f"disc-sh mpc update remote command failed (rc={remote_rc})")

    return pushed
