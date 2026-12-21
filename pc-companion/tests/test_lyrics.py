"""Unit tests for LRCLIB synced/plain lyrics fetcher."""

from __future__ import annotations

import io
import json
import subprocess
import urllib.error
import urllib.parse
from email.message import Message
from pathlib import Path

from disc_companion.lyrics import (
    LRCLIB_USER_AGENT,
    LrclibClient,
    TrackMetadata,
    fetch_lyrics_for_directory,
    score_candidate,
)


class _FakeResp:
    def __init__(self, payload: object) -> None:
        self._raw = json.dumps(payload).encode("utf-8")

    def read(self) -> bytes:
        return self._raw

    def __enter__(self) -> _FakeResp:
        return self

    def __exit__(self, *_a: object) -> None:
        return None


def test_lrclib_v2_to_v1_fallback_and_retry_after():
    seen_urls: list[str] = []
    seen_uas: list[str | None] = []
    sleeps: list[float] = []
    attempts = {"count": 0}

    def fake_open(req, timeout=15.0):  # noqa: ARG001
        seen_urls.append(req.full_url)
        seen_uas.append(req.get_header("User-agent"))
        attempts["count"] += 1
        if "/api/v2/search" in req.full_url:
            raise urllib.error.HTTPError(req.full_url, 404, "Not Found", Message(), io.BytesIO(b""))
        if attempts["count"] == 2:
            hdrs = Message()
            hdrs["Retry-After"] = "2"
            raise urllib.error.HTTPError(req.full_url, 429, "Too Many Requests", hdrs, io.BytesIO(b""))
        return _FakeResp(
            [
                {
                    "id": 42,
                    "trackName": "HELP!!",
                    "artistName": "Kobo Kanaeru",
                    "albumName": "HELP!!",
                    "duration": 175,
                    "instrumental": False,
                    "syncedLyrics": "[00:01.00] Help!\n",
                }
            ]
        )

    client = LrclibClient(delay_s=0.35, opener=fake_open, sleep_fn=sleeps.append)
    results = client.search("HELP!!", "Kobo Kanaeru", "HELP!!")
    assert len(results) == 1
    assert results[0]["id"] == 42
    assert any("/api/v2/search" in u for u in seen_urls)
    assert any("/api/search?" in u for u in seen_urls)
    assert all(ua == LRCLIB_USER_AGENT for ua in seen_uas)
    assert 2.0 in sleeps


def test_score_candidate_prefers_synced_and_duration_match():
    meta = TrackMetadata(
        path=Path("01.flac"),
        title="Idol",
        artist="YOASOBI",
        album_artist="YOASOBI",
        album="THE BOOK 3",
        duration_s=213.0,
    )
    bad_dur = {
        "trackName": "Idol",
        "artistName": "YOASOBI",
        "albumName": "THE BOOK 3",
        "duration": 260.0,
        "syncedLyrics": "[00:01.00] wrong",
    }
    good_synced = {
        "trackName": "Idol",
        "artistName": "YOASOBI",
        "albumName": "THE BOOK 3",
        "duration": 213.2,
        "syncedLyrics": "[00:01.00] right",
    }
    plain_only = {
        "trackName": "Idol",
        "artistName": "YOASOBI",
        "albumName": "THE BOOK 3",
        "duration": 213.0,
        "plainLyrics": "plain text",
    }
    assert score_candidate(good_synced, meta) > score_candidate(bad_dur, meta)
    assert score_candidate(good_synced, meta) > score_candidate(plain_only, meta)
    assert score_candidate(plain_only, meta, synced_only=True) < 0


def test_fetch_lyrics_for_directory_skips_instrumental_and_writes_utf8_lf(tmp_path: Path):
    album = tmp_path / "Ouro Kronii" / "2024 - 蒼天に燃ゆ"
    album.mkdir(parents=True)
    t1 = album / "01. 蒼天に燃ゆ.flac"
    t2 = album / "02. 蒼天に燃ゆ (Instrumental).flac"
    t3 = album / "03. Existing.flac"
    t1.write_bytes(b"fLaC")
    t2.write_bytes(b"fLaC")
    t3.write_bytes(b"fLaC")
    (album / "03. Existing.lrc").write_text("[00:00.00] Keep me\n", encoding="utf-8")

    def fake_runner(cmd, **_kwargs):
        target = Path(cmd[-1])
        if target.name.startswith("01."):
            out = "9600000\n48000\nTITLE=蒼天に燃ゆ\nARTIST=Ouro Kronii\nALBUMARTIST=Ouro Kronii\nALBUM=蒼天に燃ゆ\n"
        elif target.name.startswith("02."):
            out = "9600000\n48000\nTITLE=蒼天に燃ゆ (Instrumental)\nARTIST=Ouro Kronii\n"
        else:
            out = "9600000\n48000\nTITLE=Existing\nARTIST=Ouro Kronii\n"
        return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")

    def fake_open(req, timeout=15.0):  # noqa: ARG001
        return _FakeResp(
            [
                {
                    "id": 99,
                    "trackName": "蒼天に燃ゆ",
                    "artistName": "Ouro Kronii",
                    "albumName": "蒼天に燃ゆ",
                    "duration": 200.0,
                    "instrumental": False,
                    "syncedLyrics": "[00:05.00] 蒼天に燃ゆ\r\n[00:10.00] どこまでも",
                }
            ]
        )

    client = LrclibClient(delay_s=0.0, opener=fake_open, sleep_fn=lambda _s: None)
    res = fetch_lyrics_for_directory(
        tmp_path,
        client=client,
        runner=fake_runner,
        which_fn=lambda n: "/usr/bin/metaflac" if n == "metaflac" else None,
    )
    assert res.fetched == ["Ouro Kronii/2024 - 蒼天に燃ゆ/01. 蒼天に燃ゆ.lrc"]
    assert res.skipped_instrumental == ["Ouro Kronii/2024 - 蒼天に燃ゆ/02. 蒼天に燃ゆ (Instrumental).flac"]
    assert res.skipped_existing == ["Ouro Kronii/2024 - 蒼天に燃ゆ/03. Existing.flac"]
    raw = (album / "01. 蒼天に燃ゆ.lrc").read_bytes()
    assert not raw.startswith(b"\xef\xbb\xbf")
    assert b"\r\n" not in raw
    assert raw.decode("utf-8") == "[00:05.00] 蒼天に燃ゆ\n[00:10.00] どこまでも\n"


def test_fetch_lyrics_normalizes_remaster_feat_symbols_and_collab_artist(tmp_path: Path):
    album1 = tmp_path / "Metallica" / "1986 - Master of Puppets"
    album2 = tmp_path / "Myles Smith" / "2024 - A Minute"
    album3 = tmp_path / "SawanoHiroyuki[nZk]" / "2023 - V"
    album1.mkdir(parents=True)
    album2.mkdir(parents=True)
    album3.mkdir(parents=True)

    f1 = album1 / "01. Battery (2017 Remastered).flac"
    f2 = album2 / "03. Waste (feat. James Bay).mp3"
    f3 = album3 / "04. B∀LK.flac"
    f4 = album3 / "11. 地球という名の都.flac"
    for f in (f1, f2, f3, f4):
        f.write_bytes(b"audio")

    def fake_runner(cmd, **_kwargs):
        target = Path(cmd[-1])
        if "Battery" in target.name:
            out = "15024000\n48000\nTITLE=Battery (2017 Remastered)\nARTIST=Metallica\nALBUM=Master of Puppets\n"
        elif "Waste" in target.name:
            return subprocess.CompletedProcess(
                cmd,
                0,
                stdout=json.dumps(
                    {
                        "format": {
                            "duration": "195.0",
                            "tags": {
                                "TITLE": "Waste (feat. James Bay)",
                                "ARTIST": "Myles Smith",
                                "ALBUM": "A Minute...",
                            },
                        }
                    }
                ),
                stderr="",
            )
        elif "B∀LK" in target.name:
            out = "9600000\n48000\nTITLE=B∀LK\nARTIST=SawanoHiroyuki[nZk]:suis\nALBUM=V\n"
        else:
            out = "12000000\n48000\nTITLE=地球という名の都\nARTIST=SawanoHiroyuki[nZk]:ASKA\nALBUM=V\n"
        return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")

    seen_queries: list[tuple[str, str, str]] = []

    def fake_open(req, timeout=15.0):  # noqa: ARG001
        parsed = urllib.parse.urlparse(req.full_url)
        qs = urllib.parse.parse_qs(parsed.query)
        t = qs.get("track_name", [""])[0]
        a = qs.get("artist_name", [""])[0]
        alb = qs.get("album_name", [""])[0]
        seen_queries.append((t, a, alb))

        if t == "Battery" and a == "Metallica" and alb == "":
            return _FakeResp([{"id": 1, "trackName": "Battery", "artistName": "Metallica", "duration": 313.0, "syncedLyrics": "[00:10.00] Battery"}])
        if t == "Waste" and a == "Myles Smith" and alb == "":
            return _FakeResp([{"id": 2, "trackName": "Waste", "artistName": "Myles Smith", "duration": 195.0, "syncedLyrics": "[00:05.00] Waste"}])
        if t == "BALK" and a == "SawanoHiroyuki[nZk]" and alb == "":
            return _FakeResp([{"id": 3, "trackName": "B∀LK", "artistName": "SawanoHiroyuki[nZk]", "duration": 200.0, "syncedLyrics": "[00:08.00] BALK"}])
        if t == "地球という名の都" and a == "SawanoHiroyuki[nZk]" and alb == "":
            return _FakeResp([{"id": 4, "trackName": "地球という名の都", "artistName": "SawanoHiroyuki[nZk]", "duration": 250.0, "syncedLyrics": "[00:12.00] 地球"}])
        return _FakeResp([])

    client = LrclibClient(delay_s=0.0, opener=fake_open, sleep_fn=lambda _s: None)
    res = fetch_lyrics_for_directory(
        tmp_path,
        client=client,
        runner=fake_runner,
        which_fn=lambda n: f"/usr/bin/{n}" if n in ("metaflac", "ffprobe") else None,
    )
    assert res.errors == []
    assert res.not_found == []
    assert len(res.fetched) == 4
    assert ("Battery", "Metallica", "") in seen_queries
    assert ("Waste", "Myles Smith", "") in seen_queries
    assert ("BALK", "SawanoHiroyuki[nZk]", "") in seen_queries
    assert ("地球という名の都", "SawanoHiroyuki[nZk]", "") in seen_queries
