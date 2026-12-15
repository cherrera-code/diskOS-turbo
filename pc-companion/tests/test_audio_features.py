from __future__ import annotations

from array import array
import math
from pathlib import Path
from unittest.mock import patch

from disc_companion.audio_features import FeatureStore, estimate_bpm_energy_pcm
from disc_companion.mixes import generate_mixes
from disc_companion.models import HistoryEntry, MixConfig, TrackFeatures, TrackInfo


def _pulse_train_s16(bpm: float, duration_s: float = 12.0, sample_rate: int = 22050, amp: float = 0.7) -> bytes:
    total = int(duration_s * sample_rate)
    period = int(round(sample_rate * 60.0 / bpm))
    burst = int(0.03 * sample_rate)
    pcm = array("h", [0] * total)
    for i in range(total):
        pos = i % period
        if pos < burst:
            env = 1.0 - (pos / burst)
            val = amp * env * math.sin(2.0 * math.pi * 110.0 * i / sample_rate)
            pcm[i] = max(-32767, min(32767, int(round(val * 32767.0))))
        else:
            pcm[i] = int(round(0.01 * amp * 32767.0 * math.sin(2.0 * math.pi * 440.0 * i / sample_rate)))
    return pcm.tobytes()


def test_estimate_bpm_energy_pcm_accuracy() -> None:
    bpm120, e_loud = estimate_bpm_energy_pcm(_pulse_train_s16(120.0, amp=0.75))
    bpm90, e_quiet = estimate_bpm_energy_pcm(_pulse_train_s16(90.0, amp=0.10))
    assert abs(bpm120 - 120.0) <= 4.0
    assert abs(bpm90 - 90.0) <= 4.0
    assert e_loud > e_quiet


def test_feature_store_incremental_and_export(tmp_path: Path) -> None:
    music = tmp_path / "Music"
    album = music / "Artist" / "2024 - Album"
    album.mkdir(parents=True)
    t1 = album / "01. One.flac"
    t2 = album / "02. Two.mp3"
    t1.write_bytes(b"fake-flac")
    t2.write_bytes(b"fake-mp3")

    db = tmp_path / "features.db"
    store = FeatureStore(db)
    calls: list[str] = []

    def fake_analyze(path: Path) -> tuple[float, float]:
        calls.append(path.name)
        return (124.0, 0.75) if path.name.startswith("01") else (88.0, 0.35)

    with patch("disc_companion.audio_features.analyze_track", side_effect=fake_analyze):
        r1 = store.sync_library(music, uri_prefix="Music", workers=2)
        assert r1.total_files == 2
        assert r1.analyzed == 2
        assert r1.skipped_cached == 0
        assert len(calls) == 2

        r2 = store.sync_library(music, uri_prefix="Music", workers=2)
        assert r2.analyzed == 0
        assert r2.skipped_cached == 2
        assert len(calls) == 2

    tsv = tmp_path / "features.tsv"
    count = store.export_tsv(tsv)
    assert count == 2
    lines = tsv.read_text(encoding="utf-8").splitlines()
    assert lines == [
        "Music/Artist/2024 - Album/01. One.flac\t124.0\t0.750",
        "Music/Artist/2024 - Album/02. Two.mp3\t88.0\t0.350",
    ]


def test_generate_mixes_smooth_ordering() -> None:
    catalog = [
        TrackInfo(uri="Music/A/1.flac", artist="A", title="Fast 1", genre="Rock"),
        TrackInfo(uri="Music/B/2.flac", artist="B", title="Slow 1", genre="Rock"),
        TrackInfo(uri="Music/C/3.flac", artist="C", title="Fast 2", genre="Rock"),
        TrackInfo(uri="Music/D/4.flac", artist="D", title="Slow 2", genre="Rock"),
    ]
    # Make scores slightly favor alternating Fast/Slow/Fast/Slow in raw rank
    feats = {
        "Music/A/1.flac": TrackFeatures(uri="Music/A/1.flac", bpm=160.0, energy=0.9),
        "Music/B/2.flac": TrackFeatures(uri="Music/B/2.flac", bpm=80.0, energy=0.2),
        "Music/C/3.flac": TrackFeatures(uri="Music/C/3.flac", bpm=158.0, energy=0.88),
        "Music/D/4.flac": TrackFeatures(uri="Music/D/4.flac", bpm=82.0, energy=0.22),
    }
    favs = ["Music/A/1.flac", "Music/B/2.flac", "Music/C/3.flac", "Music/D/4.flac"]
    # Give A and B more plays so unsmoothed alternates Fast(A) -> Slow(B) -> Fast(C) -> Slow(D)
    history = [
        HistoryEntry(ts=100, uri="Music/A/1.flac", artist="A", genre="Rock", ms_played=60000),
        HistoryEntry(ts=101, uri="Music/A/1.flac", artist="A", genre="Rock", ms_played=60000),
        HistoryEntry(ts=102, uri="Music/B/2.flac", artist="B", genre="Rock", ms_played=60000),
        HistoryEntry(ts=103, uri="Music/B/2.flac", artist="B", genre="Rock", ms_played=60000),
        HistoryEntry(ts=104, uri="Music/C/3.flac", artist="C", genre="Rock", ms_played=60000),
    ]
    unsmoothed = generate_mixes(catalog, history, favs, MixConfig(daily_mix_size=4, recent_exclude_count=0))
    smoothed = generate_mixes(catalog, history, favs, MixConfig(daily_mix_size=4, recent_exclude_count=0), features=feats)

    def mean_delta(uris: list[str]) -> float:
        deltas = [abs(feats[uris[i]].bpm - feats[uris[i - 1]].bpm) for i in range(1, len(uris))]
        return sum(deltas) / len(deltas)

    assert mean_delta(smoothed[0].uris) < mean_delta(unsmoothed[0].uris)
    assert set(smoothed[0].uris) == set(favs)
