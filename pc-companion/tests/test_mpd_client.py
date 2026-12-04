"""Unit tests for DiscMpdClient with mocked python-mpd2 transport."""

from __future__ import annotations

import pytest

from disc_companion.models import DeviceTarget
from disc_companion.mpd_client import DiscMpdClient


class FakeMPD:
    def __init__(self) -> None:
        self.timeout = None
        self.idletimeout = None
        self.connected: tuple[str, int] | None = None
        self.pw: str | None = None
        self.calls: list[tuple[str, tuple[object, ...]]] = []
        self.state = "play"
        self.vol = 50
        self.xfade = 3

    def connect(self, host: str, port: int) -> None:
        self.connected = (host, port)

    def password(self, pw: str) -> None:
        self.pw = pw

    def close(self) -> None:
        self.calls.append(("close", ()))

    def disconnect(self) -> None:
        self.calls.append(("disconnect", ()))

    def status(self) -> dict[str, str]:
        return {
            "state": self.state,
            "volume": str(self.vol),
            "repeat": "0",
            "random": "1",
            "single": "0",
            "xfade": str(self.xfade),
            "elapsed": "42.5",
            "duration": "180.0",
            "playlistlength": "4",
        }

    def currentsong(self) -> dict[str, object]:
        return {
            "file": "Alpha Band/01 Dawn.flac",
            "title": ["Dawn"],
            "artist": ["Alpha Band", "Guest"],
            "album": "First Light",
            "duration": "180.0",
        }

    def listallinfo(self) -> list[dict[str, object]]:
        return [
            {"directory": "Alpha Band"},
            {"file": "Alpha Band/01 Dawn.flac", "title": "Dawn", "artist": "Alpha Band", "genre": ["Rock", "Indie"], "duration": "180"},
            {"file": "Beta Duo/01 Left.ogg", "title": "Left", "albumartist": "Beta Duo", "duration": "200"},
        ]

    def playlistinfo(self) -> list[dict[str, object]]:
        return [{"file": "Alpha Band/01 Dawn.flac", "title": "Dawn", "artist": "Alpha Band"}]

    def pause(self, flag: int) -> None:
        self.calls.append(("pause", (flag,)))
        self.state = "pause" if flag else "play"

    def play(self) -> None:
        self.calls.append(("play", ()))
        self.state = "play"

    def stop(self) -> None:
        self.calls.append(("stop", ()))
        self.state = "stop"

    def next(self) -> None:
        self.calls.append(("next", ()))

    def previous(self) -> None:
        self.calls.append(("previous", ()))

    def setvol(self, v: int) -> None:
        self.calls.append(("setvol", (v,)))
        self.vol = v

    def crossfade(self, s: int) -> None:
        self.calls.append(("crossfade", (s,)))
        self.xfade = s

    def update(self, path: str | None = None) -> str:
        self.calls.append(("update", (path,)))
        return "7"


def test_mpd_client_status_catalog_and_controls():
    fake = FakeMPD()
    tgt = DeviceTarget(host="10.0.0.41", mpd_port=6600, mpd_password="secret")
    with DiscMpdClient(tgt, client_factory=lambda: fake) as mpd:
        assert fake.connected == ("10.0.0.41", 6600)
        assert fake.pw == "secret"

        st = mpd.get_status()
        assert st.state == "play"
        assert st.volume == 50
        assert st.crossfade == 3
        assert st.song_title == "Dawn"
        assert st.song_artist == "Alpha Band"

        st2 = mpd.control("toggle")
        assert st2.state == "pause"

        st3 = mpd.control("volume", "150")
        assert st3.volume == 100  # clamped

        st4 = mpd.control("crossfade", "6")
        assert st4.crossfade == 6

        cat = mpd.list_catalog()
        assert len(cat) == 2
        assert cat[0].genre == "Rock"
        assert cat[1].effective_artist == "Beta Duo"

        q = mpd.list_queue()
        assert len(q) == 1
        assert mpd.trigger_update("Alpha Band") == "7"

        with pytest.raises(ValueError):
            mpd.control("unknown_action")

    assert ("disconnect", ()) in fake.calls
