"""Unit tests for AEGIS watchlist playlist generation and automatic ingest sync."""

from __future__ import annotations

import json
import subprocess
from pathlib import Path

from disc_companion.cli import main as cli_main
from disc_companion.ingest import ingest_directory
from disc_companion.models import DeviceTarget, TrackInfo, WatchlistMusicItem
from disc_companion.watchlist_playlists import (
    build_watchlist_playlists,
    list_echo_catalog_usb,
    match_watchlist_item,
    parse_watchlist_csv,
    parse_watchlist_yaml,
    sync_watchlist_playlists,
)

SAMPLE_YAML = """# Auto-synced watchlist
movies:
- title: Sicario
  category: movies
  retention: Rotate
music:
- title: Zodiac
  search_query: Zodiac
  category: music
  artist: Hakos Baelz
  type: album
  retention: Pin
- title: Too Sweet
  search_query: Too Sweet
  category: music
  artist: Hozier
  type: single
  playlist: Karaoke
  retention: Pin
- title: 'I Had Some Help'
  search_query: 'I Had Some Help'
  category: music
  artist: Post Malone feat. Morgan Wallen
  type: single
  playlist: Karaoke
  retention: Pin
- title: LANDER
  category: music
  artist: LiSA
  type: album
  playlist: J-Pop Mix
  retention: Pin
"""

SAMPLE_CSV = """\ufeffTitle,Category,Enabled,Retention,Artist,Type,Playlist,Notes
Too Sweet,Music,TRUE,Pin,Hozier,single,,Karaoke Catch-Up (Reference)
Pasilyo,Music,TRUE,Pin,SunKissed Lola,single,OPM Karaoke,Karaoke Catch-Up (Reference)
Riptide,Music,TRUE,Pin,Vance Joy,single,,Playlist: Road Trip
Disabled Song,Music,FALSE,Pin,Someone,single,,Karaoke
Zodiac,Music,TRUE,Pin,Hakos Baelz,album,,Most-Listened Albums
"""


def test_parse_watchlist_yaml_and_csv():
    yaml_items = parse_watchlist_yaml(SAMPLE_YAML)
    assert len(yaml_items) == 4
    assert yaml_items[0].title == "Zodiac"
    assert yaml_items[0].playlist == ""
    assert yaml_items[1] == WatchlistMusicItem(
        title="Too Sweet",
        artist="Hozier",
        item_type="single",
        playlist="Karaoke",
    )
    assert yaml_items[2].title == "I Had Some Help"
    assert yaml_items[2].artist == "Post Malone feat. Morgan Wallen"
    assert yaml_items[3].playlist == "J-Pop Mix"

    csv_items = parse_watchlist_csv(SAMPLE_CSV)
    assert len(csv_items) == 4
    assert csv_items[0].playlist == "Karaoke"
    assert csv_items[1].playlist == "OPM Karaoke"
    assert csv_items[2].playlist == "Road Trip"
    assert csv_items[3].playlist == ""


def test_match_watchlist_item_excludes_instrumentals_and_handles_feat_and_albums():
    catalog = [
        TrackInfo(
            uri="Music/Hozier/2024 - Unreal Unearth_ Unaired/01. Too Sweet (2024 Remaster).flac",
            title="Too Sweet (2024 Remaster)",
            artist="Hozier",
            album_artist="Hozier",
            album="Unreal Unearth: Unaired",
        ),
        TrackInfo(
            uri="Music/Hozier/2024 - Unreal Unearth_ Unaired/02. Too Sweet (Instrumental).flac",
            title="Too Sweet (Instrumental)",
            artist="Hozier",
            album_artist="Hozier",
            album="Unreal Unearth: Unaired",
        ),
        TrackInfo(
            uri="Music/Post Malone/2024 - F-1 Trillion/01. I Had Some Help.flac",
            title="",
            artist="Post Malone",
            album_artist="Post Malone",
            album="F-1 Trillion",
        ),
        TrackInfo(
            uri="Music/LiSA/2022 - LANDER/01. 往け.flac",
            title="往け",
            artist="LiSA",
            album_artist="LiSA",
            album="LANDER",
        ),
        TrackInfo(
            uri="Music/LiSA/2022 - LANDER/02. 往け (Off Vocal).flac",
            title="往け (Off Vocal)",
            artist="LiSA",
            album_artist="LiSA",
            album="LANDER",
        ),
    ]

    sweet_hits = match_watchlist_item(
        WatchlistMusicItem(title="Too Sweet", artist="Hozier", item_type="single", playlist="Karaoke"),
        catalog,
    )
    assert [t.uri for t in sweet_hits] == [
        "Music/Hozier/2024 - Unreal Unearth_ Unaired/01. Too Sweet (2024 Remaster).flac"
    ]

    feat_hits = match_watchlist_item(
        WatchlistMusicItem(
            title="I Had Some Help",
            artist="Post Malone feat. Morgan Wallen",
            item_type="single",
            playlist="Karaoke",
        ),
        catalog,
    )
    assert [t.uri for t in feat_hits] == [
        "Music/Post Malone/2024 - F-1 Trillion/01. I Had Some Help.flac"
    ]

    items = parse_watchlist_yaml(SAMPLE_YAML)
    playlists, unmatched = build_watchlist_playlists(items, catalog)
    by_name = {pl.name: pl for pl in playlists}
    assert by_name["Karaoke"].uris == [
        "Music/Hozier/2024 - Unreal Unearth_ Unaired/01. Too Sweet (2024 Remaster).flac",
        "Music/Post Malone/2024 - F-1 Trillion/01. I Had Some Help.flac",
    ]
    assert by_name["J-Pop Mix"].uris == ["Music/LiSA/2022 - LANDER/01. 往け.flac"]
    assert unmatched == {}


def test_list_echo_catalog_usb_parses_disc_sh_output(tmp_path: Path):
    disc_sh = tmp_path / "disc-sh"
    disc_sh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")

    stdout = (
        "$ mpc listall -f '%file%\t%artist%\t%albumartist%\t%album%\t%title%'\n"
        "Music/Hozier/2024 - Too Sweet/01. Too Sweet.flac\tHozier\tHozier\tToo Sweet\tToo Sweet\n"
        "[rc=0]\n"
    )
    tracks = list_echo_catalog_usb(
        disc_sh,
        runner=lambda cmd, **_kw: subprocess.CompletedProcess(cmd, 0, stdout=stdout, stderr=""),
    )
    assert len(tracks) == 1
    assert tracks[0].uri == "Music/Hozier/2024 - Too Sweet/01. Too Sweet.flac"
    assert tracks[0].title == "Too Sweet"


def test_sync_watchlist_playlists_usb_and_sftp_mocked(tmp_path: Path):
    wl_path = tmp_path / "watchlist.yaml"
    wl_path.write_text(SAMPLE_YAML, encoding="utf-8")
    disc_sh = tmp_path / "disc-sh"
    disc_sh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    out_dir = tmp_path / "playlists"

    catalog = [
        TrackInfo(
            uri="Music/Hozier/2024 - Too Sweet/01. Too Sweet.flac",
            title="Too Sweet",
            artist="Hozier",
            album_artist="Hozier",
            album="Too Sweet",
        )
    ]

    usb_cmds: list[list[str]] = []
    res_usb = sync_watchlist_playlists(
        watchlist_source=wl_path,
        transport="usb",
        catalog=catalog,
        out_dir=out_dir,
        disc_sh_path=disc_sh,
        runner=lambda cmd, **_kw: (
            usb_cmds.append(list(cmd)) or subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")
        ),
    )
    assert res_usb.pushed_files == ["Karaoke.m3u"]
    assert res_usb.unmatched_items == {
        "Karaoke": ["Post Malone feat. Morgan Wallen - I Had Some Help"],
        "J-Pop Mix": ["LiSA - LANDER"],
    }
    assert (out_dir / "Karaoke.m3u").read_text(encoding="utf-8") == (
        "#EXTM3U\nMusic/Hozier/2024 - Too Sweet/01. Too Sweet.flac\n"
    )
    assert any(
        "--push" in c and "/usr/data/discfw/mpd/playlists/Karaoke.m3u" in c for c in usb_cmds
    )

    sftp_cmds: list[list[str]] = []
    res_sftp = sync_watchlist_playlists(
        watchlist_source=wl_path,
        target=DeviceTarget(host="10.0.0.41"),
        transport="sftp",
        catalog=catalog,
        runner=lambda cmd, **_kw: (
            sftp_cmds.append(list(cmd)) or subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")
        ),
    )
    assert res_sftp.pushed_files == ["Karaoke.m3u"]
    assert any(c[0] == "scp" and "root@10.0.0.41:/usr/data/discfw/mpd/playlists/" in c for c in sftp_cmds)


def test_ingest_directory_with_watchlist_creates_and_pushes_playlist_usb(tmp_path: Path):
    music_root = tmp_path / "Music"
    album_dir = music_root / "Hozier" / "2024 - Too Sweet"
    album_dir.mkdir(parents=True)
    (album_dir / "01. Too Sweet.flac").write_bytes(b"fLaC-audio")
    (album_dir / "02. Too Sweet (Instrumental).flac").write_bytes(b"fLaC-inst")
    (album_dir / "cover.jpg").write_bytes(b"")

    wl_path = tmp_path / "watchlist.yaml"
    wl_path.write_text(SAMPLE_YAML, encoding="utf-8")
    disc_sh = tmp_path / "disc-sh"
    disc_sh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    pl_out = tmp_path / "pl_out"

    cmds: list[list[str]] = []

    def fake_run(cmd, **_kw):
        cmds.append(list(cmd))
        if len(cmd) >= 2 and "mpc listall" in cmd[1]:
            return subprocess.CompletedProcess(
                cmd,
                0,
                stdout="$ mpc listall\nMusic/Post Malone/2024 - F-1 Trillion/01. I Had Some Help.flac\tPost Malone\tPost Malone\tF-1 Trillion\tI Had Some Help\n[rc=0]\n",
                stderr="",
            )
        return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

    class FakeMpdCtx:
        def __init__(self, _t: DeviceTarget) -> None:
            pass

        def __enter__(self):
            return self

        def __exit__(self, *_a):
            return None

        def trigger_update(self, _path: str | None = None) -> str:
            return "99"

    res = ingest_directory(
        music_root,
        transport="usb",
        skip_replaygain=True,
        skip_cover_extract=True,
        skip_albumartist=True,
        disc_sh_path=disc_sh,
        watchlist_source=wl_path,
        playlist_out_dir=pl_out,
        runner=fake_run,
        which_fn=lambda _n: None,
        mpd_factory=FakeMpdCtx,  # type: ignore[arg-type]
    )
    assert res.playlists_generated == ["Karaoke.m3u"]
    assert res.playlists_pushed == ["Karaoke.m3u"]
    m3u_text = (pl_out / "Karaoke.m3u").read_text(encoding="utf-8")
    assert "Music/Hozier/2024 - Too Sweet/01. Too Sweet.flac" in m3u_text
    assert "Music/Post Malone/2024 - F-1 Trillion/01. I Had Some Help.flac" in m3u_text
    assert "Instrumental" not in m3u_text
    assert any(
        "--push" in c and "/usr/data/discfw/mpd/playlists/Karaoke.m3u" in c for c in cmds
    )


def test_cli_sync_playlists_dry_run(tmp_path: Path, capsys):
    wl_path = tmp_path / "watchlist.yaml"
    wl_path.write_text(SAMPLE_YAML, encoding="utf-8")
    local_dir = tmp_path / "Music"
    song_dir = local_dir / "Vance Joy" / "2013 - Riptide"
    song_dir.mkdir(parents=True)
    (song_dir / "01. Riptide.flac").write_bytes(b"fLaC")

    csv_path = tmp_path / "watchlist.csv"
    csv_path.write_text(SAMPLE_CSV, encoding="utf-8")

    rc = cli_main(
        [
            "sync-playlists",
            "--watchlist",
            str(csv_path),
            "--local-dir",
            str(local_dir),
            "--transport",
            "dry-run",
        ]
    )
    assert rc == 0
    payload = json.loads(capsys.readouterr().out)
    assert payload["transport"] == "dry-run"
    assert payload["playlists_generated"]["Road Trip"] == [
        "Music/Vance Joy/2013 - Riptide/01. Riptide.flac"
    ]
