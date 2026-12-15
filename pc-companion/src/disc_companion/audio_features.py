"""Deterministic BPM and energy estimation + SQLite feature store."""

from __future__ import annotations

from array import array
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import math
from pathlib import Path
import sqlite3
import subprocess
import time

from .models import TrackFeatures

AUDIO_EXTS = {".flac", ".mp3", ".opus", ".m4a", ".ogg", ".wav"}


def estimate_bpm_energy_pcm(samples: bytes, sample_rate: int = 22050) -> tuple[float, float]:
    """Estimate (bpm, energy) from mono s16le PCM bytes without external DSP deps."""
    if sample_rate <= 0 or len(samples) < 4:
        return 120.0, 0.5

    pcm = array("h")
    usable = len(samples) - (len(samples) % 2)
    pcm.frombytes(samples[:usable])
    n_samples = len(pcm)
    if n_samples == 0:
        return 120.0, 0.5

    hop = max(1, sample_rate // 100)  # ~10 ms frames -> 100 Hz onset envelope
    env_fs = sample_rate / hop

    rms_frames: list[float] = []
    sq_sum_total = 0.0
    for start in range(0, n_samples, hop):
        end = min(start + hop, n_samples)
        chunk = pcm[start:end]
        sq = 0.0
        for s in chunk:
            sq += float(s * s)
        sq_sum_total += sq
        rms_frames.append(math.sqrt(sq / len(chunk)))

    total_rms = math.sqrt(sq_sum_total / n_samples)
    dbfs = 20.0 * math.log10(max(total_rms / 32768.0, 1e-9))
    energy = round(max(0.0, min(1.0, (dbfs + 36.0) / 30.0)), 3)

    if len(rms_frames) < 120:
        return 120.0, energy

    flux = [max(0.0, rms_frames[i] - rms_frames[i - 1]) for i in range(1, len(rms_frames))]
    mean_flux = sum(flux) / len(flux)
    if mean_flux <= 1e-9:
        return 120.0, energy
    centered = [f - mean_flux for f in flux]
    var = sum(v * v for v in centered)
    if var <= 1e-12:
        return 120.0, energy

    min_lag = max(1, int(round(env_fs * 60.0 / 190.0)))
    max_lag = min(len(centered) // 2, int(round(env_fs * 60.0 / 60.0)))
    if max_lag <= min_lag:
        return 120.0, energy

    acf: dict[int, float] = {}
    for lag in range(min_lag, max_lag + 1):
        limit = len(centered) - lag
        num = 0.0
        for i in range(limit):
            num += centered[i] * centered[i + lag]
        acf[lag] = num / var

    best_lag = min_lag
    best_score = -1e9
    for lag, val in acf.items():
        bpm_cand = (env_fs * 60.0) / lag
        prior = math.exp(-0.5 * ((bpm_cand - 115.0) / 60.0) ** 2)
        score = val * (0.85 + 0.15 * prior)
        if 2 * lag in acf:
            score += 0.25 * max(0.0, acf[2 * lag])
        if score > best_score:
            best_score = score
            best_lag = lag

    # Parabolic refinement around best_lag
    if (best_lag - 1) in acf and (best_lag + 1) in acf:
        y0, y1, y2 = acf[best_lag - 1], acf[best_lag], acf[best_lag + 1]
        denom = y0 - 2.0 * y1 + y2
        if abs(denom) > 1e-9:
            delta = max(-0.5, min(0.5, 0.5 * (y0 - y2) / denom))
            refined_lag = best_lag + delta
        else:
            refined_lag = float(best_lag)
    else:
        refined_lag = float(best_lag)

    bpm = round(max(60.0, min(190.0, (env_fs * 60.0) / refined_lag)), 1)
    return bpm, energy


def analyze_track(path: Path, sample_rate: int = 22050, duration_s: int = 45) -> tuple[float, float]:
    """Decode audio slice via ffmpeg to mono s16le PCM and estimate (bpm, energy)."""
    for start_s in (15, 0):
        cmd = [
            "ffmpeg",
            "-v",
            "error",
            "-ss",
            str(start_s),
            "-t",
            str(duration_s),
            "-i",
            str(path),
            "-ac",
            "1",
            "-ar",
            str(sample_rate),
            "-f",
            "s16le",
            "pipe:1",
        ]
        proc = subprocess.run(cmd, capture_output=True, check=False)
        if proc.returncode == 0 and len(proc.stdout) >= sample_rate * 2 * 4:
            return estimate_bpm_energy_pcm(proc.stdout, sample_rate=sample_rate)
        if start_s == 0 and proc.returncode == 0 and proc.stdout:
            return estimate_bpm_energy_pcm(proc.stdout, sample_rate=sample_rate)
    raise RuntimeError(f"ffmpeg failed analyzing {path}")


@dataclass(frozen=True)
class SyncFeaturesResult:
    total_files: int
    analyzed: int
    skipped_cached: int
    errors: int


class FeatureStore:
    """SQLite-backed BPM and energy store for Echo music library."""

    def __init__(self, db_path: Path) -> None:
        self.db_path = db_path
        self.db_path.parent.mkdir(parents=True, exist_ok=True)
        with self._connect() as conn:
            conn.execute(
                """
                CREATE TABLE IF NOT EXISTS track_features (
                    uri TEXT PRIMARY KEY,
                    bpm REAL NOT NULL,
                    energy REAL NOT NULL,
                    mtime REAL NOT NULL,
                    size INTEGER NOT NULL,
                    updated_at INTEGER NOT NULL
                )
                """
            )

    def _connect(self) -> sqlite3.Connection:
        return sqlite3.connect(self.db_path)

    def load_all(self) -> dict[str, TrackFeatures]:
        with self._connect() as conn:
            rows = conn.execute(
                "SELECT uri, bpm, energy, mtime, size FROM track_features ORDER BY uri"
            ).fetchall()
        return {
            r[0]: TrackFeatures(uri=r[0], bpm=float(r[1]), energy=float(r[2]), mtime=float(r[3]), size=int(r[4]))
            for r in rows
        }

    def upsert(self, feat: TrackFeatures) -> None:
        now = int(time.time())
        with self._connect() as conn:
            conn.execute(
                """
                INSERT INTO track_features (uri, bpm, energy, mtime, size, updated_at)
                VALUES (?, ?, ?, ?, ?, ?)
                ON CONFLICT(uri) DO UPDATE SET
                    bpm = excluded.bpm,
                    energy = excluded.energy,
                    mtime = excluded.mtime,
                    size = excluded.size,
                    updated_at = excluded.updated_at
                """,
                (feat.uri, feat.bpm, feat.energy, feat.mtime, feat.size, now),
            )

    def sync_library(self, music_root: Path, uri_prefix: str = "Music", workers: int = 4) -> SyncFeaturesResult:
        existing = self.load_all()
        prefix = uri_prefix.strip("/")
        candidates: list[tuple[str, Path, float, int]] = []
        skipped = 0

        for path in sorted(music_root.rglob("*")):
            if not path.is_file() or path.suffix.lower() not in AUDIO_EXTS or path.name.startswith("."):
                continue
            rel = path.relative_to(music_root).as_posix()
            uri = f"{prefix}/{rel}" if prefix else rel
            st = path.stat()
            prev = existing.get(uri)
            if prev is not None and abs(prev.mtime - st.st_mtime) < 1e-3 and prev.size == st.st_size:
                skipped += 1
                continue
            candidates.append((uri, path, st.st_mtime, st.st_size))

        analyzed = 0
        errors = 0
        if candidates:
            def _run(item: tuple[str, Path, float, int]) -> TrackFeatures:
                uri, p, mtime, size = item
                bpm, energy = analyze_track(p)
                return TrackFeatures(uri=uri, bpm=bpm, energy=energy, mtime=mtime, size=size)

            with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
                futures = [pool.submit(_run, item) for item in candidates]
                for fut in futures:
                    try:
                        feat = fut.result()
                        self.upsert(feat)
                        analyzed += 1
                    except Exception:
                        errors += 1

        return SyncFeaturesResult(
            total_files=skipped + analyzed + errors,
            analyzed=analyzed,
            skipped_cached=skipped,
            errors=errors,
        )

    def export_tsv(self, dest: Path) -> int:
        feats = self.load_all()
        dest.parent.mkdir(parents=True, exist_ok=True)
        lines = [f"{f.uri}\t{f.bpm:.1f}\t{f.energy:.3f}\n" for f in feats.values()]
        dest.write_text("".join(lines), encoding="utf-8")
        return len(lines)
