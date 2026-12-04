"""Lightweight local HTTP web dashboard for diskOS-turbo (stdlib http.server)."""

from __future__ import annotations

import json
from collections.abc import Callable
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any

from .models import DeviceTarget
from .mpd_client import DiscMpdClient

_HTML = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>diskOS-turbo Companion</title>
<style>
  :root { --bg:#0d0f12; --card:#171b21; --fg:#e8edf2; --dim:#8b95a5; --accent:#009688; }
  body { margin:0; font:15px/1.45 system-ui,-apple-system,sans-serif; background:var(--bg); color:var(--fg); display:grid; place-items:center; min-height:100vh; }
  .dial { width:340px; padding:26px; border-radius:28px; background:var(--card); box-shadow:0 16px 48px rgba(0,0,0,.45); text-align:center; }
  h1 { margin:0 0 4px; font-size:13px; letter-spacing:.08em; text-transform:uppercase; color:var(--accent); }
  .title { font-size:20px; font-weight:700; margin:12px 0 4px; min-height:28px; }
  .sub { color:var(--dim); font-size:14px; margin:0 0 16px; min-height:20px; }
  .controls { display:flex; justify-content:center; gap:12px; margin:16px 0; }
  button { background:#232a33; color:var(--fg); border:0; border-radius:999px; padding:10px 18px; font-size:14px; font-weight:600; cursor:pointer; }
  button.primary { background:var(--accent); color:#041311; }
  button:hover { filter:brightness(1.12); }
  .meta { display:flex; justify-content:space-between; color:var(--dim); font-size:12px; margin-top:14px; }
  input[type=range] { width:100%; accent-color:var(--accent); }
  .err { color:#ef6b73; font-size:12px; min-height:16px; margin-top:8px; }
</style>
</head>
<body>
<div class="dial">
  <h1>diskOS-turbo Companion</h1>
  <div id="title" class="title">Connecting...</div>
  <div id="sub" class="sub"></div>
  <div class="controls">
    <button onclick="ctrl('prev')">Prev</button>
    <button id="playbtn" class="primary" onclick="ctrl('toggle')">Play / Pause</button>
    <button onclick="ctrl('next')">Next</button>
  </div>
  <label style="display:block;text-align:left;font-size:12px;color:var(--dim)">Volume <span id="volv">--</span>%</label>
  <input id="vol" type="range" min="0" max="100" value="0" onchange="ctrl('volume', this.value)">
  <div class="meta">
    <span id="state">state: --</span>
    <span id="xfade">xfade: 0s</span>
    <span id="qlen">queue: 0</span>
  </div>
  <div id="err" class="err"></div>
</div>
<script>
async function refresh() {
  try {
    const r = await fetch('/api/status');
    const d = await r.json();
    if (!r.ok) throw new Error(d.error || r.statusText);
    document.getElementById('title').textContent = d.song_title || d.song_uri || 'Stopped';
    document.getElementById('sub').textContent = [d.song_artist, d.song_album].filter(Boolean).join(' — ');
    document.getElementById('playbtn').textContent = d.state === 'play' ? 'Pause' : 'Play';
    document.getElementById('state').textContent = 'state: ' + d.state;
    document.getElementById('xfade').textContent = 'xfade: ' + d.crossfade + 's';
    document.getElementById('qlen').textContent = 'queue: ' + d.queue_length;
    if (d.volume >= 0) {
      document.getElementById('vol').value = d.volume;
      document.getElementById('volv').textContent = d.volume;
    }
    document.getElementById('err').textContent = '';
  } catch (e) {
    document.getElementById('err').textContent = e.message;
  }
}
async function ctrl(action, value = null) {
  try {
    const r = await fetch('/api/control', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({action, value})
    });
    const d = await r.json();
    if (!r.ok) throw new Error(d.error || r.statusText);
    refresh();
  } catch (e) {
    document.getElementById('err').textContent = e.message;
  }
}
refresh();
setInterval(refresh, 3000);
</script>
</body>
</html>
"""


def create_server(
    target: DeviceTarget,
    bind: str = "127.0.0.1",
    port: int = 8765,
    mpd_factory: Callable[[DeviceTarget], DiscMpdClient] = DiscMpdClient,
) -> ThreadingHTTPServer:
    """Build a ThreadingHTTPServer bound to bind:port serving the companion dashboard."""

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args: Any) -> None:  # noqa: A002
            return

        def _send_json(self, payload: dict[str, Any], status: int = HTTPStatus.OK) -> None:
            raw = json.dumps(payload).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:  # noqa: N802
            if self.path == "/" or self.path == "/index.html":
                raw = _HTML.encode("utf-8")
                self.send_response(HTTPStatus.OK)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
                return
            if self.path == "/api/status":
                try:
                    with mpd_factory(target) as mpd:
                        st = mpd.get_status()
                    self._send_json(st.model_dump())
                except Exception as exc:
                    self._send_json({"error": str(exc)}, status=HTTPStatus.BAD_GATEWAY)
                return
            self._send_json({"error": "not found"}, status=HTTPStatus.NOT_FOUND)

        def do_POST(self) -> None:  # noqa: N802
            if self.path != "/api/control":
                self._send_json({"error": "not found"}, status=HTTPStatus.NOT_FOUND)
                return
            try:
                length = int(self.headers.get("Content-Length", "0"))
                body = self.rfile.read(length) if length > 0 else b"{}"
                data = json.loads(body.decode("utf-8"))
                action = str(data.get("action", "")).strip()
                value = data.get("value")
                val_str = None if value is None else str(value)
                with mpd_factory(target) as mpd:
                    st = mpd.control(action, val_str)
                self._send_json(st.model_dump())
            except ValueError as exc:
                self._send_json({"error": str(exc)}, status=HTTPStatus.BAD_REQUEST)
            except Exception as exc:
                self._send_json({"error": str(exc)}, status=HTTPStatus.BAD_GATEWAY)

    return ThreadingHTTPServer((bind, port), Handler)
