"""Live MPD client wrapper for diskOS-turbo (snowsky-disk-fa08.local:6600)."""

from __future__ import annotations

from collections.abc import Callable
from typing import Any

from mpd import MPDClient

from .models import DeviceTarget, PlayerStatus, TrackInfo


def _first_tag(entry: dict[str, Any], key: str) -> str:
    val = entry.get(key)
    if val is None:
        return ""
    if isinstance(val, list):
        return str(val[0]) if val else ""
    return str(val)


def _to_float(val: Any, default: float = 0.0) -> float:
    try:
        return float(val)
    except (TypeError, ValueError):
        return default


def _to_int(val: Any, default: int = 0) -> int:
    try:
        return int(float(val))
    except (TypeError, ValueError):
        return default


def _to_bool(val: Any) -> bool:
    return str(val).strip().lower() in ("1", "true", "yes", "on")


def _song_to_track(song: dict[str, Any]) -> TrackInfo:
    return TrackInfo(
        uri=str(song["file"]),
        title=_first_tag(song, "title"),
        artist=_first_tag(song, "artist"),
        album_artist=_first_tag(song, "albumartist"),
        album=_first_tag(song, "album"),
        genre=_first_tag(song, "genre"),
        date=_first_tag(song, "date"),
        duration_s=max(0.0, _to_float(song.get("duration") or song.get("time"), 0.0)),
        last_modified=_first_tag(song, "last-modified"),
    )


class DiscMpdClient:
    """Context-managed wrapper around python-mpd2 for DISC control & catalog reads."""

    def __init__(
        self,
        target: DeviceTarget | None = None,
        timeout: float = 5.0,
        client_factory: Callable[[], Any] | None = None,
    ) -> None:
        self.target = target or DeviceTarget()
        self.timeout = timeout
        self._factory = client_factory or MPDClient
        self._client: Any = None

    def connect(self) -> DiscMpdClient:
        client = self._factory()
        client.timeout = self.timeout
        client.idletimeout = None
        client.connect(self.target.host, self.target.mpd_port)
        if self.target.mpd_password:
            client.password(self.target.mpd_password)
        self._client = client
        return self

    def close(self) -> None:
        if self._client is None:
            return
        try:
            self._client.close()
        except Exception:
            pass
        try:
            self._client.disconnect()
        except Exception:
            pass
        self._client = None

    def __enter__(self) -> DiscMpdClient:
        return self.connect()

    def __exit__(self, *_exc: object) -> None:
        self.close()

    @property
    def raw(self) -> Any:
        if self._client is None:
            raise RuntimeError("DiscMpdClient is not connected")
        return self._client

    def get_status(self) -> PlayerStatus:
        st = self.raw.status() or {}
        song = self.raw.currentsong() or {}
        state_raw = str(st.get("state", "unknown")).lower()
        state = state_raw if state_raw in ("play", "pause", "stop") else "unknown"
        vol = _to_int(st.get("volume", -1), -1)
        vol = max(-1, min(100, vol))
        return PlayerStatus(
            state=state,  # type: ignore[arg-type]
            volume=vol,
            repeat=_to_bool(st.get("repeat", 0)),
            random=_to_bool(st.get("random", 0)),
            single=_to_bool(st.get("single", 0)),
            crossfade=max(0, _to_int(st.get("xfade", 0), 0)),
            elapsed_s=max(0.0, _to_float(st.get("elapsed", 0.0), 0.0)),
            duration_s=max(0.0, _to_float(st.get("duration") or song.get("duration") or song.get("time"), 0.0)),
            queue_length=max(0, _to_int(st.get("playlistlength", 0), 0)),
            song_uri=_first_tag(song, "file"),
            song_title=_first_tag(song, "title"),
            song_artist=_first_tag(song, "artist") or _first_tag(song, "albumartist"),
            song_album=_first_tag(song, "album"),
            updating_db="updating_db" in st,
        )

    def control(self, action: str, value: str | None = None) -> PlayerStatus:
        act = action.strip().lower()
        c = self.raw
        if act == "play":
            c.play()
        elif act == "pause":
            c.pause(1)
        elif act == "toggle":
            cur = self.get_status()
            if cur.state == "play":
                c.pause(1)
            elif cur.state == "pause":
                c.pause(0)
            else:
                c.play()
        elif act == "stop":
            c.stop()
        elif act == "next":
            c.next()
        elif act in ("prev", "previous"):
            c.previous()
        elif act == "volume":
            if value is None:
                raise ValueError("volume requires a value (0-100)")
            lvl = max(0, min(100, int(value)))
            c.setvol(lvl)
        elif act == "seek":
            if value is None:
                raise ValueError("seek requires a value in seconds")
            c.seekcur(float(value))
        elif act == "repeat":
            c.repeat(1 if _to_bool(value) else 0)
        elif act == "random":
            c.random(1 if _to_bool(value) else 0)
        elif act == "single":
            c.single(1 if _to_bool(value) else 0)
        elif act == "crossfade":
            if value is None:
                raise ValueError("crossfade requires seconds (0-12)")
            c.crossfade(max(0, min(12, int(value))))
        elif act == "clear":
            c.clear()
        elif act == "update":
            if value:
                c.update(value)
            else:
                c.update()
        else:
            raise ValueError(f"Unsupported control action: {action!r}")
        return self.get_status()

    def list_catalog(self) -> list[TrackInfo]:
        entries = self.raw.listallinfo() or []
        return [_song_to_track(e) for e in entries if "file" in e and e["file"]]

    def list_queue(self) -> list[TrackInfo]:
        entries = self.raw.playlistinfo() or []
        return [_song_to_track(e) for e in entries if "file" in e and e["file"]]

    def trigger_update(self, path: str | None = None) -> str:
        job = self.raw.update(path) if path else self.raw.update()
        return str(job)
