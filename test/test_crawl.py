import os

import pytest

from harness.crawl import Crawler, Fatal, save

pytestmark = pytest.mark.crawl

GOTO = ["folders", "nowplaying", "queue", "playlists", "library", "settings", "wifi", "bluetooth", "eq"]
PAGES = ["playback", "audio", "display", "lock", "buttons", "power", "power.performance", "power.balanced",
         "power.saver", "battery", "library", "wifi", "bluetooth", "time", "about"]
ROOTS = [("home", None)] + [("goto", g) for g in GOTO] + [("page", p) for p in PAGES]


def seed_content(stack):
    m = stack.mpd
    m.cmd('add "Alpha Band/First Light"')
    m.cmd('add "Beta Duo"')
    m.cmd('save "Road trip"')
    m.cmd('playlistadd "Short" "Gamma Solo/Opus Pocus/01 Spell.opus"')
    m.cmd("play 0")
    stack.ui.wait(lambda s: s["title"] == "Dawn", what="song in UI")
    m.cmd("pause 1")


@pytest.mark.parametrize("root", ROOTS, ids=lambda r: r[1] or r[0])
def test_crawl(stack, request, root):
    full = request.config.getoption("full")
    seed_content(stack)
    crawler = Crawler(stack, root, budget=400 if full else 50, max_depth=8 if full else 3)
    try:
        report = crawler.run()
    except Fatal as e:
        save(os.path.join(stack.artifacts, "crawl.json"), crawler.report())
        pytest.fail(f"crawl {root}: {e}", pytrace=False)
    save(os.path.join(stack.artifacts, "crawl.json"), report)
    assert report["states"] > 1, f"crawl {root} found no new state"
