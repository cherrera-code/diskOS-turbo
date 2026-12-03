import fcntl
import hashlib
import os
import re
import shutil
import signal
import subprocess
import tempfile
import threading
import time

from .clients import Mpd, Sys, SysWatch
from .ui import UI

TOP = os.path.realpath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(TOP, "output", os.environ.get("HOST_OUT_NAME", "host-discfw"), "src")
OUT = os.environ.get("HOST_TEST_OUT", os.path.join(TOP, "output", "host-test"))
LOG_ERRORS = re.compile(r"ERROR: (AddressSanitizer|LeakSanitizer)|runtime error:|SUMMARY: UndefinedBehaviorSanitizer|"
                        r"\[(Error|Warn)\]|-(CRITICAL|WARNING) \*\*")

DEFAULT_SETTINGS = {
    "power.battery": "performance",
    "power.performance.dim_s": "0",
    "power.performance.off_s": "0",
    "power.performance.idle_off_min": "0",
    "lock.enabled": "0",
    "ui.start_screen": "home",
    "ui.cover_mode": "static",
    "lock.unsynced": "hide",
    "lib.scan": "manual",
    "ui.marquee": "all",
}

RESTART_KEYS = ("ui.font", "ui.accent")

MPD_CONF = """music_directory "{music}"
playlist_directory "{data}/mpd/playlists"
state_file "{data}/mpd/state"
database {{
	plugin "simple"
	path "{data}/mpd/database"
	compress "no"
}}
auto_update "no"
metadata_to_use "artist,artistsort,albumartist,albumartistsort,album,albumsort,title,titlesort,track,disc,genre,date,originaldate,composer,composersort,performer,conductor,ensemble,work,movement,movementnumber,showmovement,grouping,label,mood,name,comment"
log_file "{logs}/mpd.log"
log_level "notice"
bind_to_address "{run}/mpd.sock"
max_connections "16"
max_playlist_length "65536"
audio_buffer_size "2 MB"
playlist_plugin {{
	name "cue"
	charset "auto"
}}
playlist_plugin {{
	name "embcue"
	as_directory "yes"
}}
playlist_plugin {{
	name "flac"
	as_directory "yes"
}}
audio_output {{
	type "null"
	name "DAC"
	mixer_type "null"
}}
audio_output {{
	type "null"
	name "BT"
	mixer_type "software"
	enabled "no"
}}
audio_output {{
	type "null"
	name "USB"
	mixer_type "software"
	enabled "no"
}}
"""

PACKAGES_TSV = "buildroot 2026.02.3\tGPL-2.0+\nlvgl 9.6.0\tMIT\nmpd 0.24.8\tGPL-2.0+\n"


class StackError(Exception):
    pass


def proc_env(extra=None):
    env = dict(os.environ)
    env["ASAN_OPTIONS"] = "detect_leaks=0:abort_on_error=0"
    env["UBSAN_OPTIONS"] = "print_stacktrace=1"
    env.update(extra or {})
    return env


def mpd_version():
    out = subprocess.run(["mpd", "--version"], capture_output=True, text=True).stdout
    return out.split("\n")[0].split(" ")[-1].strip("()") or "unknown"


def mpd_identity():
    h = hashlib.sha256(MPD_CONF.encode())
    with open(shutil.which("mpd"), "rb") as f:
        h.update(f.read())
    return f"{mpd_version()}-{h.hexdigest()[:12]}"


def build_database(music, cache_dir):
    db = os.path.join(cache_dir, f"database-{mpd_identity()}")
    with open(os.path.join(cache_dir, ".dblock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not os.path.exists(db):
            _build_database(music, db)
    return db


def _build_database(music, db):
    work = tempfile.mkdtemp(prefix="dt.", dir="/tmp")
    try:
        for d in ("run", "data/mpd/playlists", "logs"):
            os.makedirs(os.path.join(work, d))
        conf = os.path.join(work, "mpd.conf")
        with open(conf, "w") as f:
            f.write(MPD_CONF.format(music=music, data=f"{work}/data", run=f"{work}/run", logs=f"{work}/logs"))
        p = subprocess.Popen(["mpd", "--no-daemon", conf], env=proc_env(), stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        try:
            m = Mpd(f"{work}/run/mpd.sock")
            m.connect(wait=20)
            m.cmd("update")
            time.sleep(0.2)
            m.wait_updated()
            m.close()
        finally:
            p.terminate()
            p.wait(10)
        tmp = db + ".tmp"
        shutil.copy(f"{work}/data/mpd/database", tmp)
        os.rename(tmp, db)
    finally:
        shutil.rmtree(work, ignore_errors=True)


class Proc:
    def __init__(self, name, argv, env, log):
        self.name = name
        self.argv = argv
        self.env = env
        self.log = log
        self.p = None
        self.starts = 0
        self.exits = []

    def start(self):
        out = open(self.log, "ab")
        self.p = subprocess.Popen(self.argv, env=self.env, stdout=out, stderr=subprocess.STDOUT, start_new_session=True)
        out.close()
        self.starts += 1

    def alive(self):
        return self.p is not None and self.p.poll() is None

    def stop(self, sig=signal.SIGTERM, timeout=10):
        if not self.alive():
            return None
        self.p.send_signal(sig)
        try:
            self.p.wait(timeout)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait(5)
            return f"{self.name} hung on SIGTERM and was killed"
        if self.p.returncode != 0:
            return f"{self.name} exited with code {self.p.returncode} on SIGTERM"
        return None


class Stack:
    def __init__(self, music, db, artifacts, settings=None, mode=None, wifi=False, discsys=True, discui=True,
                 env=None, files=None, copy_music=False):
        self.music = music
        self.db = db
        self.artifacts = artifacts
        self.settings = {**DEFAULT_SETTINGS, **(settings or {})}
        self.mode = mode
        self.wifi = wifi
        self.want_discsys = discsys
        self.want_discui = discui
        self.extra_env = env or {}
        self.files = files or {}
        self.root = tempfile.mkdtemp(prefix="dt.", dir="/tmp")
        if copy_music:
            shutil.copytree(music, os.path.join(self.root, "music"))
            self.music = os.path.join(self.root, "music")
        self.run = os.path.join(self.root, "run")
        self.data = os.path.join(self.root, "data")
        self.share = os.path.join(self.root, "share")
        self.logs = os.path.join(self.root, "logs")
        self.procs = {}
        self.ui = self.sys = self.mpd = self.watch = None
        self.problems = []
        self.expect_exit = {}
        self.sup_stop = threading.Event()
        self.sup = None
        self.ui_ready = False

    def env(self):
        return proc_env({"DISC_RUN_DIR": self.run, "DISC_DATA_DIR": self.data, "DISC_SHARE_DIR": self.share,
                         "DISC_MUSIC_ROOT": self.music, "DISCUI_ROTATE": "0", **self.extra_env})

    def path(self, *parts):
        return os.path.join(self.root, *parts)

    def _prepare(self):
        for d in (self.run, f"{self.data}/mpd/playlists", self.share, self.logs, self.artifacts):
            os.makedirs(d, exist_ok=True)
        with open(f"{self.data}/settings", "w") as f:
            f.writelines(f"{k}={v}\n" for k, v in self.settings.items())
        shutil.copy(self.db, f"{self.data}/mpd/database")
        shutil.copy(os.path.join(TOP, "src", "discsys", "zones.tsv"), self.share)
        shutil.copy(os.path.join(TOP, "board", "disc", "rootfs-overlay", "usr", "share", "discfw", "blobs.tsv"), self.share)
        with open(f"{self.share}/packages.tsv", "w") as f:
            f.write(PACKAGES_TSV)
        if self.wifi:
            os.makedirs(f"{self.data}/wifi", exist_ok=True)
            with open(f"{self.data}/wifi/wpa_supplicant.conf", "w") as f:
                f.write('network={\n\tssid="TestNet"\n\tpsk="password1"\n}\n')
        if self.mode:
            with open(f"{self.run}/discfw.mode", "w") as f:
                f.write(self.mode + "\n")
        for rel, content in self.files.items():
            p = os.path.join(self.root, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w") as f:
                f.write(content)
        with open(f"{self.root}/mpd.conf", "w") as f:
            f.write(MPD_CONF.format(music=self.music, data=self.data, run=self.run, logs=self.logs))

    def start(self):
        self._prepare()
        env = self.env()
        self.procs["mpd"] = Proc("mpd", ["mpd", "--no-daemon", f"{self.root}/mpd.conf"], env, f"{self.logs}/mpd.out")
        self.procs["mpd"].start()
        with open(f"{self.run}/mpd.pid", "w") as f:
            f.write(f"{self.procs['mpd'].p.pid}\n")
        self.mpd = Mpd(f"{self.run}/mpd.sock")
        self.mpd.connect(wait=20)
        if self.want_discsys:
            self.start_discsys()
        if self.want_discui:
            self.start_discui()
        self.sup = threading.Thread(target=self._supervise, daemon=True)
        self.sup.start()
        return self

    def start_discsys(self):
        self.expect_exit.pop("discsys", None)
        sock = f"{self.run}/discsys.sock"
        if os.path.exists(sock):
            os.unlink(sock)
        p = self.procs.get("discsys") or Proc("discsys", [f"{BIN}/discsys/discsys", "--fake-hw"], self.env(),
                                              f"{self.logs}/discsys.log")
        self.procs["discsys"] = p
        p.start()
        conns = self.watch.conns if self.watch else 0
        self.sys = Sys(sock)
        self.sys.c.connect(wait=20)
        if self.watch is None:
            self.watch = SysWatch(sock)
        self.watch.wait_connected(conns)
        if not self.mode:
            deadline = time.monotonic() + 20
            while self.sys.state().get("mpd") != "1":
                if time.monotonic() > deadline:
                    raise StackError("discsys did not connect to MPD")
                time.sleep(0.05)

    def stop_discsys(self):
        self.expect_exit["discsys"] = True
        err = self.procs["discsys"].stop()
        if err:
            self.problems.append(err)

    def restart_discsys(self):
        self.stop_discsys()
        self.start_discsys()

    def start_discui(self, clear_starts=True):
        if self.expect_exit.get("discui") is True:
            self.expect_exit.pop("discui")
        self.ui_ready = False
        sock = f"{self.run}/discui.sock"
        if clear_starts and os.path.exists(f"{self.run}/discui.starts"):
            os.unlink(f"{self.run}/discui.starts")
        if os.path.exists(sock):
            os.unlink(sock)
        p = self.procs.get("discui") or Proc("discui", [f"{BIN}/discui/discui", "--host"], self.env(),
                                             f"{self.logs}/discui.log")
        self.procs["discui"] = p
        p.start()
        if self.ui:
            self.ui.close()
        old = self.ui
        self.ui = UI(sock, shots_dir=os.path.join(self.artifacts, "shots"))
        if old:
            self.ui.shot_seq, self.ui.seen = old.shot_seq, old.seen
        self.ui.c.connect(wait=20)
        self._wait_first_frame()
        if not self.mode:
            self.ui.wait(lambda s: s["mpd"] == 1, timeout=20, what="discui connected to MPD")
        self.ui.idle()
        self.ui_ready = True

    def _wait_first_frame(self, timeout=20):
        deadline = time.monotonic() + timeout
        starts = self.procs["discui"].starts
        while time.monotonic() < deadline:
            try:
                with open(f"{self.run}/boot.log") as f:
                    if f.read().count("discui first-frame") >= starts:
                        return
            except FileNotFoundError:
                pass
            if not self.procs["discui"].alive():
                raise StackError("discui exited during start")
            time.sleep(0.05)
        raise StackError("discui drew no first frame")

    def stop_discui(self):
        self.expect_exit["discui"] = True
        err = self.procs["discui"].stop()
        if err:
            self.problems.append(err)

    def restart_discui(self, clear_starts=True):
        self.stop_discui()
        self.start_discui(clear_starts)

    def expect_ui_restart(self):
        self.expect_exit["discui"] = time.monotonic()

    def _restart_expected(self, name, code):
        mark = self.expect_exit.get(name)
        if mark is True:
            return True
        if name != "discui" or code != 0:
            return False
        if isinstance(mark, float) and time.monotonic() - mark < 10:
            return True
        if self.watch:
            now = time.monotonic()
            for t, ev, kv in self.watch.since(0, "set"):
                if kv.get("key") in RESTART_KEYS and now - t < 5:
                    return True
        return False

    def _supervise(self):
        while not self.sup_stop.wait(0.1):
            for name, p in list(self.procs.items()):
                if p.p is None or p.alive() or getattr(p, "reported", None) == p.p.pid:
                    continue
                p.reported = p.p.pid
                code = p.p.returncode
                p.exits.append((time.monotonic(), code))
                if self._restart_expected(name, code):
                    if name == "discui" and self.expect_exit.get("discui") is not True:
                        self.expect_exit.pop("discui", None)
                        try:
                            self.start_discui(clear_starts=False)
                        except Exception as e:
                            self.problems.append(f"discui respawn failed: {e}")
                    continue
                self.problems.append(f"{name} exited unexpectedly with code {code}")

    def wait_respawn(self, starts, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            p = self.procs["discui"]
            if p.starts > starts and self.ui_ready:
                return self.ui
            time.sleep(0.05)
        raise StackError("discui did not come back")

    def ui_barrier(self):
        mark = self.watch.mark()
        self.ui.wake()
        self.watch.wait("screen", since=mark)

    def sanitizer_errors(self):
        out = []
        for name in os.listdir(self.logs):
            with open(os.path.join(self.logs, name), errors="replace") as f:
                for line in f:
                    if LOG_ERRORS.search(line):
                        out.append(f"{name}: {line.strip()}")
        return out

    def health(self):
        errs = list(self.problems) + self.sanitizer_errors()
        for name in ("mpd", "discsys", "discui"):
            p = self.procs.get(name)
            if p and p.p and not p.alive() and not self.expect_exit.get(name) and not any(name in e for e in errs):
                errs.append(f"{name} is not running (exit {p.p.returncode})")
        return errs

    def diagnose(self, label="failure"):
        if not self.ui or not self.procs.get("discui") or not self.procs["discui"].alive():
            return
        try:
            self.ui.shot(label)
            with open(os.path.join(self.artifacts, "state.txt"), "w") as f:
                f.write(repr(self.ui.state()) + "\n")
            with open(os.path.join(self.artifacts, "dump.txt"), "w") as f:
                f.write("\n".join(self.ui.dump()) + "\n")
        except Exception as e:
            with open(os.path.join(self.artifacts, "diagnose-error.txt"), "w") as f:
                f.write(f"{e}\n")

    def stop(self):
        self.sup_stop.set()
        if self.sup:
            self.sup.join(5)
        errs = []
        for name in ("discui", "discsys"):
            if name in self.procs:
                self.expect_exit[name] = True
                errs.append(self.procs[name].stop())
        for c in (self.ui, self.sys, self.mpd):
            if c:
                c.close()
        if self.watch:
            self.watch.close()
        if "mpd" in self.procs:
            self.expect_exit["mpd"] = True
            errs.append(self.procs["mpd"].stop())
        errs = [e for e in errs if e] + self.sanitizer_errors()
        os.makedirs(self.artifacts, exist_ok=True)
        for name in os.listdir(self.logs):
            shutil.copy(os.path.join(self.logs, name), self.artifacts)
        shutil.rmtree(self.root, ignore_errors=True)
        return errs
