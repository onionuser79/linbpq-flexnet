#!/usr/bin/env python3
"""Snapshot an (X)Net node's `L` and `D <dest> *` side by side.

Purpose: pin down how (X)Net derives the cost it advertises to each
neighbour. `D <dest> *` prints, per neighbour, the offer received
(positive) or the cost last advertised to it (negative); `L` prints the
Q/T of every link. Sampled together, every negative value can be
checked against `T` and that neighbour's Q/T. Run it next to a pcap of
the node's AXUDP links so the wire values can be matched to the table.

One telnet session is kept open for the whole run (no SYS needed).
Credentials come from the environment:
    XCW_USER, XCW_PW      login for the (X)Net node

Usage (from a host that reaches the node):
    ./xnet_cost_watch.py --host 44.134.24.2 --interval 120 --duration 3600 \
        --out /tmp/cost.jsonl IQ2LB DK0WUE IGATE
"""
import argparse
import json
import os
import socket
import sys
import time
from datetime import datetime, timezone


def strip_iac(data):
    out = bytearray()
    i = 0
    while i < len(data):
        if data[i] == 0xFF and i + 2 < len(data):
            i += 3
            continue
        out.append(data[i])
        i += 1
    return bytes(out)


class Tel:
    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=20)

    def send(self, line):
        self.sock.sendall((line + "\r").encode("latin-1"))

    def until_prompt(self, limit=15.0):
        deadline = time.time() + limit
        buf = b""
        while time.time() < deadline:
            self.sock.settimeout(max(0.2, deadline - time.time()))
            try:
                chunk = self.sock.recv(8192)
            except socket.timeout:
                break
            if not chunk:
                raise ConnectionError("node closed the session")
            buf += chunk
            if buf.rstrip().endswith(b"=>"):
                break
        return strip_iac(buf).decode("latin-1", "replace").replace("\r", "")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--port", type=int, default=23)
    ap.add_argument("--interval", type=int, default=120)
    ap.add_argument("--duration", type=int, default=3600)
    ap.add_argument("--out", required=True)
    ap.add_argument("dests", nargs="+")
    a = ap.parse_args()

    user, pw = os.environ.get("XCW_USER"), os.environ.get("XCW_PW")
    if not user or not pw:
        sys.exit("XCW_USER / XCW_PW not set")

    t = Tel(a.host, a.port)
    t.until_prompt(3.0)
    t.send(user)
    t.until_prompt(2.0)
    t.send(pw)
    t.until_prompt(4.0)

    end = time.time() + a.duration
    with open(a.out, "a") as f:
        while time.time() < end:
            rec = {"t": datetime.now(timezone.utc).isoformat(timespec="seconds")}
            t.send("L")
            rec["L"] = t.until_prompt()
            rec["D"] = {}
            for d in a.dests:
                t.send(f"D {d} *")
                rec["D"][d] = t.until_prompt()
            f.write(json.dumps(rec) + "\n")
            f.flush()
            time.sleep(max(0, a.interval - 10))
    t.send("B")


if __name__ == "__main__":
    main()
