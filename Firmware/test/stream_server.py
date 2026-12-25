# SPDX-License-Identifier: GPL-3.0-only
"""Serve only the project's synthetic 128 kbit/s MP3 frame on a LAN address."""
import argparse
from pathlib import Path
import re
import socket
import time


def stream(client, frame, interval, pause):
    client.settimeout(8)
    with client.makefile("rb") as request:
        if not request.readline(1024).startswith(b"GET /test.mp3 "):
            return
        for _ in range(32):
            header = request.readline(1024)
            if header in (b"\r\n", b"\n"):
                break
            if not header:
                return
        else:
            return
    client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    client.sendall(b"HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n")
    start = time.monotonic()
    next_pause = interval
    count = 0
    while True:
        # Keep the encoder clock running during stalls. Send the backlog
        # after each stall instead of permanently losing a second of audio.
        due = count * len(frame) / 16000
        delay = start + due - time.monotonic()
        if delay > 0:
            time.sleep(delay)
        if interval and due >= next_pause:
            print(f"{due:.3f}s: pause {pause}s, {count} frames", flush=True)
            time.sleep(pause)
            next_pause += interval
        before = time.monotonic()
        client.sendall(frame)
        blocked = time.monotonic() - before
        if blocked > 0.1:
            print(f"{due:.3f}s: sendall blocked {blocked:.3f}s", flush=True)
        count += 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("address")
    parser.add_argument("--connect", action="store_true", help="connect to a reverse test build")
    parser.add_argument("--port", type=int, default=18426)
    parser.add_argument("--interval", type=float, default=0, help="seconds between stalls")
    parser.add_argument("--pause", type=float, default=1, help="stall duration in seconds")
    args = parser.parse_args()
    if args.pause < 0 or args.interval < 0 or (args.interval and args.interval <= args.pause):
        parser.error("Use an interval longer than the pause, or zero to disable stalls")
    source = Path(__file__).resolve().parents[1] / "src" / "test_mp3.h"
    frame = bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]{2}", source.read_text(encoding="utf-8")))
    assert len(frame) == 384
    if args.connect:
        deadline = time.monotonic() + 60
        while True:
            try:
                client = socket.create_connection((args.address, args.port), timeout=1)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.15)
        with client:
            print(f"Connected {client.getpeername()}", flush=True)
            try:
                stream(client, frame, args.interval, args.pause)
            except OSError as exc:
                print(exc, flush=True)
        return
    with socket.socket() as server:
        server.bind((args.address, args.port))
        server.listen(1)
        print(f"http://{args.address}:{args.port}/test.mp3", flush=True)
        while True:
            client, peer = server.accept()
            print(f"Connected {peer}", flush=True)
            with client:
                try:
                    stream(client, frame, args.interval, args.pause)
                except OSError as exc:
                    print(exc, flush=True)


if __name__ == "__main__":
    main()
