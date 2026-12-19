import json
import math
import os
import random
import re
import time

from .proto import ProtocolError
from .ui import SIGNATURE, UIError

DENY = ["Power off", "Reboot", "Restart", "Back to player", "USB storage", "USB DAC", "Bluetooth receiver", "BT RX",
        "AirPlay receiver", "Reset all settings", "Reset library database", "Rescan all files", "Forget", "Delete",
        "Clear queue", "Remove", "Font size", "Accent color"]
PIN_KEYS = ("power.battery", "lock.enabled", "play.sleep_action", "play.through_folders", "ui.start_screen")
PIN_POWER = re.compile(r"power\.[a-z]+\.(dim_s|off_s|idle_off_min)$")
SYMBOLS = re.compile("[-]")
TYPED = "crawl"
MPD_KEYS = ("state", "song", "playlist", "random", "repeat", "single", "consume", "volume")


def norm(text):
    return " ".join(SYMBOLS.sub(" ", text or "").split())


def denied(text):
    t = norm(text)
    if not t:
        return False
    stem = t[:-3] if t.endswith("...") else t[:-1] if t.endswith("…") else None
    for d in DENY:
        if t == d or t.startswith(d) or (stem and d.startswith(stem)):
            return True
    return False


class Fatal(Exception):
    pass


class Guard:
    def __init__(self, stack):
        self.stack = stack
        self.pins = {k: stack.sys.get(k) for k in PIN_KEYS}
        self.pins.update({k: v["val"] for k, v in stack.sys.list("power.").items() if PIN_POWER.match(k)})
        self.mark = stack.watch.mark()
        self.repins = 0

    def events(self):
        evs = self.stack.watch.since(self.mark)
        self.mark += len(evs)
        return evs

    def settle(self):
        st = self.stack
        errors = st.health()
        if errors:
            raise Fatal("; ".join(errors))
        t0 = time.monotonic()
        try:
            ui_state = st.ui.state()
        except (ProtocolError, OSError, TimeoutError) as e:
            raise Fatal(f"state failed: {e}")
        if time.monotonic() - t0 > 2:
            raise Fatal(f"state took {time.monotonic() - t0:.1f} s")
        sets = []
        for _, name, kv in self.events():
            if name == "set":
                sets.append(kv.get("key"))
                key = kv.get("key")
                if key in self.pins and kv.get("val") != self.pins[key]:
                    st.sys.set(key, self.pins[key])
                    self.repins += 1
        if ui_state.get("screen") == 0 or ui_state.get("locked") == 1:
            st.sys.cmd("screen", "unlock" if ui_state.get("locked") == 1 else "on")
            st.ui.wait(lambda s: s["screen"] == 1 and s["locked"] == 0, what="screen on")
        status = st.mpd.status()
        if status.get("state") == "play":
            st.mpd.cmd("pause 1")
        return sets, {k: status.get(k) for k in MPD_KEYS}


def signature(state):
    return "|".join(str(state.get(k, "")) for k in SIGNATURE)


class Crawler:
    def __init__(self, stack, root, budget, max_depth, hold_ms=500):
        self.st = stack
        self.ui = stack.ui
        self.root = root
        self.budget = budget
        self.max_depth = max_depth
        self.hold_ms = hold_ms
        self.guard = Guard(stack)
        self.states = {}
        self.edges = []
        self.warnings = []
        self.actions = 0
        self.unreachable = set()
        self.kinds = set()

    def go_root(self):
        self.ui.home()
        kind, arg = self.root
        if kind == "goto":
            self.ui.goto(arg)
        elif kind == "page":
            self.ui.page(arg)
        self.guard.settle()

    def act(self, action):
        kind = action[0]
        ui = self.ui
        try:
            if kind == "row":
                ui.row(self.row_index(action), action[2], self.hold_ms)
            elif kind == "tap":
                ui.tap(action[1], action[2])
            elif kind == "hold":
                ui.hold(action[1], action[2], self.hold_ms)
            elif kind == "type":
                ui.type(TYPED)
            elif kind == "back":
                ui.back()
            elif kind == "shade":
                ui.swipe(180, 6, 180, 200)
            return True
        except UIError as e:
            if "timeout" in str(e):
                raise Fatal(f"{action}: {e}")
            self.warnings.append(f"{self.cur_sig()}: {action}: {e}")
            return False

    def row_index(self, action):
        rows = self.ui.rows()
        matches = [r.i for r in rows.items if r.text == action[3]] if rows else []
        return min(matches, key=lambda i: abs(i - action[1])) if matches else action[1]

    def cur_state(self):
        return self.ui.state()

    def cur_sig(self):
        return signature(self.cur_state())

    def candidates(self, state):
        out = []
        rows = self.ui.rows()
        if rows is not None:
            items = [r for r in rows.items if not r.header and not denied(r.text)]
            if len(items) > 15:
                pick = items[:3] + items[-1:] + [r for r in items if r.active][:1]
                by_flag = {}
                for r in items:
                    for f in r.flags:
                        by_flag.setdefault(f, r)
                pick += by_flag.values()
                seen = set()
                items = [r for r in pick if not (r.i in seen or seen.add(r.i))]
            for r in items:
                out.append((("row", r.i, "tap", r.text), r.text))
                if rows.hold:
                    out.append((("row", r.i, "hold", r.text), r.text))
        for t in self.ui.targets():
            if t.kind in ("keyboard", "buttonmatrix") or denied(t.text):
                continue
            if rows is not None and self.ui.at(t.x, t.y).get("row", "-1") != "-1":
                continue
            out.append((("tap", t.x, t.y), t.text or t.kind))
            if t.kind == "obj" and not state.get("modalk"):
                out.append((("hold", t.x, t.y), t.text or t.kind))
        if state.get("modalk") == "text":
            out.append((("type",), TYPED))
        if state.get("nav") == "home" and not state.get("modalk") and not state.get("shade"):
            out.append((("shade",), "shade"))
        return out

    def reach(self, sig, path):
        if self.cur_sig() == sig:
            return True
        for _ in range(3):
            st = self.cur_state()
            if not st.get("modalk") and not st.get("shade") and st.get("nav") == "home":
                break
            self.act(("back",))
            self.guard.settle()
            if self.cur_sig() == sig:
                return True
        self.go_root()
        for a in path:
            if not self.act(a):
                return False
            self.guard.settle()
        return self.cur_sig() == sig

    def record(self, sig, state, depth, path):
        if sig not in self.states:
            shot = self.ui.shot(f"{self.root[1] or 'home'}-{len(self.states):03d}")
            self.states[sig] = {"state": {k: state.get(k) for k in SIGNATURE}, "depth": depth,
                                "path": [list(a) for a in path], "shot": os.path.basename(shot) if shot else None}
            return True
        return False

    def run(self):
        self.go_root()
        st = self.cur_state()
        sig = signature(st)
        self.record(sig, st, 0, [])
        queue = [(sig, [])]
        deadline = time.monotonic() + max(60, self.budget * 2)
        while queue and self.actions < self.budget and time.monotonic() < deadline:
            sig, path = queue.pop(0)
            if not self.reach(sig, path):
                self.unreachable.add(sig)
                continue
            for action, label in self.candidates(self.cur_state()):
                if self.actions >= self.budget:
                    break
                if not self.reach(sig, path):
                    self.unreachable.add(sig)
                    break
                before = self.cur_state()
                before_mpd = {k: v for k, v in self.st.mpd.status().items() if k in MPD_KEYS}
                self.actions += 1
                ok = self.act(action)
                sets, status = self.guard.settle()
                after = self.cur_state()
                nsig = signature(after)
                same_mpd = status == {k: before_mpd.get(k) for k in MPD_KEYS}
                dead = ok and nsig == sig and after.get("toastn") == before.get("toastn") and not sets and same_mpd
                self.edges.append({"from": sig, "to": nsig, "action": list(action), "label": label, "ok": ok,
                                   "dead": dead, "sets": sets})
                kind = signature({**after, "modalt": "<row>"}) if after.get("modalt") == label else nsig
                fresh = self.record(nsig, after, len(path) + 1, path + [action])
                if ok and fresh and kind not in self.kinds and len(path) + 1 < self.max_depth:
                    self.kinds.add(kind)
                    queue.append((nsig, path + [action]))
        return self.report()

    def report(self):
        return {"root": list(self.root), "states": len(self.states), "edges": len(self.edges),
                "actions": self.actions, "dead": sum(1 for e in self.edges if e["dead"]),
                "unreachable": sorted(self.unreachable), "warnings": self.warnings, "repins": self.guard.repins,
                "state_list": self.states, "edge_list": self.edges}


class Monkey:
    def __init__(self, stack, seed, seconds):
        self.st = stack
        self.ui = stack.ui
        self.rng = random.Random(seed)
        self.seed = seed
        self.seconds = seconds
        self.guard = Guard(stack)
        self.log = []
        self.skipped = 0
        self.sigs = set()

    def point(self):
        while True:
            x, y = self.rng.randint(8, 352), self.rng.randint(8, 352)
            if (x - 180) ** 2 + (y - 180) ** 2 <= 172 ** 2:
                return x, y

    def allowed(self, x, y):
        at = self.ui.at(x, y)
        if denied(at.get("text", "")):
            self.skipped += 1
            return False
        return True

    def step(self):
        r = self.rng.random()
        ui = self.ui
        if r < 0.55:
            x, y = self.point()
            if self.allowed(x, y):
                ui.tap(x, y)
                return ("tap", x, y)
        elif r < 0.65:
            x, y = self.point()
            if self.allowed(x, y):
                ms = self.rng.choice([450, 700, 1200])
                ui.hold(x, y, ms)
                return ("hold", x, y, ms)
        elif r < 0.85:
            x0, y0 = self.point()
            a = self.rng.uniform(0, 2 * math.pi)
            d = self.rng.randint(40, 160)
            x1 = max(4, min(356, int(x0 + d * math.cos(a))))
            y1 = max(4, min(356, int(y0 + d * math.sin(a))))
            if self.rng.random() < 0.2:
                x0, y0, x1, y1 = 4, 180, 150, 182
            elif self.rng.random() < 0.1:
                x0, y0, x1, y1 = 180, 6, 180, 200
            if self.allowed(x0, y0):
                ms = self.rng.choice([120, 250, 500])
                ui.swipe(x0, y0, x1, y1, ms)
                return ("swipe", x0, y0, x1, y1, ms)
        elif r < 0.9:
            a0 = self.rng.randint(-180, 180)
            a1 = a0 + self.rng.choice([-1, 1]) * self.rng.randint(30, 270)
            if self.allowed(180, 150):
                ui.rotate(180, 180, 100, a0, a1)
                return ("rotate", a0, a1)
        elif r < 0.98:
            ui.back()
            return ("back",)
        else:
            ui.home()
            return ("home",)
        return None

    def run(self):
        deadline = time.monotonic() + self.seconds
        while time.monotonic() < deadline:
            try:
                action = self.step()
            except UIError as e:
                if "timeout" in str(e):
                    raise Fatal(f"seed {self.seed} after {len(self.log)} actions: {e}")
                action = ("error", str(e))
            self.guard.settle()
            if action:
                self.log.append(action)
                self.sigs.add(signature(self.ui.state()))
            if len(self.log) % 50 == 0:
                st = self.ui.state()
                if st.get("modalk") == "text":
                    self.ui.cmd("type", TYPED)
        return {"seed": self.seed, "actions": len(self.log), "states": len(self.sigs), "skipped": self.skipped,
                "repins": self.guard.repins, "log": [list(a) for a in self.log]}


def save(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        json.dump(data, f, indent=1, ensure_ascii=False)
