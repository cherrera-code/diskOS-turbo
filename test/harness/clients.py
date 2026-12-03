import socket
import threading
import time

from .proto import LineClient, ProtocolError, parse_kv


class SysError(ProtocolError):
    pass


class Sys:
    def __init__(self, sock_path, timeout=10.0):
        self.c = LineClient(sock_path, timeout=timeout)

    def close(self):
        self.c.close()

    def cmd(self, *words):
        r = self.c.request(*words)
        if not r.ok:
            raise SysError(f"discsys {' '.join(map(str, words))}: {r.last}")
        return r

    def raw(self, *words):
        return self.c.request(*words)

    def get(self, key):
        return self.cmd("get", key).kv["val"]

    def set(self, key, val):
        r = self.c.request_line(f"set {key} {val}")
        if not r.ok:
            raise SysError(f"discsys set {key} {val}: {r.last}")

    def reset(self, key):
        self.cmd("reset", key)

    def list(self, prefix=""):
        out = {}
        for line in self.cmd("list", prefix).lines:
            kv = parse_kv("= " + line)
            out[kv["key"]] = kv
        return out

    def schema(self, prefix=""):
        out = []
        for line in self.cmd("schema", prefix).lines:
            kv = parse_kv("= " + line)
            for k in ("min", "max", "step"):
                kv[k] = int(kv[k])
            kv["options"] = [c.split("=", 1) for c in kv["choices"].split("|")] if kv["choices"] else []
            out.append(kv)
        return out

    def state(self):
        r = self.cmd("state")
        return parse_kv("= " + r.lines[0]) if r.lines else r.kv


class SysWatch:
    def __init__(self, sock_path):
        self.path = sock_path
        self.events = []
        self.cond = threading.Condition()
        self.stop = False
        self.conns = 0
        self.synced = 0
        self.c = None
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.stop:
            c = LineClient(self.path, timeout=1.0)
            try:
                c.connect(wait=2.0)
                c.sock.sendall(b"hello\n")
                with self.cond:
                    self.c = c
                while not self.stop:
                    try:
                        line = c.readline(timeout=0.5)
                    except TimeoutError:
                        continue
                    with self.cond:
                        if line.startswith("!"):
                            self.events.append((time.monotonic(), line.partition(" ")[0][1:], parse_kv(line)))
                        elif line.startswith("ok key="):
                            self.synced += 1
                        elif line.startswith("ok"):
                            self.conns += 1
                        self.cond.notify_all()
            except (OSError, ConnectionError):
                time.sleep(0.2)
            finally:
                with self.cond:
                    self.c = None
                    self.cond.notify_all()
                c.close()

    def close(self):
        self.stop = True
        self.thread.join(timeout=3)

    def wait_connected(self, more_than, timeout=20.0):
        with self.cond:
            if not self.cond.wait_for(lambda: self.conns > more_than, timeout):
                raise TimeoutError("discsys event watcher did not connect")

    def mark(self):
        with self.cond:
            c, want = self.c, self.synced + 1
        if c:
            try:
                c.sock.sendall(b"get power.battery\n")
            except OSError:
                c = None
        with self.cond:
            if c and not self.cond.wait_for(lambda: self.synced >= want or self.c is not c, 5.0):
                raise TimeoutError("discsys event watcher: no reply to the sync request")
            return len(self.events)

    def since(self, mark, name=None):
        with self.cond:
            return [e for e in self.events[mark:] if name is None or e[1] == name]

    def wait(self, name, pred=lambda kv: True, *, since, timeout=10.0):
        deadline = time.monotonic() + timeout
        with self.cond:
            while True:
                for _, n, kv in self.events[since:]:
                    if n == name and pred(kv):
                        return kv
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError(f"no !{name} event")
                self.cond.wait(remaining)


class MpdError(Exception):
    pass


class Mpd:
    def __init__(self, sock_path, timeout=10.0):
        self.path = sock_path
        self.timeout = timeout
        self.sock = None
        self.buf = b""

    def connect(self, wait=10.0):
        deadline = time.monotonic() + wait
        while True:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                s.connect(self.path)
                s.settimeout(self.timeout)
                self.sock, self.buf = s, b""
                greeting = self._line()
                if not greeting.startswith("OK MPD"):
                    raise MpdError(greeting)
                return
            except (OSError, TimeoutError):
                s.close()
                self.sock = None
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.05)

    def close(self):
        if self.sock:
            self.sock.close()
            self.sock = None

    def _line(self):
        while b"\n" not in self.buf:
            data = self.sock.recv(65536)
            if not data:
                raise ConnectionError("MPD closed the connection")
            self.buf += data
        line, _, self.buf = self.buf.partition(b"\n")
        return line.decode(errors="replace")

    def _send(self, line):
        if not self.sock:
            self.connect()
        try:
            self.sock.sendall(line.encode() + b"\n")
        except OSError:
            self.close()
            self.connect()
            self.sock.sendall(line.encode() + b"\n")

    def pairs(self, line):
        self._send(line)
        out = []
        try:
            while True:
                l = self._line()
                if l == "OK":
                    return out
                if l.startswith("ACK"):
                    raise MpdError(f"{line}: {l}")
                k, _, v = l.partition(": ")
                out.append((k, v))
        except ConnectionError:
            self.close()
            raise

    def dict(self, line):
        return dict(self.pairs(line))

    def records(self, line, start="file"):
        out = []
        for k, v in self.pairs(line):
            if k == start:
                out.append({})
            if out:
                out[-1][k] = v
        return out

    def status(self):
        return self.dict("status")

    def current(self):
        return self.dict("currentsong")

    def queue(self):
        return self.records("playlistinfo")

    def queue_files(self):
        return [r["file"] for r in self.queue()]

    def playlists(self):
        return [v for k, v in self.pairs("listplaylists") if k == "playlist"]

    def playlist(self, name):
        return [v for k, v in self.pairs(f'listplaylist "{quote(name)}"') if k == "file"]

    def cmd(self, line):
        return self.pairs(line)

    def wait(self, pred, timeout=10.0, what="MPD condition"):
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            last = self.status()
            if pred(last):
                return last
            time.sleep(0.05)
        raise TimeoutError(f"timed out waiting for {what}; last status {last}")

    def wait_updated(self, timeout=60.0):
        self.wait(lambda s: "updating_db" not in s, timeout, "database update")


def quote(s):
    return s.replace("\\", "\\\\").replace('"', '\\"')
