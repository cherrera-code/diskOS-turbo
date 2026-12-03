import os
import re
import shutil

import pytest

from harness.media import ensure_media
from harness.stack import OUT, Stack, build_database

PATCHED_MPD = os.environ.get("DISC_PATCHED_MPD") == "1"


def pytest_addoption(parser):
    parser.addoption("--full", action="store_true", help="long crawl and monkey runs (nightly)")
    parser.addoption("--seed", type=int, default=int(os.environ.get("MONKEY_SEED", "1")), help="first monkey seed")
    parser.addoption("--monkey-seconds", type=int, default=0, help="monkey run length per seed")


def pytest_collection_modifyitems(config, items):
    if PATCHED_MPD:
        return
    skip = pytest.mark.skip(reason="needs the discfw MPD patches (run in the container)")
    for item in items:
        if "patched_mpd" in item.keywords:
            item.add_marker(skip)


@pytest.hookimpl(hookwrapper=True, tryfirst=True)
def pytest_runtest_makereport(item, call):
    outcome = yield
    rep = outcome.get_result()
    setattr(item, "rep_" + rep.when, rep)


@pytest.fixture(scope="session")
def media():
    return ensure_media(os.path.join(OUT, "media"))


@pytest.fixture(scope="session")
def mpd_db(media):
    return build_database(media, os.path.dirname(media))


@pytest.fixture
def artifacts(request):
    name = re.sub(r"[^A-Za-z0-9._-]+", "_", request.node.nodeid)
    path = os.path.join(OUT, "artifacts", name)
    shutil.rmtree(path, ignore_errors=True)
    return path


@pytest.fixture
def make_stack(media, mpd_db, artifacts, request):
    stacks = []

    def make(**options):
        s = Stack(media, mpd_db, artifacts if not stacks else f"{artifacts}/{len(stacks)}", **options)
        stacks.append(s)
        return s.start()

    yield make
    failed = getattr(request.node, "rep_call", None) is not None and request.node.rep_call.failed
    errors = []
    for s in stacks:
        if failed:
            s.diagnose()
        errors += s.health()
        errors += [e for e in s.stop() if e not in errors]
    if errors:
        pytest.fail("stack problems:\n" + "\n".join(errors), pytrace=False)


@pytest.fixture
def stack(make_stack, request):
    marker = request.node.get_closest_marker("stack")
    return make_stack(**(marker.kwargs if marker else {}))


@pytest.fixture
def ui(stack):
    return stack.ui


@pytest.fixture
def dsys(stack):
    return stack.sys


@pytest.fixture
def mpd(stack):
    return stack.mpd
