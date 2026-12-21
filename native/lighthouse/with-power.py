#!/usr/bin/env python3
"""Exclusive Lighthouse hardware session; sleep the configured stations on exit."""
from pathlib import Path
import argparse
import fcntl
import os
import signal
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
POWER = HERE / "power"
LOCK = HERE / ".hardware-session.lock"

def run_session(command, warmup=15):
    stop = None
    child = None
    power_attempted = False

    def on_signal(signum, frame):
        nonlocal stop
        if stop is None:
            stop = signum

    with LOCK.open("a+") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print("Another Lighthouse hardware session owns the power lock.", file=sys.stderr)
            return 1

        handlers = {s: signal.signal(s, on_signal) for s in
                    (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)}
        result = 1
        try:
            if stop is not None:
                return 128 + stop
            power_attempted = True
            subprocess.run([str(POWER), "wake"], check=True, timeout=35)
            print("Waiting for Lighthouse motors to spin up.", flush=True)
            deadline = time.monotonic() + warmup
            while stop is None and time.monotonic() < deadline:
                time.sleep(.2)
            if stop is None:
                child = subprocess.Popen(command, start_new_session=True)
                while stop is None and child.poll() is None:
                    time.sleep(.1)
                if child.poll() is not None:
                    result = child.returncode
            if stop is not None:
                result = 128 + stop
        except (OSError, subprocess.SubprocessError) as exc:
            print(f"Lighthouse session failed: {exc}", file=sys.stderr)
        finally:
            if child is not None and child.poll() is None:
                try:
                    os.killpg(child.pid, signal.SIGTERM)
                    child.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    os.killpg(child.pid, signal.SIGKILL)
                    child.wait()
                except ProcessLookupError:
                    child.wait()
            if power_attempted:
                try:
                    subprocess.run([str(POWER), "sleep"], check=True, timeout=35)
                except (OSError, subprocess.SubprocessError) as exc:
                    print(f"WARNING: sleep not confirmed: {exc}. Run power status.", file=sys.stderr)
                    result = result or 1
            for sig, previous in handlers.items():
                signal.signal(sig, previous)
        return result if result >= 0 else 128 - result

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--warmup", type=int, default=15)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    cmd = args.command
    if cmd and cmd[0] == "--":
        cmd = cmd[1:]
    if not cmd or not 0 <= args.warmup <= 60:
        parser.error("Supply a hardware command and a warmup of 0-60 seconds.")
    if args.dry_run:
        print("Would acquire exclusive hardware lock, wake both stations, run:",
              repr(cmd), "and sleep both stations when it exits.")
        return 0
    return run_session(cmd, args.warmup)

if __name__ == "__main__":
    sys.exit(main())
