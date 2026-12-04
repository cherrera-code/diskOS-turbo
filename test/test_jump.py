import os

import pytest

from harness.ui import PLAY
from harness.util import until

pytestmark = pytest.mark.ui

DAWN = "Alpha Band/First Light/01 Dawn.flac"
NOON = "Alpha Band/First Light/03 High Noon.flac"
LEFT = "Beta Duo/Twin Peaks/01 Left.ogg"


def write_file(path, lines):
    with open(path, "w") as f:
        for line in lines:
            f.write(line + "\n")


def headers(ui):
    return [r.text for r in ui.rows().items if r.header]


def test_jump_empty_history_surfaces_recently_added_and_plays(ui, mpd):
    ui.tapt("Jump Back In")
    assert ui.state()["nav"] == "home>jump"
    assert headers(ui) == ["Quick Mixes", "Recently Added"]
    assert "Recently Added Mix" in ui.rows().texts()
    ui.tap_row("Recently Added Mix")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="mix playing")
    assert mpd.status()["random"] == "1"


def test_jump_renders_all_five_sections_and_plays_favorites_mix(stack, ui, mpd):
    write_file(
        os.path.join(stack.data, "history.tsv"),
        [
            f"1000\t{DAWN}\tAlpha Band\tFirst Light\tDawn\tRock\t2001\t120000",
            f"2000\t{LEFT}\tBeta Duo\tTwin Peaks\tLeft\tJazz\t2010\t90000",
            f"3000\t{DAWN}\tAlpha Band\tFirst Light\tDawn\tRock\t2001\t150000",
        ],
    )
    write_file(os.path.join(stack.data, "favorites.txt"), [NOON, DAWN])

    ui.goto("jump")
    assert headers(ui) == ["Quick Mixes", "Recently Played", "Heavy Rotation", "Favorites", "Recently Added"]
    rows = ui.rows().items
    heavy_hdr = next(r.i for r in rows if r.header and r.text == "Heavy Rotation")
    assert rows[heavy_hdr + 1].text == "Dawn"
    assert rows[heavy_hdr + 1].right == "2×"

    ui.tap_row("Favorites Mix")
    ui.wait(lambda s: s["nav"] == "home>jump>nowplaying" and s["state"] == PLAY, what="favorites mix playing")
    assert set(r["file"] for r in mpd.queue()) == {DAWN, NOON}


def test_jump_hold_favorite_removes_it(stack, ui, mpd):
    fav_path = os.path.join(stack.data, "favorites.txt")
    write_file(fav_path, [DAWN, LEFT])

    ui.goto("jump")
    rows = ui.rows().items
    fav_hdr = next(r.i for r in rows if r.header and r.text == "Favorites")
    first_fav = rows[fav_hdr + 1]
    ui.row(first_fav.i, "hold")
    assert ui.state()["modalk"] == "menu"
    ui.tap_row("Remove favorite")
    until(lambda: open(fav_path).read().splitlines() == [DAWN], "favorite removed")
    until(lambda: [r.text for r in ui.rows().items if r.header and r.text == "Favorites"] == ["Favorites"]
          and ui.rows().items[next(r.i for r in ui.rows().items if r.header and r.text == "Favorites") + 1].text == "Dawn",
          "feed refreshed")
