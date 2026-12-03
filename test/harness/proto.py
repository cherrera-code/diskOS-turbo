import socket
import time
from urllib.parse import unquote


class ProtocolError(Exception):
    pass


def enc(s):
    out = []
    for b in str(s).encode():
        out.append(f"%{b:02X}" if b <= 0x20 or b == 0x25 or b >= 0x7F else chr(b))
    return "".join(out)


def dec(s):
    return unquote(s, errors="replace")


def parse_kv(line):
    out = {}
    for word in line.split(" ")[1:]:
        k, sep, v = word.partition("=")
        if sep:
            out[k] = dec(v)
    return out


class Reply:
    def __init__(self, lines, last):
        self.lines = lines
        self.last = last
        self.ok = last == "ok" or last.startswith("ok ")
        self.kv = parse_kv(last)

    @property
    def error(self):
        return None if self.ok else self.last[4:] if self.last.startswith("err ") else self.last

    def __repr__(self):
        return f"Reply({self.last!r}, {len(self.lines)} lines)"


class LineClient:
    def __init__(self, path, timeout=10.0):
        self.path = path
        self.timeout = timeout
        self.sock = None
        self.buf = b""

    def connect(self, wait=10.0):
        deadline = time.monotonic() + wait
        while True:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(self.path)
                s.settimeout(self.timeout)
                self.sock = s
                self.buf = b""
                return
            except OSError:
                s.close()
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.05)

    def close(self):
        if self.sock:
            self.sock.close()
            self.sock = None

    def readline(self, timeout=None):
        deadline = time.monotonic() + (timeout or self.timeout)
        while b"\n" not in self.buf:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f"no reply from {self.path}")
            self.sock.settimeout(remaining)
            data = self.sock.recv(65536)
            if not data:
                raise ConnectionError(f"{self.path} closed the connection")
            self.buf += data
        line, _, self.buf = self.buf.partition(b"\n")
        return line.decode(errors="replace")

    def request(self, *words, timeout=None):
        return self.request_line(" ".join(enc(w) for w in words), timeout)

    def request_line(self, line, timeout=None):
        if not self.sock:
            self.connect()
        line += "\n"
        try:
            self.sock.sendall(line.encode())
        except OSError:
            self.close()
            self.connect()
            self.sock.sendall(line.encode())
        lines = []
        while True:
            l = self.readline(timeout)
            if l.startswith("!"):
                continue
            if l.startswith("= ") or l == "=":
                lines.append(l[2:])
                continue
            return Reply(lines, l)
