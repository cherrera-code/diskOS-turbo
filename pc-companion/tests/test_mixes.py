"""Unit tests for deterministic .m3u Auto-Mix synthesizer and USB transport."""

from __future__ import annotations

import base64
import json
import subprocess
import time
from pathlib import Path
from unittest.mock import patch

import pytest

from disc_companion.cli import build_parser, main as cli_main
from disc_companion.mixes import (
    _energy_tempo_score,
    generate_mixes,
    mix_rng_seed,
    parse_favorites_txt,
    parse_history_tsv,
    parse_mpc_catalog_tsv,
    pull_catalog_usb,
    pull_device_data_usb,
    push_playlists_usb,
    resolve_seed,
    write_playlists,
)
from disc_companion.models import (
    AffinityWeights,
    DeviceTarget,
    HistoryEntry,
    MixConfig,
    MixPlaylist,
    TrackFeatures,
    TrackInfo,
)


def _sample_catalog() -> list[TrackInfo]:
    return [
        TrackInfo(uri="A/01.flac", title="Dawn", artist="Alpha", genre="Rock"),
        TrackInfo(uri="A/02.flac", title="Noon", artist="Alpha", genre="Rock"),
        TrackInfo(uri="A/03.flac", title="Dusk", artist="Alpha", genre="Rock"),
        TrackInfo(uri="B/01.flac", title="Left", artist="Beta", genre="Jazz"),
        TrackInfo(uri="B/02.flac", title="Right", artist="Beta", genre="Jazz"),
        TrackInfo(uri="C/01.flac", title="Pulse", artist="Gamma", genre="Electronic"),
    ]


def _rich_catalog(n_played: int = 20, n_unplayed: int = 20) -> tuple[list[TrackInfo], list[HistoryEntry]]:
    catalog: list[TrackInfo] = []
    history: list[HistoryEntry] = []
    base_ts = 1_750_000_000
    for i in range(n_played):
        artist = f"PlayedArtist{i % 7}"
        uri = f"Played/{artist}/{i:02d}.flac"
        catalog.append(TrackInfo(uri=uri, title=f"Played {i}", artist=artist, genre="Indie"))
        # Spread play counts and timestamps
        for p in range(1 + (i % 3)):
            history.append(
                HistoryEntry(
                    ts=base_ts - (n_played - i) * 3600 + p * 60,
                    uri=uri,
                    artist=artist,
                    album="LP",
                    title=f"Played {i}",
                    genre="Indie",
                    date="2023",
                    ms_played=180_000,
                )
            )
    for j in range(n_unplayed):
        artist = f"NewArtist{j % 7}"
        uri = f"Unplayed/{artist}/{j:02d}.flac"
        catalog.append(TrackInfo(uri=uri, title=f"Unplayed {j}", artist=artist, genre="Indie"))
    return catalog, history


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
    # Discovery Mix is included and prioritizes unplayed tracks
    assert "Discovery Mix" in by_name
    assert set(by_name["Discovery Mix"].uris[:4]) == {"A/02.flac", "A/03.flac", "B/02.flac", "C/01.flac"}
    # No features provided -> mood mixes are omitted
    assert "High Energy" not in by_name
    assert "Chill & Mellow" not in by_name

    written = write_playlists(pls1, tmp_path / "playlists")
    assert len(written) == 5
    assert (tmp_path / "playlists" / "Favorites.m3u").read_text(encoding="utf-8") == "#EXTM3U\nC/01.flac\nA/02.flac\n"
    assert (tmp_path / "playlists" / "Discovery Mix.m3u").exists()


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


def test_resolve_seed_daily_and_salt_remixing():
    ts_day1 = 1_750_000_000
    ts_day2 = ts_day1 + 86400
    lt1 = time.localtime(ts_day1)
    expected_day1 = lt1.tm_year * 10000 + lt1.tm_mon * 100 + lt1.tm_mday
    assert resolve_seed("daily", now_ts=ts_day1) == expected_day1
    assert resolve_seed("DAILY", now_ts=ts_day1) == expected_day1
    assert resolve_seed("99") == 99
    assert resolve_seed(42) == 42
    with pytest.raises(ValueError):
        resolve_seed("not-a-seed")

    assert mix_rng_seed(expected_day1, 0) == expected_day1
    assert mix_rng_seed(expected_day1, 1) != expected_day1
    assert mix_rng_seed(expected_day1, 1) != mix_rng_seed(expected_day1, 2)

    catalog, history = _rich_catalog(20, 20)
    cfg_day1_s0 = MixConfig(daily_mix_size=20, discovery_mix_size=15, recent_exclude_count=0, seed="daily", salt=0, now_ts=ts_day1)
    cfg_day1_s0_dup = MixConfig(daily_mix_size=20, discovery_mix_size=15, recent_exclude_count=0, seed="daily", salt=0, now_ts=ts_day1)
    cfg_day1_s1 = MixConfig(daily_mix_size=20, discovery_mix_size=15, recent_exclude_count=0, seed="daily", salt=1, now_ts=ts_day1)
    cfg_day2_s0 = MixConfig(daily_mix_size=20, discovery_mix_size=15, recent_exclude_count=0, seed="daily", salt=0, now_ts=ts_day2)

    p_d1_0 = {p.name: p.uris for p in generate_mixes(catalog, history, [], config=cfg_day1_s0)}
    p_d1_0_dup = {p.name: p.uris for p in generate_mixes(catalog, history, [], config=cfg_day1_s0_dup)}
    p_d1_1 = {p.name: p.uris for p in generate_mixes(catalog, history, [], config=cfg_day1_s1)}
    p_d2_0 = {p.name: p.uris for p in generate_mixes(catalog, history, [], config=cfg_day2_s0)}

    # Same day + salt is deterministic
    assert p_d1_0 == p_d1_0_dup
    # Incrementing salt or advancing the day produces a fresh remix
    assert p_d1_0["Daily Mix"] != p_d1_1["Daily Mix"]
    assert p_d1_0["Discovery Mix"] != p_d1_1["Discovery Mix"]
    assert p_d1_0["Daily Mix"] != p_d2_0["Daily Mix"]


def test_daily_mix_70_30_discovery_blend_and_artist_interleaving():
    catalog, history = _rich_catalog(n_played=20, n_unplayed=20)
    played_uris = {h.uri for h in history}
    cat_by_uri = {t.uri: t for t in catalog}

    cfg_blend = MixConfig(daily_mix_size=20, recent_exclude_count=0, discovery_ratio=0.30, seed=11, now_ts=1_750_000_000)
    by_name = {p.name: p for p in generate_mixes(catalog, history, [], config=cfg_blend)}
    daily = by_name["Daily Mix"].uris
    assert len(daily) == 20
    unplayed_count = sum(1 for u in daily if u not in played_uris)
    played_count = sum(1 for u in daily if u in played_uris)
    assert unplayed_count == 6  # 30% of 20
    assert played_count == 14   # 70% of 20

    # Artist interleaving: no consecutive tracks by the same artist
    for i in range(1, len(daily)):
        assert cat_by_uri[daily[i]].effective_artist != cat_by_uri[daily[i - 1]].effective_artist

    # Setting discovery_ratio=0.0 selects strictly from played taste pool
    cfg_pure = MixConfig(daily_mix_size=20, recent_exclude_count=0, discovery_ratio=0.0, seed=11, now_ts=1_750_000_000)
    pure_daily = {p.name: p for p in generate_mixes(catalog, history, [], config=cfg_pure)}["Daily Mix"].uris
    assert all(u in played_uris for u in pure_daily)


def test_discovery_mix_unplayed_priority_and_least_played_fallback():
    catalog, history = _rich_catalog(n_played=10, n_unplayed=5)
    played_uris = {h.uri for h in history}

    # Asking for 5 tracks when 5 unplayed exist -> 100% unplayed
    cfg_small = MixConfig(discovery_mix_size=5, recent_exclude_count=0, seed=3, now_ts=1_750_000_000)
    disc_small = {p.name: p for p in generate_mixes(catalog, history, [], config=cfg_small)}["Discovery Mix"].uris
    assert len(disc_small) == 5
    assert all(u not in played_uris for u in disc_small)

    # All tracks played with varying counts -> falls back to least-played tracks first
    all_played_cat = [
        TrackInfo(uri=f"T/{i}.flac", title=f"Track {i}", artist=f"Artist {i}", genre="Pop")
        for i in range(6)
    ]
    all_played_hist: list[HistoryEntry] = []
    # Tracks 0, 1 have 1 play; tracks 2, 3 have 3 plays; tracks 4, 5 have 6 plays
    counts = [1, 1, 3, 3, 6, 6]
    for idx, cnt in enumerate(counts):
        for p in range(cnt):
            all_played_hist.append(
                HistoryEntry(ts=1_750_000_000 - idx * 100 + p, uri=f"T/{idx}.flac", artist=f"Artist {idx}", ms_played=50000)
            )
    cfg_fb = MixConfig(discovery_mix_size=2, recent_exclude_count=0, seed=5, now_ts=1_750_000_000)
    disc_fb = {p.name: p for p in generate_mixes(all_played_cat, all_played_hist, [], config=cfg_fb)}["Discovery Mix"].uris
    assert set(disc_fb) == {"T/0.flac", "T/1.flac"}


def test_quantile_mood_mixes_high_energy_and_chill_mellow():
    catalog: list[TrackInfo] = []
    features: dict[str, TrackFeatures] = {}
    # 20 tracks spanning low energy/slow BPM -> high energy/fast BPM
    for i in range(20):
        uri = f"Mood/Artist{i % 10}/{i:02d}.flac"
        catalog.append(TrackInfo(uri=uri, title=f"Song {i}", artist=f"Artist{i % 10}", genre="Electronic"))
        bpm = 65.0 + i * 6.5       # 65.0 .. 188.5
        energy = 0.05 + i * 0.048  # 0.05 .. 0.962
        features[uri] = TrackFeatures(uri=uri, bpm=bpm, energy=min(1.0, energy))

    cfg = MixConfig(mood_mix_size=20, recent_exclude_count=0, seed=13, now_ts=1_750_000_000)
    pls = generate_mixes(catalog, history=[], favorites=[], config=cfg, features=features)
    by_name = {p.name: p for p in pls}

    assert "High Energy" in by_name
    assert "Chill & Mellow" in by_name
    assert by_name["High Energy"].filename == "High Energy.m3u"
    assert by_name["Chill & Mellow"].filename == "Chill & Mellow.m3u"

    high_uris = by_name["High Energy"].uris
    chill_uris = by_name["Chill & Mellow"].uris
    # Top 40% of 20 = 8 tracks; bottom 35% of 20 = 7 tracks
    assert len(high_uris) == 8
    assert len(chill_uris) == 7
    assert set(high_uris).isdisjoint(set(chill_uris))

    # Every High Energy track must be in the top 40% by energy*0.65 + clamp((bpm-60)/130,0,1)*0.35
    ranked_desc = sorted(catalog, key=lambda t: (-_energy_tempo_score(features[t.uri]), t.uri))
    ranked_asc = sorted(catalog, key=lambda t: (_energy_tempo_score(features[t.uri]), t.uri))
    assert set(high_uris) == {t.uri for t in ranked_desc[:8]}
    assert set(chill_uris) == {t.uri for t in ranked_asc[:7]}

    mean_high = sum(_energy_tempo_score(features[u]) for u in high_uris) / len(high_uris)
    mean_chill = sum(_energy_tempo_score(features[u]) for u in chill_uris) / len(chill_uris)
    assert mean_high > mean_chill + 0.4


def test_adaptive_forgotten_gems_fallback():
    now = 1_750_000_000
    catalog = _sample_catalog()
    # All plays are recent (< 30 days old): 5d, 3d, 1d, 10m ago
    history = [
        HistoryEntry(ts=now - 5 * 86400, uri="A/01.flac", artist="Alpha", ms_played=60000),
        HistoryEntry(ts=now - 5 * 86400 + 10, uri="A/01.flac", artist="Alpha", ms_played=60000),
        HistoryEntry(ts=now - 3 * 86400, uri="A/02.flac", artist="Alpha", ms_played=60000),
        HistoryEntry(ts=now - 1 * 86400, uri="B/01.flac", artist="Beta", ms_played=60000),
        HistoryEntry(ts=now - 600, uri="C/01.flac", artist="Gamma", ms_played=60000),
    ]

    # Default (adaptive_forgotten=False): strict 30d age -> empty Forgotten Gems
    strict_cfg = MixConfig(forgotten_min_age_days=30, recent_exclude_count=15, adaptive_forgotten=False, now_ts=now)
    strict_fg = {p.name: p for p in generate_mixes(catalog, history, [], config=strict_cfg)}["Forgotten Gems"].uris
    assert strict_fg == []

    # With adaptive_forgotten=True: falls back to older half (A/01.flac, A/02.flac), excludes most recent C/01.flac
    adapt_cfg = MixConfig(forgotten_min_age_days=30, recent_exclude_count=15, adaptive_forgotten=True, now_ts=now)
    adapt_fg = {p.name: p for p in generate_mixes(catalog, history, [], config=adapt_cfg)}["Forgotten Gems"].uris
    assert adapt_fg == ["A/01.flac", "A/02.flac"]
    assert "C/01.flac" not in adapt_fg

    # With recent_exclude_count=2 and adaptive_forgotten=True: uses played tracks outside recent_set
    adapt_cfg2 = MixConfig(forgotten_min_age_days=30, recent_exclude_count=2, adaptive_forgotten=True, now_ts=now)
    adapt_fg2 = {p.name: p for p in generate_mixes(catalog, history, [], config=adapt_cfg2)}["Forgotten Gems"].uris
    assert adapt_fg2 == ["A/01.flac", "A/02.flac"]


def test_usb_pull_device_data_and_catalog_base64_stripping(tmp_path: Path):
    fake_disc_sh = tmp_path / "disc-sh"
    fake_disc_sh.write_text("#!/bin/sh\n", encoding="utf-8")

    hist_text = "1700000100\tMusic/星野源/01.flac\t星野源\tPOP VIRUS\t恋\tJ-Pop\t2018\t250000\n"
    hist_b64 = base64.b64encode(hist_text.encode("utf-8")).decode("ascii")
    # Simulate 76-col wrapped base64 + disc-sh wrapper lines
    hist_wrapped = f"{hist_b64[:40]}\n{hist_b64[40:]}"

    cat_text = (
        "Music/星野源/01.flac\t星野源\t星野源\tPOP VIRUS\t恋\tJ-Pop\t2018\n"
        "Music/Alpha/02.flac\tAlpha\tAlpha\tFirst\tDawn\tRock\t2001\n"
    )
    cat_b64 = base64.b64encode(cat_text.encode("utf-8")).decode("ascii")

    seen_cmds: list[list[str]] = []

    def fake_runner(cmd: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
        seen_cmds.append(cmd)
        remote = cmd[1]
        if "history.tsv" in remote:
            return subprocess.CompletedProcess(cmd, 0, stdout=f"$ {remote}\n{hist_wrapped}\n[rc=0]\n", stderr="")
        if "favorites.txt" in remote:
            # Missing on device -> remote rc=1
            return subprocess.CompletedProcess(cmd, 0, stdout=f"$ {remote}\n\n[rc=1]\n", stderr="")
        if "mpc -f" in remote and "listall" in remote:
            return subprocess.CompletedProcess(cmd, 0, stdout=f"$ {remote}\n{cat_b64}\n[rc=0]\n", stderr="")
        raise AssertionError(f"Unexpected disc-sh command: {cmd}")

    target = DeviceTarget()
    pulled_h, pulled_f = pull_device_data_usb(target, tmp_path / "pulled", disc_sh_path=fake_disc_sh, runner=fake_runner)
    assert pulled_h is not None and pulled_h.exists()
    assert pulled_f is None
    parsed_hist = parse_history_tsv(pulled_h.read_text(encoding="utf-8"))
    assert len(parsed_hist) == 1
    assert parsed_hist[0].artist == "星野源"
    assert parsed_hist[0].title == "恋"

    tracks = pull_catalog_usb(disc_sh_path=fake_disc_sh, runner=fake_runner)
    assert len(tracks) == 2
    assert tracks[0].uri == "Music/星野源/01.flac"
    assert tracks[0].album_artist == "星野源"
    assert tracks[0].genre == "J-Pop"
    assert tracks[0].date == "2018"
    assert tracks[1].uri == "Music/Alpha/02.flac"
    assert any("mpc -f '%file%\\t%artist%\\t%albumartist%\\t%album%\\t%title%\\t%genre%\\t%date%' listall | base64" in c[1] for c in seen_cmds)


def test_usb_push_playlists_and_mpd_update(tmp_path: Path):
    fake_disc_sh = tmp_path / "disc-sh"
    fake_disc_sh.write_text("#!/bin/sh\n", encoding="utf-8")

    pls = [
        MixPlaylist(name="Daily Mix", filename="Daily Mix.m3u", uris=["A/01.flac", "B/01.flac"]),
        MixPlaylist(name="Discovery Mix", filename="Discovery Mix.m3u", uris=["C/01.flac"]),
    ]
    calls: list[list[str]] = []

    def fake_runner(cmd: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
        calls.append(cmd)
        if cmd[1] == "--push":
            return subprocess.CompletedProcess(cmd, 0, stdout="ok\n", stderr="")
        return subprocess.CompletedProcess(cmd, 0, stdout=f"$ {cmd[1]}\n[rc=0]\n", stderr="")

    pushed = push_playlists_usb(pls, DeviceTarget(), tmp_path / "stage", disc_sh_path=fake_disc_sh, runner=fake_runner)
    assert pushed == ["Daily Mix.m3u", "Discovery Mix.m3u"]
    assert calls[0] == [str(fake_disc_sh), "mkdir -p /usr/data/discfw/mpd/playlists"]
    assert calls[1] == [
        str(fake_disc_sh),
        "--push",
        str(tmp_path / "stage" / "Daily Mix.m3u"),
        "/usr/data/discfw/mpd/playlists/Daily Mix.m3u",
    ]
    assert calls[2] == [
        str(fake_disc_sh),
        "--push",
        str(tmp_path / "stage" / "Discovery Mix.m3u"),
        "/usr/data/discfw/mpd/playlists/Discovery Mix.m3u",
    ]
    assert calls[3] == [str(fake_disc_sh), "MPD_HOST=/run/mpd.sock mpc update --wait"]


def test_cli_mixes_usb_transport_and_daily_seed(tmp_path: Path, capsys: pytest.CaptureFixture[str]):
    # Verify default transport stays ssh for backwards compatibility
    default_args = build_parser().parse_args(["mixes"])
    assert default_args.transport == "ssh"
    assert default_args.seed == "42"
    assert default_args.salt == 0

    out_dir = tmp_path / "out"
    pulled_hist = tmp_path / "h.tsv"
    pulled_hist.write_text("1750000000\tA/01.flac\tAlpha\tFirst\tDawn\tRock\t2001\t40000\n", encoding="utf-8")
    pulled_fav = tmp_path / "f.txt"
    pulled_fav.write_text("C/01.flac\n", encoding="utf-8")

    pushed_capture: list[list[str]] = []

    with (
        patch("disc_companion.cli.pull_device_data_usb", return_value=(pulled_hist, pulled_fav)) as m_pull_data,
        patch("disc_companion.cli.pull_catalog_usb", return_value=_sample_catalog()) as m_pull_cat,
        patch("disc_companion.cli.push_playlists_usb", side_effect=lambda pls, *_a, **_kw: pushed_capture.append([p.filename for p in pls]) or [p.filename for p in pls]) as m_push,
    ):
        rc = cli_main(
            [
                "mixes",
                "--transport",
                "usb",
                "--pull",
                "--push",
                "--out-dir",
                str(out_dir),
                "--seed",
                "daily",
                "--salt",
                "3",
                "--adaptive-forgotten",
            ]
        )

    assert rc == 0
    m_pull_data.assert_called_once()
    m_pull_cat.assert_called_once()
    m_push.assert_called_once()

    payload = json.loads(capsys.readouterr().out)
    assert payload["transport"] == "usb"
    assert payload["salt"] == 3
    assert payload["seed"] == resolve_seed("daily")
    assert "Daily Mix" in payload["playlists"]
    assert "Discovery Mix" in payload["playlists"]
    assert (out_dir / "Daily Mix.m3u").exists()
    assert (out_dir / "Discovery Mix.m3u").exists()
    assert "Daily Mix.m3u" in pushed_capture[0]


def test_parse_mpc_catalog_tsv_deduplicates_and_handles_short_rows():
    raw = (
        "Music/A.flac\tAlpha\tAlpha\tAlb\tTitle\tRock\t2020\n"
        "Music/A.flac\tAlpha\tAlpha\tAlb\tTitle\tRock\t2020\n"
        "Music/B.flac\tBeta\n"
        "bad-no-tab\n"
    )
    tracks = parse_mpc_catalog_tsv(raw)
    assert len(tracks) == 2
    assert tracks[0].genre == "Rock"
    assert tracks[0].date == "2020"
    assert tracks[1].uri == "Music/B.flac"
    assert tracks[1].artist == "Beta"
    assert tracks[1].genre == ""
