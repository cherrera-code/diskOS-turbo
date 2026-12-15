import os
import re

import pytest

from harness.proto import parse_kv
from harness.util import until


pytestmark = pytest.mark.ui

SD_ID = "sd:Fake Phones ParametricEQ.txt"
SD_LINES = ["Preamp: -6.2 dB", "Filter 1: ON LSC Fc 105 Hz Gain 5.5 dB Q 0.7",
            "Filter 2: ON PK Fc 2000 Hz Gain -3.1 dB Q 1.4", "Filter 3: ON HSC Fc 10000 Hz Gain 2 dB Q 0.7"]
MINE = "# discfw: preamp auto\nPreamp: 0 dB\nFilter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1\n"
J35, J44 = "Headphones 3.5 mm", "Headphones 4.4 mm"
OUTPUTS = [J35, J44, "S/PDIF", "USB DAC", "Bluetooth default", "Fake headset", "Remember per headset",
           "EQ bypass (A/B)", "Bit-perfect direct", "Crossfeed (bs2b)", "Bass tilt", "Treble tilt", "Presets"]
OUT_KEYS = {J35: ("jack35", "dac"), J44: ("jack44", "dac"), "S/PDIF": ("spdif", "spdif"), "USB DAC": ("usb", "usb"),
            "Bluetooth default": ("bt", "bt")}
MAC = "00:11:22:33:44:55"

with_mine = pytest.mark.stack(files={"data/eq/Mine.txt": MINE})


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except FileNotFoundError:
        return None


def wait_text(path, *lines, absent=(), timeout=10.0):
    def ok():
        t = read(path)
        return t is not None and all(l in t for l in lines) and not any(a in t for a in absent) and t
    return until(ok, f"{os.path.basename(path)} with {lines}", timeout)


def preset(stack, name):
    return os.path.join(stack.data, "eq", name + ".txt")


def row(ui, text):
    rows = ui.rows()
    return next((r for r in rows.items if r.text == text), None) if rows else None


def wait_row(ui, text, pred=lambda r: True, what=None):
    return until(lambda: (r := row(ui, text)) and pred(r) and r, what=what or f"row {text!r}")


def open_presets(ui):
    ui.goto("eq")
    ui.tapt("Presets")
    assert ui.state()["nav"] == "home>eq>eq_presets"


def open_editor(ui, name="Mine"):
    open_presets(ui)
    ui.tapt(name)
    assert ui.state()["nav"].endswith(">eq_edit")


def open_param(ui, count=1):
    open_editor(ui)
    ui.tapt(f"Parametric ({count})")
    assert ui.state()["nav"].endswith(">eq_edit>eq_param")


def spin(ui, caption):
    f = ui.find(caption)
    assert f, f"no {caption!r} column on screen"
    targets = ui.targets()
    col = next(t for t in targets if t.kind == "obj" and t.h > 100 and abs(t.x - f["x"]) <= t.w // 2
               and abs(t.y - f["y"]) <= t.h // 2)
    buttons = sorted((t for t in targets if t.kind == "button" and abs(t.x - col.x) <= col.w // 2
                      and abs(t.y - col.y) <= col.h // 2), key=lambda t: t.y)
    return col, buttons[0], buttons[-1]


def value_label(ui, caption):
    col, _, _ = spin(ui, caption)
    return next(t for t in ui.targets() if t.kind == "label" and abs(t.x - col.x) <= col.w // 2
                and abs(t.y - col.y) <= col.h // 2)


def column_at(ui, x):
    return next(t for t in ui.targets() if t.kind == "obj" and t.h > 100 and abs(t.x - x) <= t.w // 2)


def step(ui, caption, direction):
    col, plus, minus = spin(ui, caption)
    b = plus if direction > 0 else minus
    ui.tap(b.x, b.y)
    return column_at(ui, col.x).text


def test_outputs_list(ui):
    ui.wait(lambda s: s["out"] == 1, what="Bluetooth output")
    ui.goto("eq")
    rows = ui.rows()
    assert rows.texts() == OUTPUTS
    assert [r.sub for r in rows.items[:6]] == ["Off", "Off", "Off", "Off", "Off", "Bluetooth default"]
    assert [r.text for r in rows.items if r.active] == ["Bluetooth default"]
    assert rows[6].sub == "On"


@with_mine
def test_output_pick_offers_off_and_presets(ui):
    ui.goto("eq")
    ui.tapt(J35)
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("pick", J35)
    rows = ui.rows()
    assert rows.texts() == ["Off", "Mine", "Fake Phones (SD)"]
    assert [r.text for r in rows.items if r.active] == ["Off"]


@pytest.mark.parametrize("label", OUT_KEYS)
def test_pick_preset_sets_output(stack, ui, dsys, label):
    key, out = OUT_KEYS[label]
    if key == "jack44":
        dsys.cmd("jack", "plug", "44")
    ui.goto("eq")
    ui.tapt(label)
    mark = stack.watch.mark()
    ui.tapt("Fake Phones (SD)")
    stack.watch.wait("set", lambda kv: kv["key"] == f"eq.{key}", since=mark)
    assert dsys.get(f"eq.{key}") == SD_ID
    wait_text(os.path.join(stack.run, f"eq.{out}"), *SD_LINES)
    assert wait_row(ui, label, lambda r: r.sub == "Fake Phones").sub == "Fake Phones"
    assert ui.state()["modal"] == 0


@pytest.mark.stack(settings={"eq.jack35": SD_ID})
def test_pick_off_clears_output(stack, ui, dsys):
    path = os.path.join(stack.run, "eq.dac")
    wait_text(path, *SD_LINES)
    ui.goto("eq")
    assert row(ui, J35).sub == "Fake Phones"
    ui.tapt(J35)
    assert [r.text for r in ui.rows().items if r.active] == ["Fake Phones (SD)"]
    mark = stack.watch.mark()
    ui.tapt("Off")
    stack.watch.wait("set", lambda kv: kv["key"] == "eq.jack35", since=mark)
    assert dsys.get("eq.jack35") == ""
    until(lambda: read(path) == "", what="empty eq.dac")
    wait_row(ui, J35, lambda r: r.sub == "Off")


@pytest.mark.stack(settings={"eq.jack44": "my:Gone"})
def test_missing_preset_is_marked(ui):
    ui.goto("eq")
    assert row(ui, J44).sub == "Gone (missing)"


@pytest.mark.stack(files={"data/eq/Mine.txt": MINE}, settings={"eq.jack35": SD_ID, "eq.jack44": "my:Mine"})
def test_jack_switch_rewrites_dac_eq(stack, ui, dsys):
    path = os.path.join(stack.run, "eq.dac")
    mine = "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1"
    wait_text(path, *SD_LINES)
    dsys.cmd("jack", "plug", "44")
    wait_text(path, mine)
    dsys.cmd("jack", "plug", "35")
    wait_text(path, *SD_LINES)
    dsys.cmd("jack", "unplug", "35")
    wait_text(path, mine)
    dsys.cmd("jack", "unplug", "44")
    assert parse_kv(dsys.cmd("jack").lines[0]) == {"active": "44", "jack35": "0", "jack44": "0"}
    assert mine in read(path)


def test_active_row_follows_jack(ui, dsys):
    dsys.cmd("bt", "disconnect", MAC)
    ui.goto("eq")
    wait_row(ui, J35, lambda r: r.active)
    dsys.cmd("jack", "plug", "44")
    wait_row(ui, J44, lambda r: r.active)
    assert [r.text for r in ui.rows().items if r.active] == [J44]
    assert ui.state()["jack"] == 44


@pytest.mark.stack(files={"data/eq/Mine.txt": MINE, "data/state": "audio.jack=44\n"},
                   settings={"eq.jack44": "my:Mine"})
def test_saved_jack_used_at_start(stack, ui, dsys):
    wait_text(os.path.join(stack.run, "eq.dac"), "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1")
    assert dsys.state()["jack"] == "44"


@pytest.mark.stack(settings={"eq.dac": SD_ID})
def test_old_headphones_preset_goes_to_both_jacks(stack, ui, dsys):
    assert dsys.get("eq.jack35") == SD_ID and dsys.get("eq.jack44") == SD_ID
    wait_text(os.path.join(stack.run, "eq.dac"), *SD_LINES)
    ui.goto("eq")
    assert row(ui, J35).sub == row(ui, J44).sub == "Fake Phones"


def test_per_headset_preset_overrides_default(stack, ui, dsys):
    path = os.path.join(stack.run, "eq.bt")
    ui.goto("eq")
    ui.tapt("Fake headset")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("pick", "Fake headset")
    assert ui.rows().texts() == ["Bluetooth default", "Off", "Fake Phones (SD)"]
    ui.tapt("Fake Phones (SD)")
    wait_text(path, *SD_LINES)
    assert dsys.get("eq.bt") == ""
    r = wait_row(ui, "Fake headset", lambda r: r.sub == "Fake Phones")
    assert r.active and not row(ui, "Bluetooth default").active
    ui.tapt("Fake headset")
    ui.tapt("Bluetooth default")
    until(lambda: read(path) == "", what="empty eq.bt")
    wait_row(ui, "Fake headset", lambda r: r.sub == "Bluetooth default")


@pytest.mark.stack(settings={"eq.bt": SD_ID})
def test_per_headset_off_silences_default(stack, ui):
    path = os.path.join(stack.run, "eq.bt")
    wait_text(path, *SD_LINES)
    ui.goto("eq")
    ui.tapt("Fake headset")
    ui.tapt("Off")
    until(lambda: read(path) == "", what="empty eq.bt")
    wait_row(ui, "Fake headset", lambda r: r.sub == "Off")


def test_remember_per_headset_toggle(stack, ui, dsys):
    ui.goto("eq")
    mark = stack.watch.mark()
    ui.tapt("Remember per headset")
    stack.watch.wait("set", lambda kv: kv["key"] == "eq.bt_per_device", since=mark)
    assert dsys.get("eq.bt_per_device") == "0"
    until(lambda: ui.rows().texts() == [J35, J44, "S/PDIF", "USB DAC", "Bluetooth", "Remember per headset",
                                        "EQ bypass (A/B)", "Bit-perfect direct", "Crossfeed (bs2b)",
                                        "Bass tilt", "Treble tilt", "Presets"],
          what="list without the headset row")
    assert row(ui, "Remember per headset").sub == "Off"


def test_active_row_follows_output(ui, dsys):
    ui.goto("eq")
    dsys.cmd("usb", "attach")
    wait_row(ui, "USB DAC", lambda r: r.active)
    assert [r.text for r in ui.rows().items if r.active] == ["USB DAC"]
    dsys.cmd("usb", "detach")
    wait_row(ui, "Bluetooth default", lambda r: r.active)


@with_mine
def test_presets_screen_sections(ui):
    open_presets(ui)
    rows = ui.rows()
    assert rows.texts() == ["My presets", "Mine", "New preset", "AutoEQ on SD card", "Fake Phones"]
    assert [r.text for r in rows.items if r.header] == ["My presets", "AutoEQ on SD card"]
    assert rows.hold


def test_new_preset_opens_editor_and_saves(stack, ui):
    open_presets(ui)
    ui.tapt("New preset")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("text", "Preset name")
    ui.type("Warm")
    assert ui.state()["nav"] == "home>eq>eq_presets>eq_edit"
    assert "Warm" in ui.texts()
    wait_text(preset(stack, "Warm"), "# discfw: graphic", "Filter 10: ON HSC Fc 16000 Hz Gain 0 dB Q 1.41")
    ui.back()
    wait_row(ui, "Warm")


@with_mine
def test_new_preset_rejects_taken_name(stack, ui):
    open_presets(ui)
    n = ui.state()["toastn"]
    ui.tapt("New preset")
    ui.type("Mine")
    st = ui.wait_toast(n)
    assert (st["nav"], st["toast"]) == ("home>eq>eq_presets", "A preset with this name exists")
    assert read(preset(stack, "Mine")) == MINE


def test_sd_preset_is_read_only_filter_list(ui):
    open_presets(ui)
    ui.tapt("Fake Phones")
    assert ui.state()["nav"] == "home>eq>eq_presets>eq_param"
    rows = ui.rows()
    assert rows.texts() == ["Customize…", "Preamp -6.2 dB", "LSC  105 Hz", "PK  2k Hz", "HSC  10k Hz"]
    assert [r.sub for r in rows.items[2:]] == ["+5.5 dB · Q 0.70", "-3.1 dB · Q 1.40", "+2.0 dB · Q 0.70"]
    assert "dim" in rows[1].flags
    ui.hold_row("PK  2k Hz")
    assert ui.state()["modal"] == 0
    ui.tap_row("PK  2k Hz")
    assert ui.state()["nav"] == "home>eq>eq_presets>eq_param"


def test_customize_copies_sd_preset(stack, ui):
    open_presets(ui)
    ui.tapt("Fake Phones")
    ui.tap_row("Customize…")
    assert ui.state()["nav"] == "home>eq>eq_presets>eq_param>eq_edit"
    assert any(t.text == "Parametric (3)" for t in ui.targets())
    text = wait_text(preset(stack, "Fake Phones"), "# discfw: preamp auto", *SD_LINES[1:])
    assert "Preamp: -6.2 dB" not in text
    ui.back()
    ui.back()
    wait_row(ui, "Fake Phones")
    assert ui.rows().texts().count("Fake Phones") == 2


@with_mine
def test_own_preset_hold_menu(ui):
    open_presets(ui)
    ui.hold_row("Mine")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", "Mine")
    assert ui.rows().texts() == ["Rename…", "Duplicate", "Delete…"]
    ui.back()
    ui.hold_row("Fake Phones")
    assert ui.state()["modal"] == 0


@pytest.mark.stack(files={"data/eq/Mine.txt": MINE}, settings={"eq.jack35": "my:Mine"})
def test_rename_preset_moves_file_and_assignment(stack, ui, dsys):
    open_presets(ui)
    ui.hold_row("Mine")
    ui.tap_row("Rename…")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("text", "Rename")
    ui.type("Bright")
    wait_row(ui, "Bright")
    assert row(ui, "Mine") is None
    assert read(preset(stack, "Mine")) is None
    assert "Gain 3 dB" in read(preset(stack, "Bright"))
    until(lambda: dsys.get("eq.jack35") == "my:Bright", what="eq.jack35 reassigned")
    assert "PK Fc 1000 Hz Gain 3 dB" in read(os.path.join(stack.run, "eq.dac"))


@with_mine
def test_duplicate_preset_opens_copy(stack, ui):
    open_presets(ui)
    ui.hold_row("Mine")
    ui.tapt("Duplicate")
    assert ui.state()["nav"] == "home>eq>eq_presets>eq_edit"
    assert "Mine 2" in ui.texts()
    wait_text(preset(stack, "Mine 2"), "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1")
    assert read(preset(stack, "Mine")) == MINE


@pytest.mark.stack(files={"data/eq/Mine.txt": MINE}, settings={"eq.jack35": "my:Mine"})
def test_delete_preset_after_confirm(stack, ui, dsys):
    open_presets(ui)
    ui.hold_row("Mine")
    ui.tap_row("Delete…")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("confirm", 'Delete "Mine"?')
    ui.tapt("Cancel")
    assert ui.state()["modal"] == 0
    assert read(preset(stack, "Mine")) == MINE
    ui.hold_row("Mine")
    ui.tap_row("Delete…")
    ui.tapt("Delete")
    until(lambda: row(ui, "Mine") is None, what="Mine gone from the list")
    assert read(preset(stack, "Mine")) is None
    until(lambda: dsys.get("eq.jack35") == "", what="eq.jack35 cleared")
    until(lambda: read(os.path.join(stack.run, "eq.dac")) == "", what="empty eq.dac")


@pytest.mark.stack(files={"data/eq/Mine.txt": MINE}, settings={"eq.jack35": "my:Mine"})
def test_band_buttons_change_value_and_file(stack, ui):
    open_editor(ui)
    assert step(ui, "31", 1) == "+0.5"
    assert step(ui, "31", 1) == "+1.0"
    assert step(ui, "63", -1) == "-0.5"
    wait_text(os.path.join(stack.run, "eq.dac"), "ON LSC Fc 31.5 Hz Gain 1 dB", "ON PK Fc 63 Hz Gain -0.5 dB",
              timeout=3)
    wait_text(preset(stack, "Mine"), "ON LSC Fc 31.5 Hz Gain 1 dB", "ON PK Fc 63 Hz Gain -0.5 dB")


@with_mine
def test_preamp_manual_and_back_to_auto(stack, ui):
    open_editor(ui)
    col, _, _ = spin(ui, "Auto")
    auto = float(col.text)
    assert step(ui, "Auto", -1) == f"{auto - 0.5:+.1f}"
    assert ui.find("Preamp") and not ui.find("Auto")
    text = wait_text(preset(stack, "Mine"), f"Preamp: {auto - 0.5:g} dB")
    assert "preamp auto" not in text
    value = value_label(ui, "Preamp")
    ui.tap(value.x, value.y)
    assert ui.find("Auto")
    wait_text(preset(stack, "Mine"), "# discfw: preamp auto")


@with_mine
def test_strip_swipes_to_later_bands(stack, ui):
    open_editor(ui)
    assert ui.find("16k") is None
    ui.swipe(300, 275, 60, 275, 300)
    assert ui.find("16k") and ui.find("31") is None
    assert step(ui, "16k", 1) == "+0.5"
    wait_text(preset(stack, "Mine"), "ON HSC Fc 16000 Hz Gain 0.5 dB")
    ui.swipe(80, 275, 320, 275, 300)
    assert ui.find("31")


@with_mine
def test_add_filter(stack, ui):
    open_param(ui)
    rows = ui.rows()
    assert rows.texts() == ["PK  1k Hz", "Add filter"]
    assert rows[0].sub == "+3.0 dB · Q 1.00"
    ui.tapt("Add filter")
    assert ui.state()["nav"].endswith(">eq_param>eq_filter")
    assert "Filter 2" in ui.texts()
    ui.back()
    rows = ui.rows()
    assert rows.texts() == ["PK  1k Hz", "PK  1k Hz", "Add filter"]
    assert rows[1].sub == "0 dB · Q 1.00"
    wait_text(preset(stack, "Mine"), "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1\n",
              "Filter 2: ON PK Fc 1000 Hz Gain 0 dB Q 1\n")


@with_mine
def test_filter_editor_changes_every_field(stack, ui):
    open_param(ui)
    ui.tap_row("PK  1k Hz")
    assert ui.state()["nav"].endswith(">eq_param>eq_filter")
    assert step(ui, "Type", 1) == "LSC"
    assert step(ui, "Hz", 1) == "1.06k"
    assert step(ui, "dB", -1) == "+2.9"
    assert step(ui, "Q", 1) == "1.06"
    on = value_label(ui, "On")
    ui.tap(on.x, on.y)
    assert ui.find("Off") and not ui.find("On")
    wait_text(preset(stack, "Mine"), "Filter 1: OFF LSC Fc 1060 Hz Gain 2.9 dB Q 1.06\n")
    ui.back()
    r = ui.rows()[0]
    assert (r.text, r.sub, r.right) == ("LSC  1.06k Hz", "+2.9 dB · Q 1.06", "off")
    assert "dim" in r.flags


@with_mine
def test_filter_type_without_gain(stack, ui):
    open_param(ui)
    ui.tap_row("PK  1k Hz")
    assert step(ui, "Type", -1) == "HPQ"
    assert spin(ui, "dB")[0].text == "–"
    assert step(ui, "dB", 1) == "–"
    wait_text(preset(stack, "Mine"), "Filter 1: ON HPQ Fc 1000 Hz Q 1\n")


@with_mine
@pytest.mark.parametrize("action, rows, line", [
    ("Turn off", ["PK  1k Hz", "Add filter"], re.compile(r"Filter 1: OFF PK Fc 1000 Hz Gain 3 dB Q 1\n")),
    ("Duplicate", ["PK  1k Hz", "PK  1k Hz", "Add filter"], re.compile(r"Filter 2: ON PK Fc 1000 Hz Gain 3 dB Q 1\n")),
    ("Delete", ["Add filter"], re.compile(r"^(?!.*Gain 3 dB)", re.S)),
])
def test_filter_hold_menu(stack, ui, action, rows, line):
    open_param(ui)
    ui.hold_row("PK  1k Hz")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", "Filter 1")
    assert ui.rows().texts() == ["Turn off", "Duplicate", "Delete"]
    ui.tapt(action)
    assert ui.rows().texts() == rows
    until(lambda: (t := read(preset(stack, "Mine"))) and "# discfw: graphic" in t and line.search(t),
          what=f"preset after {action}")


@pytest.mark.stack(files={"data/eq/Mine.txt": MINE.replace("ON PK", "OFF PK")})
def test_filter_hold_menu_turns_on(stack, ui):
    open_param(ui)
    assert ui.rows()[0].right == "off"
    ui.hold_row("PK  1k Hz")
    ui.tapt("Turn on")
    assert ui.rows()[0].right == ""
    wait_text(preset(stack, "Mine"), "Filter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1\n")


@pytest.mark.stack(settings={"eq.jack35": SD_ID})
def test_eq_bypass_and_tone_tilt(stack, ui, dsys):
    path = os.path.join(stack.run, "eq.dac")
    wait_text(path, *SD_LINES)
    ui.goto("eq")
    assert row(ui, "EQ bypass (A/B)").sub == "Active"
    ui.tapt("EQ bypass (A/B)")
    until(lambda: read(path) == "", what="eq.dac cleared on bypass")
    assert wait_row(ui, "EQ bypass (A/B)", lambda r: r.sub == "Bypassed").active
    ui.tapt("EQ bypass (A/B)")
    wait_text(path, *SD_LINES)

    ui.tapt("Bass tilt")
    assert ui.state()["modalk"] == "number"
    _, plus = sorted((t for t in ui.targets() if t.kind == "button" and not t.text), key=lambda t: t.x)
    ui.tap(plus.x, plus.y)
    ui.tapt("OK")
    assert dsys.get("eq.bass_db") == "1"
    wait_text(path, "ON LSC Fc 105 Hz Gain 1 dB Q 0.707")
    assert wait_row(ui, "Bass tilt", lambda r: r.sub == "+1 dB").sub == "+1 dB"

    ui.tapt("Treble tilt")
    assert ui.state()["modalk"] == "number"
    minus, _ = sorted((t for t in ui.targets() if t.kind == "button" and not t.text), key=lambda t: t.x)
    ui.tap(minus.x, minus.y)
    ui.tapt("OK")
    assert dsys.get("eq.treble_db") == "-1"
    wait_text(path, "ON HSC Fc 8000 Hz Gain -1 dB Q 0.707")
    assert wait_row(ui, "Treble tilt", lambda r: r.sub == "-1 dB").sub == "-1 dB"


@pytest.mark.stack(settings={"eq.jack35": SD_ID, "play.replaygain": "auto"})
def test_crossfeed_and_bit_perfect_direct(stack, ui, dsys, mpd):
    path = os.path.join(stack.run, "eq.dac")
    wait_text(path, *SD_LINES)
    ui.goto("eq")
    assert row(ui, "Crossfeed (bs2b)").sub == "Off"
    assert row(ui, "Bit-perfect direct").sub == "Off"

    ui.tapt("Crossfeed (bs2b)")
    assert ui.state()["modalk"] == "pick"
    ui.tapt("bs2b Default")
    assert dsys.get("eq.crossfeed") == "default"
    wait_text(path, "# discfw: crossfeed default")
    assert wait_row(ui, "Crossfeed (bs2b)", lambda r: r.sub == "bs2b Default").sub == "bs2b Default"

    ui.tapt("Bit-perfect direct")
    assert dsys.get("audio.direct") == "1"
    until(lambda: read(path) == "", what="eq.dac cleared in bit-perfect direct mode")
    until(lambda: mpd.dict("replay_gain_status").get("replay_gain_mode") == "off",
          what="MPD replaygain forced off in direct mode")
    assert wait_row(ui, "Bit-perfect direct", lambda r: r.sub == "On").active

    ui.tapt("Bit-perfect direct")
    assert dsys.get("audio.direct") == "0"
    wait_text(path, "# discfw: crossfeed default", *SD_LINES)
    until(lambda: mpd.dict("replay_gain_status").get("replay_gain_mode") == "auto",
          what="MPD replaygain restored after direct mode off")
