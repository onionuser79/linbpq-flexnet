#!/usr/bin/env python3
"""AXUDP stand-in neighbour for two v2.12 live tests, on one UDP port.

  --collide CALL   the node's link keeper opens a FlexNet link to CALL.
                   CALL never answers the keeper's SABM; it sends its own
                   SABM instead (a SABM collision), and once the node
                   answers with UA it considers itself connected and sends
                   a FlexNet init (`0` MAXSSID `%!` CR, PROTOCOL_SPEC 5.3).
                   Further SABMs from the node are not answered, as a
                   connected neighbour that has already seen its UA need
                   not. The log shows whether the node took the collision
                   as the connection (it acks the init and sends its own)
                   or stayed half-open (silence, more SABMs).

  --blackhole CALL a plain L2 neighbour: UA to SABM, RR to every I-frame,
                   UA to DISC, and nothing else. NET/ROM CREQs it carries
                   are never answered, so a NET/ROM connect routed through
                   it retries out (FLEXNETCFALLBACK test).

    fake_l2_peer.py --listen 127.0.0.1:10197 --node NODEA \
        --collide FAKEA-7 --blackhole FAKEA-8 --log /tmp/fake.log

The node side needs MAP lines for both calls pointing at --listen; the
collision call also needs `F` and a FLEXNETLINK= entry.
"""
import argparse
import socket
import time

from axudp_responder import build, dec_call, fcs

SABM, UA, DISC, DM = 0x2F, 0x63, 0x43, 0x0F
PF = 0x10


def parse(frame: bytes):
    addrs = []
    i = 0
    while i + 7 <= len(frame):
        addrs.append(frame[i:i + 7])
        i += 7
        if addrs[-1][6] & 0x01:
            break
    if len(addrs) < 2 or i >= len(frame):
        return None
    ctl = frame[i]
    return {
        "dest": dec_call(addrs[0]),
        "src": dec_call(addrs[1]),
        "command": bool(addrs[0][6] & 0x80),
        "ctl": ctl,
        "pid": frame[i + 1] if (ctl & 0x01) == 0 and i + 1 < len(frame) else None,
        "info": frame[i + 2:] if (ctl & 0x01) == 0 else b"",
    }


def kind(ctl: int) -> str:
    if (ctl & 0x01) == 0:
        return f"I ns={(ctl >> 1) & 7} nr={(ctl >> 5) & 7}"
    if (ctl & 0x03) == 0x01:
        name = {0x01: "RR", 0x05: "RNR", 0x09: "REJ"}.get(ctl & 0x0F, "S?")
        return f"{name} nr={(ctl >> 5) & 7}"
    return {SABM: "SABM", UA: "UA", DISC: "DISC", DM: "DM", 0x87: "FRMR",
            0x03: "UI"}.get(ctl & ~PF, f"U 0x{ctl:02X}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--listen", required=True, help="host:port")
    ap.add_argument("--node", required=True, help="the node's callsign")
    ap.add_argument("--collide")
    ap.add_argument("--blackhole")
    ap.add_argument("--log", required=True)
    ap.add_argument("--seconds", type=float, default=600)
    a = ap.parse_args()
    host, port = a.listen.rsplit(":", 1)
    node = a.node.upper()
    collide = (a.collide or "").upper()
    hole = (a.blackhole or "").upper()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((host, int(port)))
    sock.settimeout(0.5)
    log = open(a.log, "a", buffering=1)
    t0 = time.time()

    def say(msg):
        log.write(f"{time.strftime('%H:%M:%S')} +{time.time() - t0:7.2f} {msg}\n")

    # per call: vr = next N(S) expected from the node, vs = our next N(S)
    st = {c: {"vr": 0, "vs": 0, "up": False, "sabm_sent": False}
          for c in (collide, hole) if c}

    def send(me, ctl, command, info=b"", pid=None, addr=None):
        sock.sendto(build(node, me, [], ctl, info, pid=pid, command=command), addr)
        say(f"TX {me}>{node} {kind(ctl)}{' P/F' if ctl & PF else ''}"
            f"{' ' + repr(info) if info else ''}")

    say(f"listening {a.listen}; node {node}; collide {collide or '-'}; "
        f"blackhole {hole or '-'}")
    while time.time() - t0 < a.seconds:
        try:
            data, addr = sock.recvfrom(2048)
        except socket.timeout:
            continue
        if len(data) < 17 or fcs(data[:-2]) != int.from_bytes(data[-2:], "little"):
            continue
        p = parse(data[:-2])
        if not p or p["dest"] not in st or p["src"] != node:
            continue
        me = p["dest"]
        s = st[me]
        ctl = p["ctl"]
        pf = ctl & PF
        say(f"RX {node}>{me} {kind(ctl)}{' P/F' if pf else ''}"
            f"{' ' + repr(p['info']) if p['info'] else ''}")

        if (ctl & ~PF) == SABM:
            if me == collide:
                if not s["sabm_sent"]:
                    s["sabm_sent"] = True
                    send(me, SABM | PF, True, addr=addr)
                # never UA the node's SABM: the collision is the test
                continue
            s.update(vr=0, vs=0, up=True)
            send(me, UA | pf, False, addr=addr)
        elif (ctl & ~PF) == UA and me == collide and s["sabm_sent"] and not s["up"]:
            s["up"] = True
            send(me, 0x00 | (s["vr"] << 5), True, b"00%!\r", pid=0xCE, addr=addr)
            s["vs"] = 1
        elif (ctl & ~PF) == DISC:
            s["up"] = False
            send(me, UA | pf, False, addr=addr)
        elif (ctl & 0x01) == 0:
            if ((ctl >> 1) & 7) == s["vr"]:
                s["vr"] = (s["vr"] + 1) % 8
            send(me, 0x01 | (s["vr"] << 5) | pf, False, addr=addr)
        elif (ctl & 0x03) == 0x01 and p["command"] and pf:
            send(me, 0x01 | (s["vr"] << 5) | PF, False, addr=addr)

    for me, s in st.items():
        if s["up"]:
            sock.sendto(build(node, me, [], DISC | PF, command=True), ("127.0.0.1", 10075))
    say("done")


if __name__ == "__main__":
    main()
