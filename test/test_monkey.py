import os

import pytest

from harness.crawl import Fatal, Monkey, save
from test_crawl import seed_content

pytestmark = pytest.mark.monkey


def seeds(config):
    base = config.getoption("seed")
    return [base + i for i in range(4 if config.getoption("full") else 1)]


def pytest_generate_tests(metafunc):
    if "monkey_seed" in metafunc.fixturenames:
        metafunc.parametrize("monkey_seed", seeds(metafunc.config))


def test_monkey(stack, request, monkey_seed):
    seconds = request.config.getoption("monkey_seconds") or (300 if request.config.getoption("full") else 60)
    seed_content(stack)
    monkey = Monkey(stack, monkey_seed, seconds)
    try:
        report = monkey.run()
    except Fatal as e:
        save(os.path.join(stack.artifacts, "monkey.json"), {"seed": monkey_seed, "log": [list(a) for a in monkey.log]})
        pytest.fail(f"monkey seed {monkey_seed}: {e}", pytrace=False)
    save(os.path.join(stack.artifacts, "monkey.json"), report)
    assert report["actions"] > seconds, f"monkey made only {report['actions']} actions in {seconds} s"
