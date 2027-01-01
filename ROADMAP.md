# Roadmap

**Current release: v2.15.1** (LinBPQ 6.0.26.8). What has shipped is in
[RELEASE_NOTES.md](RELEASE_NOTES.md).

The node is a correct FlexNet participant and, when configured to, a
router for everything it can carry, with per-link routing policy. 

## Next

Follow-ups of the v2.14 node registry, and the v2.15 cost change.

| Item | Why | Done when |
|---|---|---|
| **v2.15 cost soak** | v2.15 changed the costs the node advertises to match (X)Net. Released after a short live check on four nodes; a longer run should confirm no route flaps and that costs between two linbpq-flexnet nodes settle at the link times `FL` shows | A 24 h run with no link resets attributable to the change and `D` costs that agree with `FL` on both ends of each link |
| **v2.15.1 frame cap check on the far end** | `FLEXNETL2FRAMELEN` only shortens frames a node sends itself. On the link where a 273-byte frame lost its last byte, the long frames were the replies of the far-end node, which was not yet upgraded when v2.15.1 shipped | The far-end node runs v2.15.1, a reply over a 3-digi path arrives whole, and its `FL` shows `split=` above 0 |
| **Later first registry report** | The first report goes out 2 minutes after start-up, before slower neighbours have relinked (one (X)Net neighbour took about 3 minutes), so a freshly started node is listed with few links and destinations until its next daily report. Sending the first one after about 10 minutes would list it as it really runs | A restarted node's first report shows the same link and destination counts as `FL +` |
| **Registry phase 2 check** | The plan's done criterion for the node directive: the maintainer's nodes report daily for a week | A week of daily reports with no console errors and no `FL` link resets (from 2026-12-29) |
| **Registry phase 0 and phase 3 remainder** | Phase 0: a FlexNet tag in the version LinBPQ already sends to the UK packet map, so nodes that never opt in are still counted. Phase 3: invite the users known from GitHub issues | The map maintainer agrees to the tag; the invitations are sent |

## Later — candidates, not scheduled

| Item | Why | Trigger |
|---|---|---|
| **Half-open link after our own restart** | A neighbour that kept its link up while the node restarted (seen with WAMPES) can stay connected on its side while the node has no link, until the neighbour gives up | A capture of what the neighbour sends meanwhile |
| **Per-hop acknowledgement** of forwarded sessions, as (X)Net does | Users through the node would no longer pay the whole path's round trip in every retry timer | Needs a capture of frame loss through an (X)Net path first |
| **FlexNet link through a digipeater**, as (X)Net's `ro flexnet add [<opt>] <port> <call> [<viacall>]` (§4.3.24.3.1) | Peer with a FlexNet node that is not heard directly, e.g. an RF neighbour behind a plain digipeater; `MAP … F`, `FLEXNETLINK=` and `FLINK` take only a direct neighbour today, so `FLINK DEL` and `FLRESET` need the via as well | A neighbour that is reachable only through a digipeater |
| **Registry report retry after HTTP 429** | A refused report (429) is only logged and the next one goes out a day later; retrying after ~65 min would cover rate-limit races the server cannot see. The registry already accepts an in-hour report that carries a new version | A node seen missing from the list for a day after a 429 |
| **External station through a digipeater**, as (X)Net's `ro local add <port> <call> <viacall> d` (§4.3.24.4.1) | Advertise a BBS, cluster or weather station that the port does not hear directly; `FLEXNETEXTERNAL call port` is direct only. Reuses the via handling of the item above | The via link above, or a request for such a station |

## Considered and not planned

(X)Net features reviewed for this roadmap and left out:

- `Find` (§4.1.4), `NRR` (§4.1.13), beacons: plain AX.25 or NET/ROM
  functions, already in LinBPQ or outside FlexNet.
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

### v2.14 — C by cost, node registry, FlexNet-only monitor

Shipped in v2.14.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md):
`FLEXNETCBYCOST` (`C` compares the NET/ROM and FlexNet routes and takes
the cheaper; `FLEXNETCHOPCOST` converts NET/ROM quality to cost),
`FLEXNETREGISTER` (opt-in daily report to the public list at
gw.iw2ohx.net/flexnet/, phases 1 and 2 of
[plans/node-registry/](plans/node-registry/README.md)) and
`LISTEN <ports> -P <pid>`. Phase 3 of the registry plan is mostly done:
the list is linked from iw2ohx.net and this README, and the release was
announced with bulletins to BPQ.WW and AX25.WW. What is still open is
under [Next](#next).

### v2.13.1 — upstream rebase and debug trace rotation

Shipped in v2.13.1: rebase onto LinBPQ 6.0.26.8 (ARDOP Burst data fix,
telnet IAC parsing) and size rotation of the debug trace
(`FLEXNETLOGSIZE`, `FLEXNETLOGKEEP`).

### v2.13 — links and table sizes without rebuilding or restarting

Shipped in v2.13.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md): `FLINK`
adds, changes and removes FlexNet links at runtime on AXUDP and KISS
ports (not saved to `bpq32.cfg`), and `FLEXNETMAXLINKS`,
`FLEXNETMAXDESTS`, `FLEXNETMAXROUTES` and `FLEXNETMAXCIRCUITS` set the
table sizes. Local calls stay at 16: they share one frame with the
node's own record.

### v2.12 — routing reset and connect fallback

Shipped in v2.12.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md):
`FLRESET` (init, keepalive and the whole table at once — (X)Net and
WAMPES were seen not to answer an init on a live link with one, PROTOCOL_SPEC
§5.3.9), `FLEXNETCFALLBACK` (a failed NET/ROM `C` is retried over
FlexNet; choosing by cost followed in v2.14), and recovery from a SABM
collision on links the node opens itself.

### v2.11.2 — replies on a user's FlexNet connect

Shipped in v2.11.2; see [RELEASE_NOTES.md](RELEASE_NOTES.md): responses
the node builds from a received frame (UA to a DISC, DM, FRMR) keep the
node marked as repeated, so the neighbour relays them and the far end no
longer repeats its DISC until its retry limit. Found by a QA smoke run.

### v2.11 — routing visibility and the cost-0 withdrawal

Shipped in v2.11.0; see [RELEASE_NOTES.md](RELEASE_NOTES.md): cost-`0`
records act as withdrawals (also closes the WAMPES item below), `D
<call> *`, `FLSTAT`, `FLOG`. The 18-hour soak of v2.13.0 found no
destination withdrawn on a cost-`0` record and then never offered again:
every destination that briefly vanished came back, and the nodes held a
median 100 % of their (X)Net neighbour's destinations.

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
every release up to v2.14.0, with FlexNet links over AXUDP and over KISS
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
