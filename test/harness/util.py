import time


def until(fn, what="condition", timeout=10.0):
    deadline = time.monotonic() + timeout
    while True:
        v = fn()
        if v:
            return v
        if time.monotonic() > deadline:
            raise TimeoutError(f"timed out waiting for {what}; last {v!r}")
        time.sleep(0.05)
