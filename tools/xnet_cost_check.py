#!/usr/bin/env python3
"""Check the cost an (X)Net node puts on the wire against its own tables.

Inputs: a pcap of AXUDP links to the (X)Net node and the JSONL written
by xnet_cost_watch.py on the same node over the same window. For every
compact route record the node sent (PID 0xCE, '3' batch) about a
destination that was sampled, the record's cost is compared with the
node's `T` for that destination and the `Q/T` of the link it was sent
on, both from the last sample before the frame (OUT). Records the node
received are compared with the value `D <dest> *` lists for the sending
neighbour in the first sample after the frame (IN), next to that link's
Q/T, to show whether the listed value is the wire value or adds the link.

usage: xnet_cost_check.py <pcap> <jsonl> <xnet-call> [max-age-s]
"""
import json
import re
import struct
import sys
from collections import Counter, defaultdict
from datetime import datetime

INF = 60000
L_ROW = re.compile(r"^\s*(\d+):(\S+)\s+(\d*)\s*(\+?)([QIF])\s+(\d+|-)", re.M)
D_HEAD = re.compile(r"\*\*\* (\S+)\s+\((\d+)-(\d+)\) T=(\d+)")
D_ROW = re.compile(r"^\s{4}(\S+)\s+(-?\d+)\s*$", re.M)


def call(b):
    c = "".join(chr(x >> 1) for x in b[:6]).strip()
    ssid = (b[6] >> 1) & 0x0F
    return f"{c}-{ssid}" if ssid else c


def pcap_udp(path):
    with open(path, "rb") as f:
        hdr = f.read(24)
        link = struct.unpack("<I", hdr[20:24])[0]
        off = {113: 16, 276: 20, 1: 14}.get(link, 16)
        while True:
            rh = f.read(16)
            if len(rh) < 16:
                return
            ts, tu, incl, _ = struct.unpack("<IIII", rh)
            pkt = f.read(incl)
            ip = pkt[off:]
            if not ip or ip[0] >> 4 != 4:
                continue
            ihl = (ip[0] & 0x0F) * 4
            yield ts + tu / 1e6, ip[ihl + 8:]


def ce_batches(path, src_call=None, dst_call=None):
    """(t, from, to, payload) for every PID-0xCE '3' I frame, optionally
    filtered on sender / receiver."""
    for t, ax in pcap_udp(path):
        ax = ax[:-2]                        # AXUDP trailer: AX.25 CRC
        addrs, i = [], 0
        while i + 7 <= len(ax):
            addrs.append(ax[i:i + 7])
            if ax[i + 6] & 1:
                break
            i += 7
        if len(addrs) < 2 or len(ax) < 7 * len(addrs) + 2:
            continue
        ctl = ax[7 * len(addrs)]
        if ctl & 1:                         # not an I frame
            continue
        pid = ax[7 * len(addrs) + 1]
        info = ax[7 * len(addrs) + 2:]
        frm, to = call(addrs[1]), call(addrs[0])
        if pid != 0xCE or info[:1] != b"3":
            continue
        if (src_call and frm != src_call) or (dst_call and to != dst_call):
            continue
        yield t, frm, to, info.decode("latin-1")


def records(payload):
    """Mirror of flex_parse_compact_records()."""
    p = payload[1:].rstrip("\r\n")
    withdrawal = p.endswith("-")
    if withdrawal:
        p = p[:-1]
    p = p.rstrip(" ")
    out, i = [], 0
    while i < len(p):
        while i < len(p) and p[i] == " ":
            i += 1
        if len(p) - i < 8:
            break
        cs = p[i:i + 6].replace(" ", "")
        lo, hi = ord(p[i + 6]) - 0x30, ord(p[i + 7]) - 0x30
        i += 8
        j = i
        while j < len(p) and p[j].isdigit():
            j += 1
        cost = int(p[i:j]) if j > i else 0
        i = j
        out.append((cs, lo, hi, INF if withdrawal else cost))
    return out


def samples(path):
    out = []
    for line in open(path):
        r = json.loads(line)
        t = datetime.fromisoformat(r["t"]).timestamp()
        qt = {}
        for m in L_ROW.finditer(r["L"]):
            if m.group(5) == "F" and m.group(6) != "-":
                qt[m.group(2)] = int(m.group(6))
        tt, nb = {}, {}
        for text in r["D"].values():
            m = D_HEAD.search(text)
            if not m:
                continue
            key = (m.group(1), int(m.group(2)), int(m.group(3)))
            tt[key] = int(m.group(4))
            for r2 in D_ROW.finditer(text[m.end():]):
                nb[(key, r2.group(1))] = int(r2.group(2))
        out.append((t, qt, tt, nb))
    return out


def last_sample(smp, t, max_age):
    prev = [s for s in smp if s[0] <= t and t - s[0] <= max_age]
    return prev[-1] if prev else None


def main():
    pcap, jsonl, me = sys.argv[1:4]
    max_age = float(sys.argv[4]) if len(sys.argv) > 4 else 60.0
    smp = samples(jsonl)

    # Outbound: what `me` puts on the wire against its own T and Q/T.
    out_d = defaultdict(Counter)
    rows = []
    n_rec = 0
    for t, _, to, payload in ce_batches(pcap, src_call=me):
        for cs, lo, hi, cost in records(payload):
            n_rec += 1
            s = last_sample(smp, t, max_age)
            if cost >= INF or not s or (cs, lo, hi) not in s[2]:
                continue
            tv, q = s[2][(cs, lo, hi)], s[1].get(to, -1)
            out_d[to][cost - tv] += 1
            rows.append((t, f"-> {to}", f"{cs} {lo}-{hi}", cost, tv, q, cost - tv))
    print(f"OUT  records {me} sent: {n_rec}")
    for to, c in sorted(out_d.items()):
        print(f"  to {to}: wire - T = " +
              ", ".join(f"{k:+d} x{v}" for k, v in sorted(c.items())))

    # Inbound: what a neighbour sent against the value `D <dest> *` lists
    # for it at `me` (the row next to that neighbour's call).
    in_d = defaultdict(Counter)
    n_in = 0
    for t, frm, _, payload in ce_batches(pcap, dst_call=me):
        for cs, lo, hi, cost in records(payload):
            n_in += 1
            s = last_sample(smp, t + max_age, max_age)   # sample AFTER the frame
            if cost >= INF or not s or s[0] < t:
                continue
            key = (cs, lo, hi)
            if (key, frm) not in s[3]:
                continue
            listed, q = s[3][(key, frm)], s[1].get(frm, -1)
            in_d[frm][(listed - cost, q)] += 1
            rows.append((t, f"<- {frm}", f"{cs} {lo}-{hi}", cost, listed, q,
                         listed - cost))
    print(f"IN   records {me} received: {n_in}")
    for frm, c in sorted(in_d.items()):
        print(f"  from {frm}: listed - wire (Q/T) = " +
              ", ".join(f"{k[0]:+d} (qt {k[1]}) x{v}" for k, v in sorted(c.items())))

    print("\n  time      dir             dest           wire  T/lst Q/T  diff")
    for t, d, dest, cost, tv, q, df in sorted(rows):
        print(f"  {datetime.fromtimestamp(t):%H:%M:%S}  {d:<15} {dest:<14} {cost:>5} {tv:>5} {q:>4} {df:+d}")


if __name__ == "__main__":
    main()
