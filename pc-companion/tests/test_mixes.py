"""Unit tests for deterministic .m3u Auto-Mix synthesizer."""

from __future__ import annotations

from pathlib import Path

from disc_companion.mixes import (
    generate_mixes,
    parse_favorites_txt,
    parse_history_tsv,
    write_playlists,
)
from disc_companion.models import AffinityWeights, MixConfig, TrackInfo


def _sample_catalog() -> list[TrackInfo]:
    return [
        TrackInfo(uri="A/01.flac", title="Dawn", artist="Alpha", genre="Rock"),
        TrackInfo(uri="A/02.flac", title="Noon", artist="Alpha", genre="Rock"),
        TrackInfo(uri="A/03.flac", title="Dusk", artist="Alpha", genre="Rock"),
        TrackInfo(uri="B/01.flac", title="Left", artist="Beta", genre="Jazz"),
        TrackInfo(uri="B/02.flac", title="Right", artist="Beta", genre="Jazz"),
        TrackInfo(uri="C/01.flac", title="Pulse", artist="Gamma", genre="Electronic"),
    ]


def test_parse_history_tsv_and_favorites():
    tsv = (
        "1700000100\tA/01.flac\tAlpha\tFirst\tDawn\tRock\t2001\t45000\n"
        "bad-line\n"
        "1700000200\tB/01.flac\tBeta\tPeaks\tLeft\tJazz\t2010\t60000\n"
    )
    entries = parse_history_tsv(tsv)
    assert len(entries) == 2
    assert entries[0].uri == "A/01.flac"
    assert entries[1].ms_played == 60000

    favs = parse_favorites_txt("B/01.flac\n\nA/01.flac\nB/01.flac\n")
    assert favs == ["B/01.flac", "A/01.flac"]


def test_generate_mixes_deterministic_and_accurate(tmp_path: Path):
    now = 1_750_000_000
    old = now - 45 * 86400  # 45 days ago -> Forgotten Gem
    recent = now - 60       # 1 minute ago

    tsv = "\n".join(
        [
            f"{old}\tA/01.flac\tAlpha\tFirst\tDawn\tRock\t2001\t40000",
            f"{old + 10}\tA/01.flac\tAlpha\tFirst\tDawn\tRock\t2001\t40000",
            f"{recent - 10}\tB/01.flac\tBeta\tPeaks\tLeft\tJazz\t2010\t50000",
            f"{recent - 5}\tB/01.flac\tBeta\tPeaks\tLeft\tJazz\t2010\t50000",
            f"{recent}\tB/01.flac\tBeta\tPeaks\tLeft\tJazz\t2010\t50000",
        ]
    )
    history = parse_history_tsv(tsv)
    favs = ["C/01.flac", "A/02.flac", "Missing/99.flac"]
    cfg = MixConfig(daily_mix_size=4, recent_exclude_count=1, forgotten_min_age_days=30, seed=7, now_ts=now)

    pls1 = generate_mixes(_sample_catalog(), history, favs, config=cfg)
    pls2 = generate_mixes(_sample_catalog(), history, favs, config=cfg)
    assert [p.model_dump() for p in pls1] == [p.model_dump() for p in pls2]

    by_name = {p.name: p for p in pls1}
    assert by_name["Favorites"].uris == ["C/01.flac", "A/02.flac"]
    assert by_name["Heavy Rotation"].uris == ["B/01.flac", "A/01.flac"]
    assert by_name["Forgotten Gems"].uris == ["A/01.flac"]
    # B/01.flac was the 1 most recently played track -> excluded from Daily Mix
    assert "B/01.flac" not in by_name["Daily Mix"].uris
    assert len(by_name["Daily Mix"].uris) == 4

    written = write_playlists(pls1, tmp_path / "playlists")
    assert len(written) == 4
    assert (tmp_path / "playlists" / "Favorites.m3u").read_text(encoding="utf-8") == "#EXTM3U\nC/01.flac\nA/02.flac\n"


def test_cold_start_heavy_rotation_uses_takeout_affinity():
    aff = AffinityWeights(
        artist_weights={"gamma": 10.0, "beta": 3.0},
        track_weights={"gamma::pulse": 8.0},
        total_plays=15,
        unique_artists=2,
        unique_tracks=1,
    )
    pls = generate_mixes(_sample_catalog(), history=[], favorites=[], config=MixConfig(seed=1, now_ts=1750000000), affinity=aff)
    by_name = {p.name: p for p in pls}
    assert by_name["Heavy Rotation"].uris[0] == "C/01.flac"
