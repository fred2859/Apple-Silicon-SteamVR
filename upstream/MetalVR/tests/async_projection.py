"""Check simulated Metal overlay fallback with and without direct projection."""

import argparse
import os
from pathlib import Path
import re
import socket
import subprocess
import tempfile

from async_session_recovery import connect, wait_for


def check(build, direct):
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    env = {k: v for k, v in os.environ.items() if not k.startswith(("MVR_", "METALVR_"))}
    env.update(METALVR_PORT=str(port), MVR_SIM_COMPOSITOR_ONLY="1",
               MVR_SIM_ASYNC_PRESENT="1", MVR_SIM_ASYNC_LAYER="1",
               MVR_SIM_DIRECT_PROJECTION=str(int(direct)))
    with tempfile.TemporaryFile(mode="w+") as log:
        daemon = subprocess.Popen([build / "daemon/metalvrd", "--driver", "sim",
                                   "--port", str(port)], env=env, stdout=log,
                                  stderr=subprocess.STDOUT)
        try:
            with wait_for(lambda: connect(port), bool):
                pass
            # Overlay on, off, then on again for 60 frames each.
            subprocess.run([build / "tests/xr_smoke", "--runtime",
                            build / "runtime/libmetalvr_openxr.dylib", "--frames",
                            "180", "--alternate-direct"], env=env, check=True, timeout=30)
        finally:
            daemon.terminate()
            try:
                daemon.wait(timeout=5)
            except subprocess.TimeoutExpired:
                daemon.kill()
                daemon.wait()
                raise
            finally:
                log.seek(0)
                output = log.read()
                print(output)
    expected = 60 if direct else 0
    if daemon.returncode or not re.search(
            r"async layers: accepted=180 retired=180 dropped=0 peak=\d+ error=0\b", output):
        raise AssertionError("daemon did not cleanly retire all submissions")
    if f"sim: {180-expected} composed frames, {expected} direct projections" not in output:
        raise AssertionError("unexpected composition path counts")
    draws = re.search(r"direct publications=(\d+) direct draws=(\d+)", output)
    if not draws or int(draws[1]) != expected or (int(draws[2]) > 0) != direct:
        raise AssertionError("unexpected presenter path")
    if not re.search(r"sim presenter: \d+ completed, .*?, 0 failures\b", output):
        raise AssertionError("presenter failure or missing statistics")
    print(f"PASS direct={direct} draws={draws[2]} retired=180")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    root = parser.parse_args().build.resolve()
    for enabled in (True, False):
        check(root, enabled)
