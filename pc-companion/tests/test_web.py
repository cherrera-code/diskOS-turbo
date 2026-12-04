"""Unit tests for lightweight local web dashboard endpoints."""

from __future__ import annotations

import http.client
import json
import threading

from disc_companion.models import DeviceTarget, PlayerStatus
from disc_companion.web import create_server


class StubMpd:
    def __init__(self, state: dict[str, object]) -> None:
        self._state = state

    def __enter__(self) -> StubMpd:
        return self

    def __exit__(self, *_a: object) -> None:
        return None

    def get_status(self) -> PlayerStatus:
        return PlayerStatus(**self._state)  # type: ignore[arg-type]

    def control(self, action: str, value: str | None = None) -> PlayerStatus:
        if action == "toggle":
            self._state["state"] = "pause" if self._state["state"] == "play" else "play"
        elif action == "volume" and value is not None:
            self._state["volume"] = int(value)
        else:
            raise ValueError(f"bad action: {action}")
        return self.get_status()


def test_web_dashboard_routes():
    shared = {"state": "play", "volume": 40, "crossfade": 2, "song_title": "Dawn", "song_artist": "Alpha Band"}
    srv = create_server(DeviceTarget(), bind="127.0.0.1", port=0, mpd_factory=lambda _t: StubMpd(shared))  # type: ignore[arg-type]
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    try:
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        conn.request("GET", "/")
        resp = conn.getresponse()
        assert resp.status == 200
        body = resp.read().decode("utf-8")
        assert "diskOS-turbo Companion" in body

        conn.request("GET", "/api/status")
        resp = conn.getresponse()
        assert resp.status == 200
        data = json.loads(resp.read().decode("utf-8"))
        assert data["state"] == "play"
        assert data["song_title"] == "Dawn"

        conn.request(
            "POST",
            "/api/control",
            body=json.dumps({"action": "toggle"}).encode("utf-8"),
            headers={"Content-Type": "application/json"},
        )
        resp = conn.getresponse()
        assert resp.status == 200
        data = json.loads(resp.read().decode("utf-8"))
        assert data["state"] == "pause"

        conn.request(
            "POST",
            "/api/control",
            body=json.dumps({"action": "bogus"}).encode("utf-8"),
            headers={"Content-Type": "application/json"},
        )
        resp = conn.getresponse()
        assert resp.status == 400
        resp.read()

        conn.request("GET", "/nope")
        resp = conn.getresponse()
        assert resp.status == 404
        resp.read()
        conn.close()
    finally:
        srv.shutdown()
        srv.server_close()
        t.join(timeout=2)
