import os
import re
import shutil
import subprocess
import tempfile
import time

import pytest

from harness.clients import Sys
from harness.stack import BIN, RESTART_KEYS, proc_env
from harness.util import until

pytestmark = pytest.mark.ui

ROOT = [("playback", "Playback"), ("audio", "Audio"), ("display", "Display"), ("lock", "Lock screen"),
        ("buttons", "Buttons"), ("power", "Power"), ("battery", "Battery"), ("library", "Library"), ("wifi", "Wi-Fi"),
        ("bluetooth", "Bluetooth"), ("time", "Time"), ("system", "System"), ("about", "About")]
OFF_WORDS = ("after", "when", "0 = off")
SLEEP_LABELS = ["Off", "15 min", "30 min", "45 min", "1 hour", "1.5 hours", "2 hours"]


def load_schema():
    root = tempfile.mkdtemp(prefix="dt.", dir="/tmp")
    try:
        for d in ("run", "data", "share"):
            os.makedirs(os.path.join(root, d))
        env = proc_env({"DISC_RUN_DIR": f"{root}/run", "DISC_DATA_DIR": f"{root}/data", "DISC_SHARE_DIR": f"{root}/share",
                        "DISC_MUSIC_ROOT": root})
        p = subprocess.Popen([f"{BIN}/discsys/discsys", "--fake-hw"], env=env, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, start_new_session=True)
        try:
            s = Sys(f"{root}/run/discsys.sock")
            s.c.connect(wait=20)
            schema = s.schema()
            s.close()
        finally:
            p.terminate()
            p.wait(10)
        return schema
    finally:
        shutil.rmtree(root, ignore_errors=True)


SCHEMA = load_schema()
PAGES = list(dict.fromkeys(e["page"] for e in SCHEMA if e["page"]))
PROFILES = next(e["options"] for e in SCHEMA if e["key"] == "power.battery")


def entries(page, kind=None):
    return [e for e in SCHEMA if e["page"] == page and (kind is None or e["type"] == kind)]


def pages_with(kind, skip=()):
    return [p for p in PAGES if [e for e in entries(p, kind) if e["key"] not in skip]]


def value_text(e, val):
    if e["key"] == "time.zone":
        return val
    if e["type"] == "bool":
        return "On" if val == "1" else "Off"
    if e["type"] == "int":
        if val == "0" and any(w in e["label"] for w in OFF_WORDS):
            return "Never / off"
        return f"{val} {e['unit']}"
    if e["type"] == "enum":
        return dict(e["options"]).get(val, val)
    if "password" in e["key"]:
        return "••••" if val else "(empty)"
    return val or "(empty)"


def shows(sub, expected):
    return sub == expected or (len(expected.encode()) >= 159 and len(sub.encode()) >= 150 and expected.startswith(sub))


def row(ui, label):
    rows = ui.rows()
    for r in rows.items:
        if r.text == label:
            return r
    raise KeyError(f"no row {label!r} in {rows.texts()}")


def wait_row(ui, label, sub):
    return until(lambda: shows(row(ui, label).sub, sub), f"row {label!r} to show {sub!r}")


def open_row(ui, label):
    ui.row(row(ui, label).i)
    return ui.state()


def wait_set(stack, key, mark):
    return stack.watch.wait("set", lambda kv: kv["key"] == key, since=mark)["val"]


def sets_since(stack, mark, key):
    return [kv for _, _, kv in stack.watch.since(mark, "set") if kv["key"] == key]


def shown_number(ui):
    nums = [t for t in ui.texts("top") if re.fullmatch(r"-?\d+", t)]
    assert len(nums) == 1, nums
    return int(nums[0])


def step_buttons(ui):
    minus, plus = sorted((t for t in ui.targets() if t.kind == "button" and not t.text), key=lambda t: t.x)
    return minus, plus


def tsv_titles(path):
    with open(path) as f:
        return [l.split("\t")[0] for l in f.read().splitlines() if l and not l.startswith("#")]


def test_every_schema_page_is_reachable():
    root_ids = {pid for pid, _ in ROOT}
    profile_pages = {f"power.{v}" for v, _ in PROFILES}
    assert set(PAGES) <= root_ids | profile_pages
    assert profile_pages <= set(PAGES)


def test_root_lists_pages_and_each_opens(ui):
    ui.goto("settings")
    assert ui.rows().texts() == [title for _, title in ROOT]
    for i, (pid, title) in enumerate(ROOT):
        ui.row(i)
        st = ui.state()
        assert (st["nav"], st["page"]) == ("home>settings>settings_page", pid)
        assert title in ui.texts()
        ui.back()
        assert ui.state()["nav"] == "home>settings"


def test_power_page_opens_each_profile(ui):
    ui.page("power")
    for value, label in PROFILES:
        ui.tap_row(f"Edit profile: {label}")
        assert ui.state()["page"] == f"power.{value}"
        assert f"Profile: {value}" in ui.texts()
        ui.back()
        assert ui.state()["page"] == "power"


@pytest.mark.parametrize("page", PAGES)
def test_page_lists_schema_settings_in_order(ui, dsys, page):
    ui.page(page)
    assert ui.state()["page"] == page
    vals = {k: v["val"] for k, v in dsys.list().items()}
    rows = ui.rows()
    texts = rows.texts()
    labels = [e["label"] for e in entries(page)]
    at = [texts.index(l) for l in labels]
    assert at == sorted(at), texts
    for e in entries(page):
        sub = rows[texts.index(e["label"])].sub
        if e["key"] == "net.airplay_name" and not vals[e["key"]]:
            assert sub.startswith("Snowsky Disc"), sub
        else:
            assert shows(sub, value_text(e, vals[e["key"]])), (e["key"], sub)


@pytest.mark.parametrize("page", pages_with("bool"))
def test_bool_rows_toggle(stack, ui, dsys, page):
    ui.page(page)
    for e in entries(page, "bool"):
        key, label = e["key"], e["label"]
        before = dsys.get(key)
        flipped = "0" if before == "1" else "1"
        for want in (flipped, before):
            mark = stack.watch.mark()
            ui.row(row(ui, label).i)
            assert wait_set(stack, key, mark) == want, key
            assert dsys.get(key) == want
            wait_row(ui, label, value_text(e, want))


@pytest.mark.parametrize("page", pages_with("enum", RESTART_KEYS))
def test_enum_rows_pick(stack, ui, dsys, page):
    ui.page(page)
    for e in entries(page, "enum"):
        key, label = e["key"], e["label"]
        if key in RESTART_KEYS:
            continue
        values = [v for v, _ in e["options"]]
        labels = [l for _, l in e["options"]]
        cur = dsys.get(key)
        ci = values.index(cur)
        st = open_row(ui, label)
        assert (st["modalk"], st["modalt"]) == ("pick", label)
        rows = ui.rows()
        assert rows.texts() == labels
        assert [r.i for r in rows.items if r.active] == [ci]
        ni = (ci + 1) % len(values)
        mark = stack.watch.mark()
        ui.row(ni)
        assert wait_set(stack, key, mark) == values[ni], key
        assert ui.state()["modal"] == 0
        wait_row(ui, label, labels[ni])
        assert open_row(ui, label)["modalk"] == "pick"
        mark = stack.watch.mark()
        ui.back()
        assert ui.state()["modal"] == 0
        stack.ui_barrier()
        assert sets_since(stack, mark, key) == []
        assert dsys.get(key) == values[ni]
        dsys.set(key, cur)
        wait_row(ui, label, labels[ci])


@pytest.mark.parametrize("page", pages_with("int"))
def test_int_rows_edit(stack, ui, dsys, page):
    ui.page(page)
    for e in entries(page, "int"):
        key, label, step = e["key"], e["label"], e["step"]
        cur = int(dsys.get(key))
        st = open_row(ui, label)
        assert (st["modalk"], st["modalt"]) == ("number", label)
        assert shown_number(ui) == cur
        minus, plus = step_buttons(ui)
        up = cur + step <= e["max"]
        new = cur + step if up else cur - step
        fwd, rev = (plus, minus) if up else (minus, plus)
        ui.tap(fwd.x, fwd.y)
        assert shown_number(ui) == new, key
        mark = stack.watch.mark()
        ui.tapt("OK")
        assert wait_set(stack, key, mark) == str(new), key
        assert ui.state()["modal"] == 0
        wait_row(ui, label, value_text(e, str(new)))
        open_row(ui, label)
        assert shown_number(ui) == new
        ui.tap(rev.x, rev.y)
        assert shown_number(ui) == cur
        mark = stack.watch.mark()
        ui.tapt("Cancel")
        assert ui.state()["modal"] == 0
        stack.ui_barrier()
        assert sets_since(stack, mark, key) == []
        assert dsys.get(key) == str(new)
        dsys.set(key, str(cur))
        wait_row(ui, label, value_text(e, str(cur)))


@pytest.mark.parametrize("page", pages_with("str", {"time.zone"}))
def test_string_rows_type(stack, ui, dsys, page):
    ui.page(page)
    for e in entries(page, "str"):
        key, label = e["key"], e["label"]
        if key == "time.zone":
            continue
        cur = dsys.get(key)
        new = "Mine=TITLE / ALBUM" if key == "pl.sort_presets" else "Disc test 7"
        st = open_row(ui, label)
        assert (st["modalk"], st["modalt"]) == ("text", label)
        mark = stack.watch.mark()
        ui.type(new)
        assert wait_set(stack, key, mark) == new, key
        assert dsys.get(key) == new
        assert ui.state()["modal"] == 0
        wait_row(ui, label, value_text(e, new))
        assert open_row(ui, label)["modalk"] == "text"
        mark = stack.watch.mark()
        ui.back()
        stack.ui_barrier()
        assert sets_since(stack, mark, key) == []
        assert dsys.get(key) == new
        dsys.set(key, cur)


@pytest.mark.parametrize("key", [e["key"] for e in SCHEMA if e["type"] == "str" and "password" in e["key"] and e["page"]])
def test_password_rows_are_masked(stack, ui, dsys, key):
    e = next(e for e in SCHEMA if e["key"] == key)
    ui.page(e["page"])
    open_row(ui, e["label"])
    mark = stack.watch.mark()
    ui.type("hunter22")
    assert wait_set(stack, key, mark) == "hunter22"
    wait_row(ui, e["label"], "••••")
    open_row(ui, e["label"])
    texts = ui.texts("top")
    assert not [t for t in texts if "hunter22" in t]
    assert "••••••••" in texts


def test_airplay_name_falls_back_to_generated_name(stack, ui, dsys):
    ui.page("wifi")
    generated = row(ui, "AirPlay name").sub
    assert generated.startswith("Snowsky Disc")
    open_row(ui, "AirPlay name")
    assert generated in ui.texts("top")
    ui.type("Den")
    wait_row(ui, "AirPlay name", "Den")
    assert dsys.get("net.airplay_name") == "Den"
    dsys.reset("net.airplay_name")
    wait_row(ui, "AirPlay name", generated)


@pytest.mark.parametrize("key, start, presses", [("audio.vol_step", "10", "plus"), ("audio.vol_step", "1", "minus"),
                                                 ("audio.balance", "-20", "minus")])
def test_number_input_clamps_at_limits(stack, ui, dsys, key, start, presses):
    e = next(e for e in SCHEMA if e["key"] == key)
    dsys.set(key, start)
    ui.page(e["page"])
    wait_row(ui, e["label"], value_text(e, start))
    open_row(ui, e["label"])
    minus, plus = step_buttons(ui)
    btn = plus if presses == "plus" else minus
    ui.tap(btn.x, btn.y)
    ui.tap(btn.x, btn.y)
    assert shown_number(ui) == int(start)
    other = minus if btn is plus else plus
    ui.tap(other.x, other.y)
    moved = int(start) + (-e["step"] if btn is plus else e["step"])
    assert shown_number(ui) == moved
    mark = stack.watch.mark()
    ui.tapt("OK")
    assert wait_set(stack, key, mark) == str(moved)


def test_timezone_pick_lists_zones_and_applies(stack, ui, dsys):
    with open(os.path.join(stack.share, "zones.tsv")) as f:
        zones = dict(l.split("\t", 1) for l in f.read().splitlines() if "\t" in l)
    ui.page("time")
    wait_row(ui, "Timezone", "UTC")
    st = open_row(ui, "Timezone")
    assert (st["modalk"], st["modalt"]) == ("pick", "Timezone")
    rows = ui.rows()
    assert rows.texts() == list(zones)
    assert [r.text for r in rows.items if r.active] == ["UTC"]
    mark = stack.watch.mark()
    ui.row(rows.index("Europe/Berlin"))
    assert wait_set(stack, "time.zone", mark) == "Europe/Berlin"
    assert ui.state()["modal"] == 0
    wait_row(ui, "Timezone", "Europe/Berlin")
    tz = os.path.join(stack.data, "TZ")
    until(lambda: os.path.exists(tz) and open(tz).read() == zones["Europe/Berlin"] + "\n", "the TZ file")


def clock_sets(stack):
    with open(os.path.join(stack.logs, "discsys.log"), errors="replace") as f:
        return [int(m) for m in re.findall(r"clock set by hand to (-?\d+)", f.read())]


def test_set_date_and_time_sends_chosen_time(stack, ui):
    ui.page("time")
    now = time.localtime()
    st = open_row(ui, "Set date and time…")
    assert (st["modalk"], st["modalt"]) == ("datetime", "Date and time")
    assert str(now.tm_year) in ui.texts("top")
    year_plus = min((t for t in ui.targets() if t.kind == "button" and not t.text), key=lambda t: (t.y, t.x))
    ui.tap(year_plus.x, year_plus.y)
    assert str(now.tm_year + 1) in ui.texts("top")
    toasts = ui.state()["toastn"]
    ui.tapt("Set")
    ui.wait(lambda s: s["toastn"] > toasts and s["toast"] == "Clock set", what="Clock set toast")
    expected = time.mktime((now.tm_year + 1, now.tm_mon, now.tm_mday, now.tm_hour, now.tm_min, 0, 0, 0, -1))
    sent = until(lambda: clock_sets(stack), "discsys to log the clock")
    assert len(sent) == 1 and abs(sent[0] - expected) <= 120, (sent, expected)


def test_set_date_and_time_cancel_sends_nothing(stack, ui):
    ui.page("time")
    open_row(ui, "Set date and time…")
    toasts = ui.state()["toastn"]
    ui.tapt("Cancel")
    assert ui.state()["modal"] == 0
    stack.ui_barrier()
    assert ui.state()["toastn"] == toasts
    assert clock_sets(stack) == []


@pytest.mark.parametrize("page, label, nav", [("wifi", "Networks", "wifi"), ("bluetooth", "Devices", "bluetooth"),
                                              ("audio", "Equalizer", "eq")])
def test_action_rows_open_their_screens(ui, page, label, nav):
    ui.page(page)
    ui.tap_row(label)
    assert ui.state()["nav"] == f"home>settings_page>{nav}"
    ui.back()
    assert ui.state()["page"] == page


def test_sleep_timer_row_starts_and_stops_timer(stack, ui, dsys):
    ui.page("playback")
    st = open_row(ui, "Sleep timer")
    assert (st["modalk"], st["modalt"]) == ("pick", "Sleep timer")
    assert ui.rows().texts() == SLEEP_LABELS
    mark = stack.watch.mark()
    ui.row(SLEEP_LABELS.index("15 min"))
    stack.watch.wait("sleep", lambda kv: kv["left"] == "900", since=mark)
    until(lambda: "Sleep timer (running)" in ui.rows().texts(), "the running sleep timer row")
    open_row(ui, "Sleep timer (running)")
    mark = stack.watch.mark()
    ui.row(SLEEP_LABELS.index("Off"))
    stack.watch.wait("sleep", lambda kv: kv["left"] == "0", since=mark)
    until(lambda: "Sleep timer" in ui.rows().texts(), "the idle sleep timer row")
    assert dsys.state()["sleep"] == "0"


def test_about_page_rows(stack, ui):
    ui.page("about")
    rows = ui.rows()
    headers = [r.text for r in rows.items if r.header]
    assert headers == ["discfw", "Device", "Network", "Status", "Legal"]
    subs = {r.text: r.sub for r in rows.items if not r.header}
    for label in ("Version", "Model", "Processor", "Kernel", "Hostname", "IP address", "Wi-Fi MAC", "Bluetooth address",
                  "Uptime", "Memory", "SD card"):
        assert subs.get(label), label
    assert subs["Model"] == "FiiO Snowsky Disc"
    assert subs["License"] == "GNU GPL v3 or later"
    assert subs["Source code"].startswith("github.com/")
    assert subs["Open-source software"] == f"{len(tsv_titles(os.path.join(stack.share, 'packages.tsv')))} packages"
    assert rows.texts()[-1] == "Not affiliated with FiiO"


def test_about_source_code_qr_opens_and_closes(ui):
    ui.page("about")
    repo = row(ui, "Source code").sub
    assert open_row(ui, "Source code")["modalk"] == "custom"
    top = ui.dump("top")
    assert [l for l in top if l.strip().startswith("qrcode") and " invisible" not in l]
    assert repo in ui.texts("top")
    ui.back()
    st = ui.state()
    assert (st["modal"], st["page"]) == (0, "about")


def test_about_license_opens_info(ui):
    ui.page("about")
    st = open_row(ui, "License")
    assert (st["modalk"], st["modalt"]) == ("info", "License")
    assert [t for t in ui.texts("top") if "GNU General Public License" in t]
    ui.back()
    assert ui.state()["modal"] == 0


@pytest.mark.parametrize("label, tsv, title", [("Stock firmware parts", "blobs.tsv", "Stock firmware"),
                                               ("Open-source software", "packages.tsv", "Open source")])
def test_about_credits_list(stack, ui, label, tsv, title):
    expected = tsv_titles(os.path.join(stack.share, tsv))
    ui.page("about")
    ui.tap_row(label)
    st = ui.state()
    assert st["nav"] == "home>settings_page>credits"
    assert title in ui.texts()
    assert ui.rows().texts() == expected
    ui.back()
    assert ui.state()["page"] == "about"


def test_stock_part_row_opens_details(stack, ui):
    with open(os.path.join(stack.share, "blobs.tsv")) as f:
        first = [l for l in f.read().splitlines() if l and not l.startswith("#")][0].split("\t")
    ui.page("about")
    ui.tap_row("Stock firmware parts")
    st = open_row(ui, first[0])
    assert (st["modalk"], st["modalt"]) == ("info", first[0])
    assert [t for t in ui.texts("top") if t.startswith(first[2].split("\\n")[0])]
