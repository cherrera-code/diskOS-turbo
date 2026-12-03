import pytest

from harness.util import until

pytestmark = pytest.mark.ui

GAP = 4
BOTTOM = [2, 3, 3, 5, 3, 2]
LOWER = ["qwertyuiop", "asdfghjkl", "zxcvbnm,.-"]
ABC, MODE, OK = 1, 2, 4


class Keyboard:
    def __init__(self, ui):
        self.ui = ui
        kb = [t for t in ui.targets() if t.kind == "keyboard"]
        assert len(kb) == 1, kb
        t = kb[0]
        self.left, self.top, self.w, self.h = t.x - (t.w - 1) // 2, t.y - (t.h - 1) // 2, t.w, t.h

    def center(self, row, idx):
        rh = (self.h - 3 * GAP) / 4
        y = self.top + row * (rh + GAP) + rh / 2
        if row < 3:
            bw = (self.w - 9 * GAP) / 10
            return round(self.left + idx * (bw + GAP) + bw / 2), round(y)
        unit = (self.w - (len(BOTTOM) - 1) * GAP) / sum(BOTTOM)
        x = self.left + sum(BOTTOM[:idx]) * unit + idx * GAP + BOTTOM[idx] * unit / 2
        return round(x), round(y)

    def press(self, row, idx):
        self.ui.tap(*self.center(row, idx))

    def letter(self, ch):
        row = next(r for r, keys in enumerate(LOWER) if ch.lower() in keys)
        self.press(row, LOWER[row].index(ch.lower()))

    def backspace(self):
        self.press(1, 9)

    def bottom(self, idx):
        self.press(3, idx)


def typed(ui):
    lines = ui.dump("top")
    i = next(i for i, l in enumerate(lines) if l.lstrip().startswith("textarea "))
    return lines[i + 1].split(" text=", 1)[1]


def open_new_playlist(ui):
    ui.goto("playlists")
    t = next(t for t in ui.targets() if t.kind == "label" and t.y < 70)
    ui.tap(t.x, t.y)
    ui.tap_row("New empty playlist…")
    assert ui.state()["modalk"] == "text"
    return Keyboard(ui)


def test_typing_on_the_keyboard_creates_playlist(ui, mpd):
    kb = open_new_playlist(ui)
    kb.letter("a")
    kb.letter("b")
    assert typed(ui) == "ab"
    kb.bottom(MODE)
    kb.press(0, 0)
    assert typed(ui) == "ab1"
    kb.bottom(MODE)
    kb.press(0, 0)
    assert typed(ui) == "ab1["
    kb.backspace()
    assert typed(ui) == "ab1"
    kb.bottom(ABC)
    kb.bottom(ABC)
    kb.letter("z")
    assert typed(ui) == "ab1Z"
    kb.bottom(ABC)
    kb.letter("q")
    assert typed(ui) == "ab1Zq"
    kb.bottom(OK)
    assert ui.state()["modal"] == 0
    until(lambda: "ab1Zq" in mpd.playlists(), "playlist ab1Zq in MPD")


def test_space_key_and_ok_with_spaces(ui, mpd):
    kb = open_new_playlist(ui)
    kb.letter("x")
    kb.bottom(3)
    kb.letter("y")
    assert typed(ui) == "x y"
    kb.bottom(OK)
    until(lambda: "x y" in mpd.playlists(), "playlist 'x y' in MPD")
