# Roadmap

**Current release: v2.12.0** (LinBPQ 6.0.26.1). What has shipped is in
[RELEASE_NOTES.md](RELEASE_NOTES.md).

The node is a correct FlexNet participant and, when configured to, a
router for everything it can carry, with per-link routing policy. The
next releases close the gap to the network-management side of the
dedicated routers: seeing what the routing is doing, managing links
without a restart, and settling the remaining interoperability
questions. Features are taken from the (X)Net 1.38 manual where (X)Net
documents them; section numbers below refer to that manual.

## Next: v2.13 — links and table sizes without rebuilding or restarting

| Item | What | Notes |
|---|---|---|
| **Add and remove FlexNet links at runtime** | Sysop commands to add, remove and list FlexNet neighbours and their options, on AXUDP and KISS ports, as (X)Net's `ro flexnet add/del/list` (§4.3.24.3). Removes the README limitation that a link change needs a restart | Changes LinBPQ's AXIP MAP table at runtime; must work on the Windows build too |
| **Configurable table sizes** | Directives for the maximum number of neighbours, destinations, transit circuits and local calls, today fixed at 8, 2000, 128 and 16 (README *Known limitations*), as (X)Net's `PA BOOT destin` (§4.3.14.1) | The 8-neighbour limit is the first a hub reaches. Arrays allocated once at start-up |

## Later — candidates, not scheduled

| Item | Why | Trigger |
|---|---|---|
| **`C` chooses NET/ROM or FlexNet by cost** | Today NET/ROM is tried first and FlexNet only after it fails, so a slow working NET/ROM path wins and a dead one costs the user the NET/ROM retry time | A defined conversion between NET/ROM quality and FlexNet link time |
| **Half-open link after our own restart** | A neighbour that kept its link up while the node restarted (seen with WAMPES) can stay connected on its side while the node has no link, until the neighbour gives up | A capture of what the neighbour sends meanwhile |
| **Per-hop acknowledgement** of forwarded sessions, as (X)Net does | Users through the node would no longer pay the whole path's round trip in every retry timer | Needs a capture of frame loss through an (X)Net path first |
| Verify NET/ROM L4 (CREQ) transit towards LinBPQ FlexNet peers | Implemented since v2.2 under `FLEXNETTRANSIT` (L4 envelopes addressed to a destination behind a FlexNet neighbour are forwarded at L2), but never exercised live: (X)Net and PC/Flexnet do not use it | A pair of LinBPQ nodes that route NET/ROM through a FlexNet hop |
| **INP3 RTT from a non-BPQ neighbour used as a printf format** (upstream `BPQINP3.c` `ProcessRTTMsg`: `Debugprintf(RTTMsg->SWVERSION)`) | The neighbour's RTT text is passed as the format string and is not NUL-terminated; a `%` in it or in leftover buffer bytes crashes the node. It killed BPQ32 IW2OHX-15 about once a day with (X)Net IW2OHX-14 as INP3 neighbour (fixed there 2026-12-19 by a DLL patch, see iw2ohx-bpq-ops `bpq32-inp3-patch/`). Not reachable today: no LinBPQ node runs INP3 with an (X)Net/XRouter neighbour. One-line fix: `Debugprintf("INP3 RTT from non-BPQ node: %.10s", RTTMsg->SWVERSION)`, also report upstream | **Before** INP3 is enabled on any LinBPQ node (-13, IR2UFV, -4) towards a non-BPQ neighbour, or when G8BPQ fixes it upstream |
| Built-in rotation of `/tmp/flexnet_axudp.log` | Debug builds grow the log without limit; logrotate `copytruncate` covers it on Linux (README *Build*), but Windows has no logrotate. Release builds never open the log, and the v2.11 route-event log reduces the need for debug builds | An operator who needs to run a debug build on Windows for long periods |

## Considered and not planned

(X)Net features reviewed for this roadmap and left out:

- `Find` (§4.1.4), `NRR` (§4.1.13), beacons, `crond`, `callchkd`: plain
  AX.25 or NET/ROM functions, already in LinBPQ or outside FlexNet.
- `statd` / `rstatd` link statistics over time (§5.1.15–16): better
  collected outside the node by sampling `FL`.
- `ro local` with NET/ROM and proxy entries (§4.3.24.4): LinBPQ has its
  own NODES and application handling; `FLEXNETEXTERNAL` covers the
  FlexNet side.
- Changing the SSID range at runtime (`ro flexnet param ssid`,
  §4.3.24.3.4): rarely changed; a restart is acceptable.

## Open protocol questions

Listed in [PROTOCOL_SPEC.md §14](PROTOCOL_SPEC.md#14-open-questions).
None of them blocks interoperation; the v2.11 capture session targets
§14.6.

## Done

### v2.12 — routing reset and connect fallback

Shipped in v2.12.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md):
`FLRESET` (init, keepalive and the whole table at once — (X)Net and
WAMPES were seen not to answer an init on a live link with one, PROTOCOL_SPEC
§5.3.9), `FLEXNETCFALLBACK` (a failed NET/ROM `C` is retried over
FlexNet; choosing by cost is under *Later*), and recovery from a SABM
collision on links the node opens itself.

### v2.11.2 — replies on a user's FlexNet connect

Shipped in v2.11.2; see [RELEASE_NOTES.md](RELEASE_NOTES.md): responses
the node builds from a received frame (UA to a DISC, DM, FRMR) keep the
node marked as repeated, so the neighbour relays them and the far end no
longer repeats its DISC until its retry limit. Found by a QA smoke run.

### v2.11 — routing visibility and the cost-0 withdrawal

Shipped in v2.11.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md): cost-`0`
records act as withdrawals (also closes the WAMPES item below), `D
<call> *`, `FLSTAT`, `FLOG`. A full QA campaign on this release is
still to run; it should include a check that no destination is withdrawn
on a cost-`0` record and then never offered again.

**Capture session on a live (X)Net node — done.** Results, now in
PROTOCOL_SPEC:

- the routing-reset frame is an ordinary init sent on the live session
  (§5.3.8); this node already answers it correctly;
- removing a link announces the lost destination with cost `0`, not
  `60000`, and no infinity follows; a remote loop can then keep the
  destination alive (§7.4) — hence the phantom fix above;
- (X)Net accepts exactly one option character per link (§13.1); `+`
  applies to routes as received;
- (X)Net opening a KISS link itself: not tested, no RF (X)Net neighbour
  available.

### v2.10.1 — WAMPES neighbours

Shipped in v2.10.1; see [RELEASE_NOTES.md](RELEASE_NOTES.md): a
neighbour that polls with PC/Flexnet's keepalive every few minutes
(WAMPES) gets each poll answered at once. WAMPES's cost-`0` route
withdrawals are handled since v2.11.

### v2.10 — external stations inside the node's own SSID range

Shipped in v2.10.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md):
`FLEXNETEXTERNAL` entries inside `FLEXNETSSIDRANGE` are covered by the
range record, and connects that peers address straight to an SSID of the
range are relayed to the station.

### v2.9 — (X)Net-style link overview

Shipped in v2.9.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md): `FL` opens
with a table laid out as (X)Net's `L`, listing NET/ROM, INP3 and FlexNet
links with their AX.25 statistics and link quality.

### v2.8 — external stations on the node's own base call

Shipped in v2.8.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md):
`FLEXNETEXTERNAL` accepts a station that shares the node's base call
when its SSID is outside the node's own SSID range. v2.8.2 adds the
`Q/T` column to `FL`: the node's own link time to each neighbour, in
(X)Net's unit.

### v2.7 — FLEXPROBE and parser health

Shipped in v2.7.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md):
`FLEXPROBE <call>` (a path query on demand, with a listing of the
outcomes) and a `Parser:` line in `FL` counting unknown and malformed
frames from neighbours.

### Windows build in production use

`win/` cross-compiles `LinBPQ.exe` with FlexNet; see
[win/README.md](win/README.md). Introduced in v2.6.0. Since 2026-10-08 a
Windows node has run on it continuously as a production node, through
every release up to v2.10.0, with FlexNet links over AXUDP and over KISS
on serial COM ports to (X)Net and LinBPQ neighbours. That is a longer
run than any Linux soak so far. It is started by hand on purpose: its
KISS COM ports go through a serial port splitter, which must be checked
running before LinBPQ starts, so an autostart is not wanted.

### v2.6.1 — routing-table fixes

A QA pass over a live mesh of three LinBPQ and three (X)Net nodes; see
[RELEASE_NOTES.md](RELEASE_NOTES.md). No new directives.

### v2.6 — routing between ports, external stations

Shipped in v2.6.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md). Verified
live on a node with an (X)Net neighbour on two RF KISS ports and FlexNet
neighbours on AXUDP, including an external station: connects and path
queries from every neighbour, through the node, across ports.

### v2.5 — FlexNet over KISS (RF) ports

Shipped in v2.5.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md) and the
README's *FlexNet on a KISS (RF) port*. Tested between two LinBPQ nodes
on a KISS link, and since v2.6.0 live with an (X)Net neighbour on two
RF channels (1200 and 9600 Bd; link times of a few seconds at 1200 Bd).
Whether (X)Net opens a KISS link itself is in the v2.11 capture session.

### v2.4 — per-link routing options

Shipped in v2.4.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md) and the
README's *Per-link routing options*. The two remaining interoperability
questions (withdraw or fall silent on an option change; more than one
option character) are in the v2.11 capture session.

Settled from a live (X)Net node's configuration and tables: (X)Net
applies `+` to routes **as received**, as this node does. A node with a
direct `+` link to a neighbour (link time 100 ms) routed to that
neighbour through another path at a cost of 2.8 s, and advertised that
path onward; the penalised link carried no destinations.

## Out of scope

- Replacing the dedicated FlexNet routers — (X)Net, PC/Flexnet,
  RMNC/Flexnet.
- A shared protocol library with the sibling `flexnetd` project.
