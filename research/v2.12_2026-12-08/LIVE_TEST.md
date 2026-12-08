# v2.12.0-rc1 live tests — IR2UFV, 2026-12-08

Branch `v2.12`, rc1 commit `5d2b374` plus the FLRESET rework (init +
keepalive + table at once). IR2UFV = the test instance on gw
(`/home/bpq-ufv`, AXUDP port 2, flexdebug build). Times CET.

Harness: `tools/fake_l2_peer.py` on gw `127.0.0.1:10197`, two calls on one
UDP port, configured on IR2UFV for the test only and removed afterwards:

```
FLEXNETLINK=N0FAKE-7                      (AXUDP port block, keeper link)
MAP N0FAKE-7 127.0.0.1 UDP 10197 F>       collision peer
MAP N0FAKE-8 127.0.0.1 UDP 10197          NET/ROM blackhole
```

## 1. SABM collision (A/B)

The fake answers the keeper's first SABM with its own SABM (P), and after
the node's UA sends a FlexNet init `00%!\r` as I ns=0. It never UAs the
node's SABMs.

**A — v2.11.7** (`collision_A_v2.11.7.log`): the node UAs the colliding
SABM, ignores the init (no RR) and keeps sending SABM every 3 s for the
whole 128 s of the run (RETRIES=25 × FRACK 3 s, then the keeper reopens).
The link is half-open throughout: connected in the neighbour's view,
connecting in ours.

```
11:12:30 +11.75 RX IR2UFV>N0FAKE-7 SABM P/F
11:12:30 +11.75 TX N0FAKE-7>IR2UFV SABM P/F
11:12:30 +11.77 RX IR2UFV>N0FAKE-7 UA P/F
11:12:30 +11.77 TX N0FAKE-7>IR2UFV I ns=0 nr=0 b'00%!\r'
11:12:33 +14.80 RX IR2UFV>N0FAKE-7 SABM P/F     ... every 3 s to +137 s
```

**B — v2.12.0-rc1** (`collision_B_v2.12.0-rc1.log`): the colliding SABM
is taken as the connection; the init is acked and the FlexNet session
starts in the same 40 ms:

```
11:15:01 +11.39 RX IR2UFV>N0FAKE-7 SABM P/F
11:15:01 +11.39 TX N0FAKE-7>IR2UFV SABM P/F
11:15:01 +11.41 RX IR2UFV>N0FAKE-7 UA P/F
11:15:01 +11.41 TX N0FAKE-7>IR2UFV I ns=0 nr=0 b'00%!\r'
11:15:01 +11.42 RX IR2UFV>N0FAKE-7 I ns=0 nr=0 b'08%!\r'        init
11:15:01 +11.42 RX IR2UFV>N0FAKE-7 I ns=1 nr=0 P/F b'2   ...'    keepalive
11:15:01 +11.43 RX IR2UFV>N0FAKE-7 RR nr=1                        our init acked
11:15:01 +11.45 RX IR2UFV>N0FAKE-7 I ns=2 nr=1 b'3IR2UFV081 \r'  own record
11:15:01 +11.45 RX IR2UFV>N0FAKE-7 I ns=3 nr=1 P/F b'3-\r'
11:15:01 +11.50 RX IR2UFV>N0FAKE-7 I ns=4 nr=1 P/F b'6!    1IR2UFV N0FAKE-7 N0FAKE-7'
```

## 2. FLRESET

### First cut (wait for an answering init, table after it or after 30 s)

`FLRESET IW2OHX-14` at 11:16:15 → `Link to 2:IW2OHX-14 reset.` Debug
trace: our init went out; **(X)Net -14 sent no init back** — one route
record at once, then at 11:16:28 a keepalive and a 4-byte link-time
frame. Session event `routing reset unanswered` at 11:16:45. The link and
its 125-126 routes were unaffected; -14 `L` showed IR2UFV at Q/T 3,
rtt 0/5 (our wire LT back to 5 after the measurement restart).

`FLRESET IW2OHX-2` (WAMPES) at 11:17:39: WAMPES acked the I-frame at L2
(`RR`) and sent nothing else. WAMPES `flexnet link` stayed Connected.

Neither non-LinBPQ family answers a mid-session init with an init, so the
wait only delayed our table → reworked: init, keepalive and the whole
table at once (what (X)Net sent after its own reset on 2026-11-17).

### Reworked

`FLRESET IW2OHX-14` at 11:24:40:

```
11:24:40 FLRESET: routing reset sent to IW2OHX-14 on port 2
11:24:40 TX I pid=CE len=23     init
11:24:40 TX I pid=CE len=259    keepalive
11:24:40 TX I pid=CE len=30     own record
11:24:40 TX I pid=CE len=21     3-
11:24:40 RX -14 CE-COMPACT-BATCH entries=12 (of 126 held)
11:24:40 RX -14 Length=4        link time
11:24:40 RX -14 Length=242      keepalive
```

-14 answered our keepalive at once with its own keepalive and link time,
and sent 12 records — not its whole table. Recorded as PROTOCOL_SPEC
§5.3.9.

## 3. C fallback (FLEXNETCFALLBACK)

IR2UFV has NET/ROM off on AXUDP (`QUALITY=0`), so a NET/ROM path was
staged in memory: `ROUTES N0FAKE-8 2 200`, `NODE ADD TSTFB:IW2OHX-4 200
N0FAKE-8 2`, `L4TIMEOUT 15` (from 120, restored by the restart after the
test). N0FAKE-8 UAs the SABM and RRs every I-frame, never answers the
CREQ. IW2OHX-4 is reachable over FlexNet as `IW2OHX (4-12)` via -14.
Driver: telnet to IR2UFV, `C IW2OHX-4`.

Run 1 (11:20, ~1 min after an IR2UFV restart): stock
`Failure with TSTFB:IW2OHX-4` after 60 s, no fallback. Most likely the
FlexNet table did not yet hold `IW2OHX (4-12)` (`D IW2OHX-4` at 11:22,
just after the next restart, was empty); a decision line was added to the
debug trace.

Run 2 (11:23, after the restart with the trace line):

```
+  7.02 >>> C IW2OHX-4
+ 67.24 UFVBPQ:IR2UFV} Failure with TSTFB:IW2OHX-4 over NET/ROM - trying FlexNet
+ 67.29 UFVBPQ:IR2UFV} Connected to IW2OHX-4
+ 67.30 IW2OHX-4 - LinBPQ V6.0.26.1 + FlexNet v2.11.7 Bollate (MI) JN45NN
```

Trace (temporary line, since reworded to `CFALLBACK: NET/ROM connect
failed; enabled=… service=… spy=… user-waiting=… flexnet-port=…`):
`CFALLBACK-DBG: en=1 svc=-1 spy=0 xlink=1 route=2`. Four CREQs through N0FAKE-8 (I ns=0..3,
15 s apart), then the FlexNet connect 50 ms after the failure.

## Cleanup

N0FAKE lines removed from bpq32.cfg (backups `bpq32.cfg.bak-v212test-*`),
IR2UFV restarted on the final rc1 flexdebug build (sha256 `cc48b93c…`),
NODES/ROUTES clean, WAMPES `flexnet link delete/add ir2ufv`. v2.11.7
rollback: `/home/bpq-ufv/linbpq.pre-v2.12.0-rc1-20261208-111451`.

Not tested live: FLRESET towards a LinBPQ neighbour (answer recognition is
unit-tested via `flex_reset_state`; the v2.6.2 answer path is unchanged),
and a collision on a KISS link.
