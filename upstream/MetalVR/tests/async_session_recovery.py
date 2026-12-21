"""Check async frame retirement and restart against a local simulated metalvrd."""

import argparse
import os
from pathlib import Path
import socket
import struct
import subprocess
import time


MAGIC = 0x3152564D
HEADER = struct.Struct("<IHHI")
RESULT = struct.Struct("<I")
HELLO, BEGIN, END, WAIT, SUBMIT, STATUS = 1, 3, 4, 7, 14, 15
OK, INVALID, BUSY = 0, 2, 3
METAL = 2
ASYNC_LAYER = 1 << 4
LAYER_SIZE = 192


def receive(connection, size):
    data = bytearray()
    while len(data) < size:
        chunk = connection.recv(size - len(data))
        if not chunk:
            raise ConnectionError("daemon closed the socket mid-response")
        data.extend(chunk)
    return bytes(data)


def exchange(connection, kind, payload=b""):
    connection.sendall(HEADER.pack(MAGIC, kind, 0, len(payload)) + payload)
    magic, reply, reserved, size = HEADER.unpack(receive(connection, HEADER.size))
    assert (magic, reply, reserved) == (MAGIC, kind | 0x8000, 0)
    return receive(connection, size)


def hello(connection):
    response = exchange(connection, HELLO, struct.pack("<III128s", 2, os.getpid(), METAL,
                                                       b"async session recovery"))
    result, version, _, flags = struct.unpack_from("<IIqI", response)
    assert (result, version) == (OK, 2)
    assert flags & ASYNC_LAYER, "simulated daemon did not enable async frames"


def session(connection, kind):
    return RESULT.unpack(exchange(connection, kind))[0]


def status(connection):
    return struct.unpack("<IIQ", exchange(connection, STATUS))


def frame(connection, bad_layer=False):
    result, should_render, frame_id, predicted, _, _ = struct.unpack(
        "<IIQqqq", exchange(connection, WAIT))
    assert result == OK and should_render and frame_id
    payload = struct.pack("<QQqII", frame_id, frame_id, predicted, int(bad_layer), 0)
    if bad_layer:
        payload += bytes(LAYER_SIZE)
    return frame_id, payload


def submit(connection, payload):
    return struct.unpack("<IIQ", exchange(connection, SUBMIT, payload))


def wait_for(operation, done):
    deadline = time.monotonic() + 5
    while True:
        result = operation()
        if done(result):
            return result
        if time.monotonic() >= deadline:
            raise AssertionError(f"timed out, last result was {result!r}")
        time.sleep(0.01)


def connect(port):
    try:
        return socket.create_connection(("127.0.0.1", port), timeout=2)
    except ConnectionRefusedError:
        return None


def check_recovery(port):
    with wait_for(lambda: connect(port), bool) as client, socket.create_connection(
            ("127.0.0.1", port), timeout=2) as contender:
        hello(client)
        hello(contender)
        assert session(client, BEGIN) == OK
        bad_id, bad_frame = frame(client, bad_layer=True)
        assert submit(client, bad_frame)[:2] == (OK, 1)
        assert wait_for(lambda: status(client), lambda reply: reply[2] >= bad_id) == (
            INVALID, 0, bad_id)
        assert session(contender, BEGIN) == BUSY
        assert session(client, BEGIN) == OK
        assert status(client) == (INVALID, 0, bad_id), "repeated begin cleared a live error"

        assert session(client, END) == OK
        assert session(client, BEGIN) == OK
        fresh_status = status(client)
        assert fresh_status == (OK, 0, bad_id), f"fresh session status: {fresh_status}"
        assert submit(client, bad_frame) == (INVALID, 0, bad_id), "retired frame replay accepted"
        good_id, good_frame = frame(client)
        assert good_id > bad_id and submit(client, good_frame)[:2] == (OK, 1)
        assert wait_for(lambda: status(client), lambda reply: reply[2] >= good_id) == (
            OK, 0, good_id)
        client.close()
        assert wait_for(lambda: session(contender, BEGIN), lambda result: result != BUSY) == OK
        assert status(contender) == (OK, 0, 0)
        assert session(contender, END) == OK


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("daemon", type=Path)
    args = parser.parse_args()
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]
    env = dict(os.environ, MVR_SIM_COMPOSITOR_ONLY="1", MVR_SIM_ASYNC_LAYER="1")
    daemon = subprocess.Popen([str(args.daemon.resolve()), "--driver", "sim", "--port", str(port)],
                              env=env)
    try:
        check_recovery(port)
        print("PASS: async failure remains scoped to its session, retirement survives restart, "
              "disconnect releases ownership")
    finally:
        daemon.terminate()
        try:
            daemon.wait(timeout=5)
        except subprocess.TimeoutExpired:
            daemon.kill()
            daemon.wait()


if __name__ == "__main__":
    main()
