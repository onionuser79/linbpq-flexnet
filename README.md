# linbpq-flexnet v2.15.0

FlexNet routing for **LinBPQ**. A LinBPQ node gains a native FlexNet
(CE/CF) protocol stack alongside its NET/ROM stack, so it can peer with
(X)Net, PC/Flexnet and other FlexNet nodes, appear in their destination
tables, accept connections from the FlexNet network and route its own
users' connections into it.

Based on LinBPQ **6.0.26.8** by John Wiseman, G8BPQ. Licence: GPL v2, as
LinBPQ.

- **What's new:** [RELEASE_NOTES.md](RELEASE_NOTES.md)
- **What's next:** [ROADMAP.md](ROADMAP.md)
- **The protocol, for implementers:** [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md)

---

## Contents

1. [Features](#features)
2. [Compatibility](#compatibility)
3. [Installation](#installation)
4. [Configuration](#configuration)
5. [Parameter reference](#parameter-reference)
6. [Console commands](#console-commands)
7. [Operating notes](#operating-notes)
8. [Known limitations](#known-limitations)
9. [Repository layout](#repository-layout)

---

## Features

**Always on, once a link is flagged for FlexNet** — an AXUDP `MAP`
entry with the `F` flag, or a `FLEXNETLINK=` neighbour on a KISS port:

- FlexNet link protocol with each configured neighbour: init handshake,
  keepalive, link-time measurement, compact route exchange.
- The node's own callsign — optionally a range of its SSIDs, and other
  application callsigns it answers — advertised to the FlexNet network.
- Destination table learned from all FlexNet neighbours; the cheapest
  neighbour is used for each destination.
- Outbound: `C <call>` from the BPQ console reaches any FlexNet
  destination. The node's own callsign is kept in the digipeater chain,
  so remote stations see the connection coming from this node. A call
  that NET/ROM also knows goes the cheaper way, comparing the NET/ROM
  route with the FlexNet one (`FLEXNETCBYCOST`); a NET/ROM connect that
  fails is tried again over FlexNet (`FLEXNETCFALLBACK`).
- A routing reset on a live link on demand (`FLRESET`), as (X)Net's
  sysop can send one.
- Inbound: FlexNet users can connect to the node, to its applications,
  and to its advertised SSIDs.
- Hop-by-hop path discovery (CE types 6/7), with a persistent path
  cache.
- Link-quality probes on the NET/ROM-compatible layer (L3RTT).
- The node monitor decodes FlexNet frames: init, link time, keepalive,
  route request / end of routes, every route record (call, SSID range,
  cost), sequence frames and path requests/replies. Frames with any
  other protocol identifier the monitor does not decode show their PID
  and the start of the payload instead of nothing. `LISTEN <port> -P CE`
  shows only the FlexNet frames, as (X)Net's `monitor -p CE`.
- An opt-in listing on a public page of linbpq-flexnet nodes
  (`FLEXNETREGISTER`, off by default).
- PC/Flexnet compatibility: link-timing and route-exchange rules that
  PC/Flexnet requires to keep the link up.
- A link the node opens itself (`FLEXNETLINK=`) comes up at once when
  the neighbour's connect request crosses the node's own, instead of
  staying half-open until one side times out.

**Opt-in router behaviour** (all off by default):

- Re-advertising routes learned from neighbours (`FLEXNETTRANSIT`).
- Carrying other stations' sessions to multi-hop destinations by
  FlexNet L2 chain rewriting (`FLEXNETL2TRANSIT`).
- Relaying other nodes' path queries (`FLEXNETPATHFORWARD`).
- Routing between FlexNet neighbours on different ports, e.g. RF and
  AXUDP (`FLEXNETCROSSPORT`).
- Advertising plain AX.25 stations reached on a given port, such as a DX
  cluster, as destinations of the node (`FLEXNETEXTERNAL`).

This is a FlexNet participant that can also act as a router for the
routes it can carry. It is not a replacement for the dedicated FlexNet
routers — (X)Net, PC/Flexnet, RMNC/Flexnet.

## Compatibility

| Peer | Status |
|---|---|
| (X)Net 1.39 | Tested, AXUDP |
| PC/Flexnet (V4 family) | Tested, AXUDP |
| WAMPES | Link, keepalive, link time and path queries tested, AXUDP; route withdrawals not yet tested (see RELEASE_NOTES 2.10.1) |
| LinBPQ with linbpq-flexnet | Tested, AXUDP and KISS |
| RMNC/Flexnet | Not tested |
| Earlier (X)Net versions | Not tested |
| FlexNet over KISS (RF) ports | Tested between two LinBPQ nodes on a KISS link; not yet against an (X)Net or PC/Flexnet RF neighbour |

Host: Linux. Tested on Raspberry Pi OS / Debian (aarch64). The build is
LinBPQ's own; other LinBPQ platforms have not been tried, except
**Windows** (`LinBPQ.exe`), which builds with mingw-w64 from
[`win/`](win/README.md) — experimental: it starts with FlexNet
initialised but has not yet carried links to live peers.

---

## Installation

linbpq-flexnet is an **overlay**: it contains only the files that differ
from upstream LinBPQ. You copy them over a LinBPQ source tree of the
matching version and build as usual.

For Windows (`LinBPQ.exe`), see [`win/README.md`](win/README.md) instead.

### 1. Build dependencies

```bash
sudo apt update
sudo apt install -y git gcc make libconfig-dev zlib1g-dev \
    libpcap-dev libminiupnpc-dev libjansson-dev libpaho-mqtt-dev
```

`-lbacktrace` is linked as well; it ships with gcc.

### 2. Get LinBPQ and this overlay

```bash
git clone https://github.com/g8bpq/LinBPQ.git ~/linbpq-build
git clone https://github.com/onionuser79/linbpq-flexnet.git ~/linbpq-flexnet
```

Use the LinBPQ version named at the top of this file. The overlay
replaces whole upstream files, so a different upstream version may not
build or may lose upstream changes.

### 3. Overlay the files

```bash
cd ~/linbpq-build
for f in asmstrucs.h bpqaxip.c L2Code.c L4Code.c Cmd.c HTTPcode.c Moncode.c cMain.c makefile; do
    [ -f "$f.orig" ] || cp "$f" "$f.orig"          # keep the originals once
done
for f in FlexNetCode.c flexnet_l3.c flexnet_l3.h \
         asmstrucs.h bpqaxip.c L2Code.c L4Code.c Cmd.c HTTPcode.c Moncode.c cMain.c makefile; do
    cp ~/linbpq-flexnet/$f .
done
```

### 4. Build

```bash
make clean
make                                   # standard build
```

The binary is `./linbpq`. Three build flavours are available:

| Command | Console output |
|---|---|
| `make` | FlexNet informational messages on the console (session start, routes, neighbours) |
| `make EXTRA_CFLAGS=-DFLEXNET_PROD=1` | **Silent** — recommended for production. Only operator warnings are printed. |
| `make flexdebug` | Informational messages plus a per-frame protocol trace, also written to `/tmp/flexnet_axudp.log`. For troubleshooting. |

A debug build rotates `/tmp/flexnet_axudp.log` itself, on Linux and on
Windows: at 20 MB the file becomes `flexnet_axudp.log.1`, the previous `.1`
becomes `.2`, and so on; two old files are kept by default. Size and count are
set with [`FLEXNETLOGSIZE` and `FLEXNETLOGKEEP`](#debug-trace-rotation-flexnetlogsize-flexnetlogkeep).
Each file starts with a `LOG-OPEN` line carrying the date, which the
per-line `HH:MM:SS` stamps lack. A release build never opens the file.

Two build pitfalls:

- Pass the silent switch with **`EXTRA_CFLAGS`**. `make CFLAGS+=...` is
  overridden by the makefile targets and silently has no effect.
- **Run `make clean` when switching flavour.** Object files keep the
  flags they were built with, and `make` does not notice a flavour change.

To check which flavour a binary is:
`strings linbpq | grep -c 'FlexNet: '` — a silent build prints a
single-digit count (6 since v2.13.0), a standard or debug build far more
(101 on a v2.13.0 debug build).

### 5. Install

Stop LinBPQ, back up the old binary, copy, start:

```bash
sudo systemctl stop linbpq
sudo cp /usr/local/bin/linbpq /usr/local/bin/linbpq.bak.$(date +%Y%m%d)
sudo cp ~/linbpq-build/linbpq /usr/local/bin/linbpq
sudo systemctl start linbpq
```

Adapt the paths and service name to your installation. The running
binary must be stopped first — copying over it fails with
`Text file busy`.

Rollback: copy the `.bak` binary back and restart.

### 6. Verify

On the node console:

```
V
Version 6.0.26.8 (64 bit) and FlexNet v2.15.0
```

The `and FlexNet vX.Y.Z` suffix confirms the module is present. Then
`FL` should list each FlexNet neighbour as `CONNECTED` within a minute or
two of the link coming up.

LinBPQ itself logs `not recognised - Ignored` for each `FLEXNET...`
directive at start-up. That is expected: the FlexNet module reads those
lines itself.

---

## Configuration

All configuration is in `bpq32.cfg`. The FlexNet directives are read once
at start-up; restart the node after changing them. FlexNet links can also
be added, changed and removed while the node runs, with the sysop command
[`FLINK`](#flink--flexnet-links-at-runtime-sysop).

### Minimum: flag a neighbour as FlexNet

On an AXIP/AXUDP port, add `F` to the `MAP` entry of each FlexNet
neighbour:

```
MAP NODEB-2 192.0.2.10 UDP 10093 F
```

That is enough for the node to join the FlexNet network with its own
callsign.

Use `F` alone for a FlexNet neighbour. NET/ROM and FlexNet both use
PID `0xCF`; G8BPQ advises against combining `B` (NET/ROM broadcasts) and
`F` on the same `MAP` entry.

### FlexNet on a KISS (RF) port

A KISS port has no `MAP` table, so its FlexNet neighbours are declared in
the port's own block. `FLEXNET=YES` enables FlexNet on the port;
`FLEXNETLINK=` names one neighbour and can be repeated:

```
PORT
  PORTNUM=5
  ID=2m FlexNet
  TYPE=ASYNC
  PROTOCOL=KISS
  COMPORT=/dev/ttyUSB0
  SPEED=9600
  FRACK=7000
  RETRIES=10
  MAXFRAME=4
  PACLEN=236
  DIGIFLAG=1              ; needed if the node carries transit
  FLEXNET=YES
  FLEXNETLINK=NODEB-2
  FLEXNETLINK=NODEC F+    ; per-link options as on a MAP entry
ENDPORT
```

- The node keeps each declared link up itself: it connects from its node
  callsign when there is no link, starts the FlexNet handshake as soon as
  the link is up, and reconnects after it drops. A neighbour that does
  not answer is retried after 60 s, then 120 s, doubling to 15 minutes,
  so a station that is off the air does not hold the channel. The
  neighbour may equally connect first; both ends can be configured the
  same way.
- Only the stations named by `FLEXNETLINK=` are FlexNet neighbours.
  Every other station on the channel is an ordinary AX.25 user.
- The [per-link routing options](#per-link-routing-options) work as on
  a `MAP` entry, written after the callsign (`FLEXNETLINK=NODEC F+`).
  `F+` suits a slow RF link that should only be a fallback; `F>` keeps
  a link private.
- Accepted on KISS ports (`TYPE=ASYNC`, serial or TCP KISS, and
  `TYPE=I2C`). On an AXUDP port use the `MAP` flag instead. A
  `FLEXNETLINK=` on any other port, or on a port without `FLEXNET=YES`,
  is reported on the console at start-up and ignored.
- Stock LinBPQ does not know these two keywords and prints
  `not recognised - Ignored` for each at start-up. That is expected: the
  FlexNet module reads them itself.
- By default routes are not advertised from one port to another, so a
  node with RF and AXUDP neighbours keeps the two apart. To route
  between them, see [`FLEXNETCROSSPORT`](#flexnetcrossport-yesno).
- The route cost of a slow link counts: the node adds its measured link
  time to each neighbour when choosing where to send a connection, so a
  cheap-looking route behind a slow RF hop is not preferred over a fast
  path.

### Per-link routing options

A suffix on the `F` flag sets the routing policy of that one link. The
options are the ones (X)Net defines for its FlexNet links:

| Option | Effect |
|---|---|
| `F` | Unchanged: the neighbour and everything behind it are advertised |
| `F-` | The neighbour itself is not advertised; what is behind it is |
| `F!` | Only the neighbour is advertised, nothing behind it |
| `F>` | Neither — for private or internal links |
| `F=` | As `!`, and this neighbour is sent no destinations except the node's own |
| `F+` | Everything learned over this link costs 2000 more (about 200 s) — for Internet tunnels |
| `F)` | The link is left out of `FL` for users who are not sysop (display only) |

```
MAP NODEB-2  192.0.2.10    UDP 10093  F      ; full transit
MAP NODEC    198.51.100.7  UDP 10093  F+     ; Internet tunnel, penalised
MAP NODED-1  10.0.0.5      UDP 10093  F>)    ; private link, not advertised, not listed
```

Rules:

- Options can be combined (`F+)`, `F>)`); `F-!` is the same as `F>`.
- Options only **narrow** what `FLEXNETTRANSIT` allows. With
  `FLEXNETTRANSIT NO` nothing learned from a neighbour is advertised
  anyway, so only `+` (which still raises the cost in `D` and steers the
  node's own route choice) and `)` have an effect.
- A destination hidden on one link but also reachable over another is
  still advertised, at the cost of the other path.
- `+` applies to routes as they are received: `D` shows the penalised
  cost, the node prefers an unpenalised path when it has one, and
  neighbours are told the penalised cost. It is never added to a
  withdrawal.
- An unknown option is reported on the console at start-up and the link
  comes up with default policy.
- On a KISS port the options follow the callsign of a `FLEXNETLINK=`
  line instead (see [above](#flexnet-on-a-kiss-rf-port)).
- Options are read with the port configuration, i.e. at start-up on
  LinBPQ. `FLINK ADD` changes them while the node runs, and they take
  effect at once without dropping the link; narrowing a link withdraws
  what it had advertised instead of leaving it to age out.
- Options govern what the node **advertises**. Path queries and
  connects that arrive anyway are still answered and carried.

### Recommended port and node settings

These values are in use on production nodes and were chosen to fix
specific link-stability problems:

```
OnlyVer2point0=1          ; node section: AX.25 2.0 only. FlexNet peers do not
                          ; support 2.2; (X)Net answers an XID with FRMR+DISC.

PORT
  ID=AXUDP
  DRIVER=BPQAXIP
  FRACK=3000
  RETRIES=25              ; ~75 s of patience; a few retries drops slow peers
  RESPTIME=10             ; short ack delay; FlexNet peers retry within ~100 ms
  MAXFRAME=5
  PACLEN=236
  DIGIFLAG=1              ; needed if the node carries transit (see below)
  CONFIG
    UDP 10093
    MAP NODEB-2 192.0.2.10 UDP 10093 F
ENDPORT

PORT
  ID=Telnet
  DRIVER=TELNET
  CONFIG
    DisconnectOnClose=0   ; see below
    ...
ENDPORT
```

**`DisconnectOnClose=0` on the Telnet port is important.** With `1`,
LinBPQ pauses its main loop for one second whenever a telnet session
closes. For that second no AX.25 frame is acknowledged, which is longer
than an (X)Net peer's retry budget (~0.6 s), and the peer drops the
FlexNet link. Every monitoring script or user that telnets in then
causes a link reset.

### Choosing a role

| Role | Directives | The node advertises |
|---|---|---|
| **Participant** (default) | none beyond the `F` flag | itself only |
| **Neighbour relay** | `FLEXNETTRANSIT YES` + `DIGIFLAG=1` | itself and its direct FlexNet neighbours |
| **Router** | `FLEXNETTRANSIT YES`, `FLEXNETL2TRANSIT YES`, `FLEXNETPATHFORWARD YES` + `DIGIFLAG=1` | every destination it has learned |

A node advertises exactly what it can carry: without L2 forwarding it can
deliver only to its direct neighbours, so that is all it re-advertises.
Leave a node as a participant unless you intend it to carry other
stations' traffic.

Example router configuration:

```
FLEXNETSSIDRANGE 0-8
FLEXNETTRANSIT YES
FLEXNETL2TRANSIT YES
FLEXNETPATHFORWARD YES
FLEXNETLT3BYTE YES
```

Set each role directive explicitly, even to its default, so the node's
role can be read from its configuration.

---

## Parameter reference

All directives: one per line, keyword case-insensitive, value separated
by a space, `=` or `:`. Boolean values: `YES`/`NO`, `ON`/`OFF`, `1`/`0`,
`TRUE`/`FALSE`.

| Directive | Default | Summary |
|---|---|---|
| `FLEXNETSSIDRANGE lo-hi` | node SSID only | Advertise a range of SSIDs of the node callsign |
| `FLEXNETLOCAL call ...` | none | Advertise application callsigns on a different base call |
| `FLEXNETLOCALAPPS YES\|NO` | `NO` | Advertise every such application callsign automatically |
| `FLEXNETEXTERNAL call port` | none | Advertise a plain AX.25 station reached on `port` |
| `FLEXNETTRANSIT YES\|NO` | `NO` | Re-advertise routes learned from neighbours |
| `FLEXNETL2TRANSIT YES\|NO` | `NO` | Carry multi-hop sessions by L2 chain rewriting |
| `FLEXNETCROSSPORT YES\|NO` | `NO` | Route between FlexNet neighbours on different ports |
| `FLEXNETPATHFORWARD YES\|NO` | `NO` | Relay other nodes' path queries |
| `FLEXNETPCFQUIESCE YES\|NO` | `YES` | Follow PC/Flexnet's route-exchange rule |
| `FLEXNETLT3BYTE YES\|NO` | `NO` | Accept 3-byte link-time frames |
| `FLEXNETCFALLBACK YES\|NO` | `YES` | Retry a failed NET/ROM `C <call>` over FlexNet |
| `FLEXNETCBYCOST YES\|NO` | `YES` | `C <call>` for a call in both tables goes the cheaper way |
| `FLEXNETCHOPCOST n` | `10` | FlexNet cost (100 ms units) one NET/ROM hop counts as (0–6000) |
| `FLEXNETL2FRAMELEN n` | `272` | Longest whole I-frame (address field with digis + control + PID + info) the node sends; `0` = off (80–330) |
| `FLEXNETREGISTER YES\|NO` | `NO` | Send a daily report to the public list of linbpq-flexnet nodes |
| `FLEXNETREGISTERHOST host` | `gw.iw2ohx.net` | Where the report goes |
| `FLEXNETREGISTERINFO text` | none | A line of text for the list (up to 80 characters) |
| `FLEXNET=YES\|NO` | `NO` | In a KISS port block: FlexNet on this port |
| `FLEXNETLINK=call [F<opts>]` | none | In a KISS port block: a FlexNet neighbour on this port. In an AXUDP port block: keep the link to this `MAP … F` neighbour up |
| `FLEXNETMAXLINKS n` | `8` | FlexNet neighbours at once (1–64) |
| `FLEXNETMAXDESTS n` | `2000` | Destination table rows (100–20000) |
| `FLEXNETMAXROUTES n` | `256` | Destinations learned from, and advertised to, each neighbour (64 up to `FLEXNETMAXDESTS`) |
| `FLEXNETMAXCIRCUITS n` | `128` | Sessions carried through the node at once (16–2048) |
| `FLEXNETLOGSIZE n` | `20` | Debug builds: rotate the trace file at n MB (0 = never, up to 1024) |
| `FLEXNETLOGKEEP n` | `2` | Debug builds: rotated trace files kept (1–9) |

Port-level: the `F` flag on an AXUDP `MAP` entry, with optional
[per-link routing options](#per-link-routing-options); `FLEXNET=` and
`FLEXNETLINK=` in a KISS port's block; and `DIGIFLAG=1` for any node
with `FLEXNETTRANSIT YES`.

### `FLEXNET=YES|NO` (KISS port block)

Enables FlexNet on the KISS port whose `PORT` … `ENDPORT` block contains
it. Like every port keyword it is written `KEY=value`. Default `NO`. Without it, `FLEXNETLINK=` lines on that port are
ignored.

### `FLEXNETLINK=call [F<options>]` (KISS or AXUDP port block)

Declares one FlexNet neighbour on the port; repeat for more (up to 64 per
node, together with those added by `FLINK`). The node keeps the link to it up — see
[FlexNet on a KISS (RF) port](#flexnet-on-a-kiss-rf-port). The optional
second word takes the same options as the `F` flag of a `MAP` entry
(`F+`, `F>`, `F!)`, …); the leading `F` may be left out.

**On an AXUDP port** (v2.6) `FLEXNETLINK=` does not declare the
neighbour — its `MAP … F` entry does — but makes the node keep the link
to it up, exactly as on KISS. Use it between two linbpq-flexnet nodes:
on AXUDP each otherwise waits for the other to open the link, which
(X)Net and PC/Flexnet always do, so leave it off for them.

```
PORT
  PORTNUM=2
  DRIVER=BPQAXIP
  FLEXNETLINK=NODEB-2          ; before CONFIG: a port keyword
  CONFIG
    UDP 10093
    MAP NODEB-2 192.0.2.10 UDP 10093 F
ENDPORT
```

The neighbour needs an F-flagged `MAP` entry on the same port (else the
line is reported and ignored), `FLEXNET=YES` is not needed, and link
options belong on the `MAP` entry. Configure both ends the same way.

### `FLEXNETSSIDRANGE lo-hi`

```
NODECALL=NODEA
FLEXNETSSIDRANGE 0-8
APPLICATION 1,BBS,,NODEA-8,NODBBS,255
```

Advertises `NODEA 0-8` as one destination instead of the node SSID only,
and declares SSID 8 as the upper edge in the FlexNet handshake (peers
clamp the range to that value). Accepts `N-M`, `N M` or a single `N`;
0–15, `lo ≤ hi`.

The range only makes the SSIDs reachable. What answers them is LinBPQ's
own `APPLICATION` table: in the example `C NODEA-8` reaches the BBS,
`C NODEA` the node, and an SSID in the range with no application is
refused.

An SSID in the range may also be answered by **another station** the
node reaches on one of its ports: name it with
[`FLEXNETEXTERNAL`](#flexnetexternal-call-port). The network then still
sees one record, `NODEA 0-8`, and the node relays connects for that SSID
to the station and back. Every SSID in the range should be answered by
something — an application or an external — or connects to it fail.

Only advertise SSIDs this node owns. If other nodes use SSIDs of the
same base callsign, a range covering them would claim their callsigns.

### `FLEXNETLOCAL call [call ...]` and `FLEXNETLOCALAPPS YES`

For applications whose callsign has a **different base call** from the
node, which `FLEXNETSSIDRANGE` cannot express:

```
NODECALL=NODEA
BBS=1
APPLICATION 1,FBB,,BBSX,NODBBS,255
APPLICATION 3,DX,ATTACH 5 7300,DXCL-2,DXCLUS,255

FLEXNETLOCAL BBSX DXCL-2       ; explicit; several per line, line repeatable
; or
FLEXNETLOCALAPPS YES           ; every APPLICATION callsign outside NODECALL's base
```

- Each callsign is advertised as its own destination at cost 1, in the
  same frame as the node's own record.
- Up to **16** callsigns; base call at most 6 characters; SSID 0–15. The
  SSID must match the `APPLICATION` line exactly (`DXCL-2` is not
  `DXCL`). Both forms can be combined; duplicates are merged.
- Use the explicit form when the node binds application callsigns you do
  not want visible on the FlexNet network.
- **Only callsigns an `APPLICATION` answers are advertised.** Anything
  else is reported at start-up (also on a silent build) and skipped,
  because peers would install a route to it and every connect would fail.
  A callsign on the node's own base belongs in `FLEXNETSSIDRANGE`.
- Requires **`BBS=1`** — with `BBS=0` LinBPQ ignores application
  callsigns on inbound connects (the node warns). If the FlexNet port has
  **`PERMITTEDAPPLS`**, it must include each advertised application.
- A callsign advertised at cost 1 is claimed network-wide. Check it is not
  in use anywhere — FlexNet (`D <call>` on a peer) **and** NET/ROM
  (`NODES`) — before advertising it.
- Removing a callsign later is slow to take effect elsewhere: PC/Flexnet
  peers keep advertising their copy until their next full route exchange
  (up to about 90 minutes), and a copy can circulate among distant nodes
  at a rising cost until it reaches infinity. Choose callsigns you intend
  to keep.

`FL` lists each configured callsign and whether it is advertised:

```
FlexNet Local calls  echo-skips=0
  BBSX       advertised
  DXCL-2     advertised  [from APPLICATION]
  XYZZY      NOT advertised - no APPLICATION
  NODEA-3    NOT advertised - NODECALL base, use FLEXNETSSIDRANGE
```

### `FLEXNETEXTERNAL call port`

Advertises a station that does **not** run FlexNet — a DX cluster, a
BBS, any AX.25 station — as a destination of this node, reached directly
on `port`. It is the equivalent of a static link on a dedicated FlexNet
router: the station keeps its own callsign and needs no configuration.

```
FLEXNETTRANSIT YES
FLEXNETL2TRANSIT YES

PORT
  PORTNUM=2
  DRIVER=BPQAXIP
  DIGIFLAG=1
  CONFIG
    UDP 10093
    MAP DXCL-6 192.0.2.20 UDP 10093      ; plain AX.25 station, no F flag
ENDPORT

FLEXNETEXTERNAL DXCL-6 2       ; one station per line
```

- Advertised at cost 1 in the node's own record, like a
  [local call](#flexnetlocal-call-call--and-flexnetlocalapps-yes); a path
  query for it is answered `asker, this node, station`.
- Connects arriving through the network are forwarded to the station on
  `port` at L2 — nothing terminates at this node — and the replies are
  carried back, to whichever port the connect came from. This works even
  with `FLEXNETCROSSPORT NO`: the port is named explicitly.
- `C DXCL-6` from the node's own command line connects to it on `port`.
- Requires **`FLEXNETTRANSIT YES`** and **`FLEXNETL2TRANSIT YES`**, and
  `DIGIFLAG=1` on the ports frames arrive on. On an AXUDP port the
  station needs a `MAP` entry (without `F`).
- The port must exist. Anything the node cannot carry is reported at
  start-up (also on a silent build) and not advertised.
- The station may share the node's base call. **Outside** the range the
  node's own record carries (`FLEXNETSSIDRANGE`, or the node SSID alone)
  it gets a record of its own: node `NODEA-13` with
  `FLEXNETEXTERNAL NODEA-3 2` puts two records on the network,
  `NODEA 13-13` and `NODEA 3-3`, without claiming SSIDs 4–12, which may
  belong to other stations.
- **Inside** the range (v2.10) it is *covered*: no record of its own —
  the range record already carries it — but it is forwarded all the
  same. Node `NODEA-12` with `FLEXNETSSIDRANGE 6-12` and
  `FLEXNETEXTERNAL NODEA-11 2` advertises only `NODEA 6-12`; a connect
  to `NODEA-11` reaches the station on port 2. Peers address an SSID of
  a neighbour's range directly (`USER -> NODEA-11 via PEER`, no path
  query), so the node *relays*: it adds itself to the chain towards the
  station and removes itself again from the replies, which reach the
  peer exactly as if `NODEA-11` were the node. `FL` shows
  `covered by own SSID range` and a `Range relay:` counter line; `D`
  marks the call `(p2,range)`.
- The node call itself can never be an external (`NOT advertised -
  FLEXNETEXTERNAL names the node call`).
- Shares the 16-entry table with `FLEXNETLOCAL`; listed in both, a
  callsign is treated as external.
- The node cannot tell whether the station is on the air: while it is
  off, connects to it fail as they would for any unreachable station.

`FL` lists it with the local calls (`DXCL-6  advertised  [external,
port 2]`), and `D` marks it with its port (`DXCL-6(p2)`; a covered one
`NODEA-11(p2,range)`).

### `FLEXNETTRANSIT YES|NO`

Default `NO`. With `YES` the node re-advertises destinations learned
from its neighbours to its other neighbours, so FlexNet peers on either
side of it can see each other through it.

- Scope depends on `FLEXNETL2TRANSIT`: without it, only **direct
  neighbours** are re-advertised; with it, every learned destination.
- Re-advertisement is change-driven: a record is sent when the cost the
  node would advertise to a peer has moved by at least 10 % (and at
  least 100 ms) since that peer was last told. Direct neighbours are
  re-offered every 120 s.
- Paced per peer: 1 record frame every 5 s (burst 2) to PC/Flexnet, every
  2 s (burst 4) to (X)Net-like peers. Several records share each frame.
- Split horizon, withdrawal of routes lost with a neighbour, a 90 s
  hold-down on withdrawn routes, and detection of routes whose cost keeps
  climbing (count-to-infinity) are built in.
- **Requires `DIGIFLAG=1` on the FlexNet port.** For a destination one
  hop beyond this node, (X)Net sends a digipeated SABM and expects the
  node to repeat it. With digipeating off, the node advertises routes it
  then refuses to carry.

### `FLEXNETL2TRANSIT YES|NO`

Default `NO`. Requires `FLEXNETTRANSIT YES`. Enables FlexNet L2
forwarding: for a session passing through the node to a destination that
is not adjacent, the node appends its next hop to the digipeater chain
on the way out and removes it on the way back, which is how FlexNet
routers carry multi-hop sessions (see [PROTOCOL_SPEC.md §10](PROTOCOL_SPEC.md)).
It also widens re-advertisement to every learned destination, since the
node can now carry them.

This rewrites other stations' frames, which is why it is a separate
switch. Built-in limits: a callsign already in the chain is never added,
the chain never exceeds 8 digipeaters or the port's `PORTMAXDIGIS`, only
a hop the node itself added is ever removed, the next hop is pinned for
the life of each session, and a frame that loops back is dropped.

### `FLEXNETCROSSPORT YES|NO`

Default `NO`. With `YES`, a node with FlexNet neighbours on more than one
port — typically RF (KISS) and AXUDP — routes between them:

- routes learned on one port are offered to neighbours on the others;
- L2 forwarding sends a frame out of the port its next hop is on, and
  carries every reply back to the port the connect came from;
- a station on a FlexNet port that connects through the node by
  digipeating (`C DEST via NODEA`) is routed to `DEST` across the
  network, as on a dedicated FlexNet router.

Requires `FLEXNETTRANSIT YES` and `FLEXNETL2TRANSIT YES` (without them
it has no effect) and `DIGIFLAG=1` on every port involved; a port with
`DIGIFLAG=0` never sends frames across. Per-link options still apply —
a link marked `F>` stays private.

Turning it on changes what the node's neighbours learn, on both sides:
each now sees the other port's destinations through this node. With it
`NO`, a next hop on another port is declined rather than sent out of the
wrong port.

`FL` shows the state and the number of frames sent across ports
(`cross-port ON: frames=…`).

### `FLEXNETPATHFORWARD YES|NO`

Default `NO`. Requires `FLEXNETTRANSIT YES`. When a neighbour asks for
the path to a destination the node cannot complete itself, the node
inserts its next hop and passes the query on, instead of answering from
its own cache or not at all. Peers then see complete routes through the
node, including paths longer than a single answer could describe. Adds
the node's callsign to other stations' path queries and costs one frame
per hop.

### `FLEXNETPCFQUIESCE YES|NO`

Default `YES` — leave it on. After answering a PC/Flexnet neighbour's
full-table request (`3+`), the node sends that neighbour no further route
records until its next request. PC/Flexnet disconnects a link that sends
more than two record frames after that exchange; with this off, a link to
PC/Flexnet ends shortly after every full-table request (roughly every
75–90 minutes). Applies to PC/Flexnet neighbours only (identified by
their keepalive format). The cost: a PC/Flexnet neighbour's view of this
node refreshes once per request instead of continuously.

### `FLEXNETLT3BYTE YES|NO`

Default `NO`. With `YES`, a three-byte link-time frame (`"1n" CR`, a
single-digit value — what (X)Net sends on a fast link) is processed as a
link-time measurement instead of being ignored as a status frame. The
node then measures fast links correctly and answers those frames. The
default is kept for compatibility with existing deployments; `YES` is
recommended and is used on the production router configuration.

### `FLEXNETCFALLBACK YES|NO`

Default `YES`. `C <call>` looks the call up in LinBPQ's NET/ROM nodes
table before the FlexNet table, so a call in both is connected over
NET/ROM. If that connect fails (no answer after the NET/ROM retries,
`L4TIMEOUT` × `L4RETRIES`), the node tells the user and connects the
same call again over FlexNet, provided FlexNet has a route to it:

```
NODEAL:NODEA} Failure with DESTAL:DEST over NET/ROM - trying FlexNet
NODEAL:NODEA} Connected to DEST
```

Applies to a plain `C <call>` (with or without `S`) only: a NET/ROM-X
service connect (`C 12@DEST`) and a spy connect (`Z`) end with the usual
`Failure with` message, as does any call FlexNet does not route. With
`NO`, every failed NET/ROM connect ends with `Failure with`. To force
FlexNet without waiting for NET/ROM to fail, give the port and the
neighbour: `C 3 DEST V NODEB`.

With `FLEXNETCBYCOST YES` (the default) a call FlexNet reaches more
cheaply does not go over NET/ROM in the first place, so this fallback
only applies to calls whose NET/ROM route looked cheaper.

### `FLEXNETL2FRAMELEN n`

Default `272`. The longest whole AX.25 frame — address field with its
digipeaters, control byte, PID and info field, without the FCS — that
the node sends as an I-frame. A text (PID F0) frame that would be longer
is split in two before it is sent; the rest goes out as the next frame,
so the data and its order are unchanged. NET/ROM and FlexNet frames
(PID CF, CE) are never split.

Each digipeater adds 7 bytes to the address field, so the longest info
field is `n - 16 - 7 × digis`:

| Digis | Address field | Longest info at 272 |
|---|---|---|
| 0–2 | 14–28 | 256–242 (a `PACLEN 236` frame fits) |
| 3 | 35 | 235 |
| 8 | 70 | 200 |

Why 272: it is 14 address bytes + control + PID + 256 info, the longest
frame without digipeaters. Equipment sized for that corrupts the bytes
beyond it as soon as a FlexNet path adds digis to a full frame. It was
observed on a 9600 Bd RF link that every frame over 272 bytes arrived
with its last byte turned into NUL. `FL` shows the limit and
`split=` the number of frames split. `0` turns it off; values 1–79 are
raised to 80.

Only frames the node sends as one end of a connection are affected.
Frames it digipeats keep the length the sender gave them.

### `FLEXNETCBYCOST YES|NO` and `FLEXNETCHOPCOST n`

Default `YES`. When `C <call>` names a call that is in both LinBPQ's
NET/ROM nodes table and the FlexNet destination table, the node
compares the two routes and connects the cheaper way. With `NO`, NET/ROM
is always tried first, as before v2.14.

Both sides are put on the FlexNet scale, a round-trip time in units of
100 ms (the cost `D` shows):

| NET/ROM route the node would use | FlexNet-equivalent cost |
|---|---|
| INP3 route (has a trip time) | twice the INP3 trip time, so 250 ms one way = 5 |
| NET/ROM route (quality only) | estimated hops × `FLEXNETCHOPCOST` |

The route is the one NET/ROM would take: the active route if there is
one, otherwise the first INP3 route when `PREFERINP3` is on, otherwise
the best quality route. Hops are estimated from the quality: a route at
the first neighbour's own quality is one hop, and each further hop
multiplies the quality by 192/256 (the classic NET/ROM default link
quality). With the default `FLEXNETCHOPCOST 10`, a NET/ROM hop counts
as a 1-second FlexNet link:

| Neighbour quality | Route quality | Hops | Cost |
|---|---|---|---|
| 192 | 192 | 1 | 10 |
| 255 | 192 | 2 | 20 |
| 192 | 144 | 2 | 20 |
| 192 | 100 | 3 | 30 |

The FlexNet side is the destination's cost from this node, the same
value `D <call>` prints. FlexNet wins only when strictly cheaper: a tie
stays on NET/ROM. Lower `FLEXNETCHOPCOST` to favour NET/ROM, raise it to
favour FlexNet; `0` makes every quality-only NET/ROM route win.

Applies to a plain `C <call>` only. A NET/ROM alias (`C DESTAL`) and a
service connect (`C 12@DEST`) always use NET/ROM, since FlexNet has no
aliases or services; an explicit port (`C 3 DEST`) is a downlink connect
as before. A connect sent over FlexNet that fails is not retried over
NET/ROM.

### Node registry: `FLEXNETREGISTER`, `FLEXNETREGISTERHOST`, `FLEXNETREGISTERINFO`

Off by default. With `FLEXNETREGISTER YES` the node appears on the
public list of linbpq-flexnet nodes at
<https://gw.iw2ohx.net/flexnet/> (also as `nodes.json`). It sends one
small report 2 minutes after start-up, when the links are up, and then
once a day at an hour offset derived from its callsign.

The report is about the node only:

| Field | Source |
|---|---|
| callsign, alias | `NODECALL`, `NODEALIAS` |
| FlexNet and LinBPQ versions, OS | the build |
| links | number of connected FlexNet links, AXUDP and KISS |
| roles | `transit`, `l2transit`, `crossport` when switched on |
| destinations | finite rows in the `D` table |
| locator | LinBPQ's `LOCATOR`, only when it is a Maidenhead locator, cut to 6 characters; a `LAT,LON` value is never sent |
| info | `FLEXNETREGISTERINFO` |

No user callsigns, heard lists, traffic or neighbour callsigns are sent.
It is a plain HTTP POST on port 80 to
`http://<FLEXNETREGISTERHOST>/flexnet/register`, made in its own thread
so a slow or dead server never delays the node. A failed report prints
one console line (`FlexNet registry: report to … failed: …`) and is
tried again after 6 hours; a successful one prints nothing. When the
reply names a newer release, the console says so at most once a day
(`linbpq-flexnet 2.15.0 is available (this node runs v2.14.0)`); the
node never downloads anything.

`FLEXNETREGISTERHOST` lets a group run its own list (the service is in
`registry/`). `FLEXNETREGISTERINFO` is shown as written, up to 80
characters; non-ASCII characters are sent as `?`.

To leave the list, set `FLEXNETREGISTER NO`: the entry is greyed out
after 30 days without a report and deleted after 90. The page explains
how to be removed at once. A node with no Internet route (RF or
HAMNET only) cannot report.

### Table sizes: `FLEXNETMAXLINKS`, `FLEXNETMAXDESTS`, `FLEXNETMAXROUTES`, `FLEXNETMAXCIRCUITS`

```
FLEXNETMAXLINKS 16        ; FlexNet neighbours at once          (default 8)
FLEXNETMAXDESTS 5000      ; destination table rows              (default 2000)
FLEXNETMAXROUTES 1000     ; per neighbour, learned and advertised (default 256)
FLEXNETMAXCIRCUITS 512    ; sessions carried through the node   (default 128)
```

The node's tables are allocated once at start-up, at these sizes. Leave
them out to keep the defaults; raise one when `FLSTAT` shows the table
close to its `limit`. A hub with many neighbours reaches the link limit
first; a node whose neighbours each advertise a large network reaches
the per-neighbour limit (`FLEXNETMAXROUTES`) before the destination
table. When a table is full, new entries are dropped: a neighbour beyond
the link limit gets no FlexNet session, a destination beyond the
destination limit is not entered, and a full per-neighbour table drops
the new route (the advertised table also says so on the console).

- A value outside the range is clamped to it and a value that is not a
  number keeps the default; both are reported on the console at start-up,
  also on a silent build.
- `FLEXNETMAXROUTES` is never larger than `FLEXNETMAXDESTS`: a neighbour
  cannot offer more destinations than the node can hold.
- Memory grows with the sizes: about 250 bytes per destination row and
  100 bytes per neighbour and route (learned plus advertised). The
  defaults need about 0.7 MB; the maximum of every directive about
  140 MB (almost all of it 64 neighbours × 20000 routes), so raise only
  the table that is full. If the
  memory is not available, the node reports it and starts with the
  defaults.
- Local calls (`FLEXNETLOCAL`, `FLEXNETEXTERNAL`) stay limited to 16: they
  go out with the node's own record in one frame, and PC/Flexnet
  neighbours accept no more frames than that after a route exchange.
- The AXUDP driver's `MAP` table holds up to 128 entries per port; that
  limit is LinBPQ's.

### Debug trace rotation: `FLEXNETLOGSIZE`, `FLEXNETLOGKEEP`

```
FLEXNETLOGSIZE 50   ; rotate /tmp/flexnet_axudp.log at 50 MB  (default 20, 0 = never)
FLEXNETLOGKEEP 4    ; keep .1 to .4                           (default 2)
```

Only a debug build (`make flexdebug`) writes the trace. When the file
reaches `FLEXNETLOGSIZE` MB the node closes it, renames it to `.1` (the
older files move up one, the oldest is deleted) and starts a new one. The
largest disk use is therefore about `FLEXNETLOGSIZE × (FLEXNETLOGKEEP + 1)`
MB; where `/tmp` is a RAM disk, that is memory.

- Each file starts with `LOG-OPEN <date> <version> rotate=<MB>MB keep=<n>`
  and why it opened (`start`, `rotated`).
- If the rename fails (on Windows, another program holding the file open
  without sharing it), the node empties the file instead and writes
  `LOG-ROTATE-FAILED error=<code>`, so the size stays bounded.
- An external logrotate `copytruncate` rule keeps working, but it writes
  the same `.1`, `.2` names: use one or the other. To keep logrotate, set
  `FLEXNETLOGSIZE 0`.
- Out-of-range values are clamped and reported on the console, as for the
  table sizes.

### Compile-time switches

| Switch | Default | Effect |
|---|---|---|
| `FLEXNET_PROD` | 0 | 1 = silent console (see [Build](#4-build)) |
| `FLEXNET_DEBUG` | 0 | 1 = per-frame trace to console and `/tmp/flexnet_axudp.log`, size-rotated (the `flexdebug` target) |

---

## Console commands

### `D` — FlexNet destinations

```
D                all destinations
D NODEB-2        one destination, with its path if known
D NODEB-2 *      one destination, per neighbour: what each offers and what we told it
D NODE*          prefix match       D *EB   suffix     D *OD*  substring
D < NODEB-2      only destinations routed via this neighbour (base call matches any SSID)
D !              only destinations with a cached path     D ?   only without
D /COST          sort by cost        D /CALL   by callsign     D /AGE   freshest path first
D BBSX           for a FLEXNETLOCAL callsign: "local call of this node"
```

Modifiers combine. Output is three columns, (X)Net style:

```
NODEB  2-2      3!      NODEC  0-0     17!      DEST   0-0     42
```

The number is the cost as the neighbour offered it, which already
includes that neighbour's link time to this node. For a neighbour's own
entry it is the link's `Q/T`, the value `FL` shows for that link, as
(X)Net does.

`!` marks a destination whose full path is cached (from a path reply);
the detail view then shows the hop chain, as long as it starts at the
current next hop (otherwise the route line is built from the D table). The full listing ends with the
node's own local callsigns, if any: `FLEXNETLOCAL` / `FLEXNETEXTERNAL`
calls, and every `APPLICATION` call on the node's base call that the
`FLEXNETSSIDRANGE` record carries, shown as `BBSX-8(BBS,range)`.

`D <call> *` lists every FlexNet neighbour for one destination, in the
layout (X)Net uses for the same command, followed by more detail:

```
*** DEST  (0-8) T=19
    NODEB        19 * rx 19 2m05s       tx -
    NODEC       -22   rx -              tx 22 40s
    NODED      2001   rx 2001 3s        tx 22 40s
```

The number after the neighbour is (X)Net's column: positive is the cost
that neighbour offers (as received, with a `+` link penalty included),
negative is what this node last advertised to a neighbour that offers
nothing. `*` marks the neighbour currently used. `rx` is the neighbour's
offer and when it last changed or was repeated; `tx` is the cost this
node last sent that neighbour and when. A destination that two nodes
disagree about shows here from one end. Without `FLEXNETTRANSIT YES`
only the neighbour in use has an `rx` value, and `tx` stays `-`. Links
with the `)` option are left out for non-sysops.

### `FL` — FlexNet links

`FL` (also `FLEXLINKS`) shows the node's links to its neighbours: the
link overview only. `FL +` adds the state of its FlexNet routing below
it, as (X)Net's `L +` extends its `L`. A script that reads the FlexNet
link table or any later section must send `FL +`; builds before v2.9.0
ignore the `+` and always print the full output.

The sections of `FL +` appear in the order below. Only the link overview,
the FlexNet link table, `Sessions:` and `Parser:` are always present;
each other
section appears only when the feature behind it is configured. Every
counter in the output starts at `0` when the node starts, so compare
differences over time, not absolute values.

A neighbour whose link carries the `)` option
([per-link routing options](#per-link-routing-options)) is left out of
every section for a user who is not sysop.

```
FL +
Link to       dst  Q/T    rtt    tx connect   tx   rx   txq/rxq  rr+%  bit/s

 2:NODEC       96 Q 161   -/-     0  4d 17h  1.2M 880K  100/100   0.0     41
 4:NODED-15    18 I   1   1/-     0  4m 11s  6.7K 745   100/100  71.1    238
 2:NODEC      209 F   1   1/0     0  4d 17h  1.2M 880K  100/100   0.0     41
 3:NODEB-2      8 F   3   1/5     0  4d 17h   44K  24K   97/100   2.1      1
 5:NODEE          F   -   -/-     -  - - -     -    -     -/-     -.-      -

FlexNet Links:
Link         Port  Status     LT     Own   KA     Uptime      Routes
------------ ----  ---------  ------ ----- -----  ----------  ------
NODEB-2      3     CONNECTED  0.5s   1     2414   4d 17:14    8
NODEC        2     CONNECTED  0.0s   1     2156   4d 17:14    209

Sessions: started=2 closed=0 reaped=0 slot-moves=0
  20 16:29:43  NODEC      session started
  20 16:29:35  NODEB-2    session started
Parser: unknown=0 malformed=0

FlexNet Link options
  NODEB-2      F>+  no-neighbour no-transit +2000

FlexNet KISS links
  NODEB-2      port 5   F>+  up         opens=0

FlexNet Transit (FLEXNETTRANSIT YES)  rtt0-skips=12 rtt0-withdrawn=31
L2 forwarding ON: extended=0 contracted=0 declined=0
  circuits=0 repinned=0 looped=0 evicted=0
  cross-port off: frames=0
Path forwarding ON: forwarded=0 declined=0 replies-relayed=0
Peer         Family  Learned  Direct  Advert  Queued  Tokens
------------ ------  -------  ------  ------  ------  ------
NODEB-2      xnet        217       1       0       0    0.00
NODEC        xnet        209       1       0       0    4.00
```

#### Link overview

The first table, and all that `FL` prints, is laid out as the `L` command of (X)Net, column for
column, so the two can be read side by side. It has one row per protocol
on a link: a neighbour that runs NET/ROM and FlexNet over the same AX.25
link has a `Q` row and an `F` row, with the same AX.25 figures. `Q` and
`I` rows come first, then `F` rows, each group in port order.

Rows are listed for: every NET/ROM or INP3 neighbour whose AX.25 link is
connected; a NET/ROM or INP3 neighbour without a connected link, if a
`ROUTES` entry in the configuration names it or it is the first choice
for some destination; every FlexNet neighbour whose AX.25 link is
connected; and every `FLEXNETLINK=` neighbour that is not up. A row for
a link that is not connected shows `-` in the link columns. A `)` link
is hidden from a user who is not sysop, together with any NET/ROM or
INP3 row on the same link.

| Column | Meaning |
|---|---|
| `Link to` | The LinBPQ port and the neighbour's callsign. |
| `dst` | Destinations whose first-choice route is this neighbour. `F` rows: FlexNet destinations in the `D` table whose chosen next hop is this neighbour (the same figure as `Routes` below). `Q` and `I` rows: `NODES` entries whose best route, INP3 if the node has one and NET/ROM otherwise, is this neighbour. Each destination counts once, so a column adds up to the size of its table. |
| `Q/T` | The type letter, then its figure. `Q` = NET/ROM, with the neighbour's route quality. `I` = INP3 and `F` = FlexNet, with the link time in 100 ms ticks: the average of the two halves of `rtt`, rounded half up, `F` never below `1`; one half alone when the other is not known yet. |
| `rtt` | Link times in 100 ms ticks: this node's own smoothed measurement `/` the neighbour's own report. `I` rows: LinBPQ's INP3 smoothed round-trip time and the neighbour's. `F` rows: the `Own` and `LT` figures of the FlexNet table below. Since v2.9.1 this node reports its `Own` figure to (X)Net and LinBPQ neighbours, so their `rtt` shows it as the second half. `-` = not known yet; `-/-` on `Q` rows. |
| `tx` | Frames queued to send on the AX.25 link. |
| `connect` | Time since the AX.25 link was set up: `39m 59s`, `2h 24m`, `6d 08h`. |
| `tx`, `rx` | Payload bytes sent and received on the AX.25 link since it was set up: plain below 1000, then `K`, `M`, `G` in units of 1024. |
| `txq/rxq` | Link quality in percent. `txq`: I-frames sent once, as a share of all I-frame transmissions including repeats. `rxq`: I-frames received in sequence, as a share of all I-frames received, out-of-sequence and repeated ones included. Rounded down, so any loss shows below `100`. |
| `rr+%` | Polls (RR, RNR or REJ with the P bit set) as a percentage of all frames this node sent on the link. A high figure on a busy link means acknowledgements are being lost; on a quiet link it is the keepalive polling. |
| `bit/s` | Bytes sent plus received, times 8, divided by the connect time: the average since the link was set up. |

`tx`, `rx`, `txq/rxq`, `rr+%` and `bit/s` start from zero each time the
AX.25 link is set up.
`(no links)` means the table is empty. It lists at most 128 rows; a
longer list ends with `(first 128 links only)`.

#### FlexNet link table

One row per neighbour with a FlexNet session whose AX.25 link is
connected. A neighbour whose link is down has no row; with
`FLEXNETLINK=` neighbours, the KISS-links section shows those.
`(no active FlexNet links)` means there are none.

| Column | Meaning |
|---|---|
| `Link` | The neighbour's callsign. |
| `Port` | The LinBPQ port the link runs on. |
| `Status` | `CONNECTED`: handshake complete and this node's routes sent. `INIT`: handshake complete, routes not yet sent. `PENDING`: handshake not yet complete. |
| `LT` | The link time the **neighbour** reports in its link-time frames, converted from its 100 ms ticks to seconds: `0.Ns` below one second, whole seconds (rounded down) above. This is the neighbour's figure, not this node's measurement. Some neighbours report a fixed or zero value here. |
| `Own` | This node's **own** smoothed measurement of the link time to the neighbour: a whole number of 100 ms ticks, from `1` (100 ms or less) to `4095`. Each link-time round trip is folded in with a 3:1 average. It is the link-time term this node adds to the cost of every route it learns over that link. `-` until the first round trip completes. It is the first half of `rtt` in the link overview; the overview's `Q/T` averages it with the neighbour's report, as (X)Net does. Headed `Q/T` in v2.8.2. |
| `KA` | Keepalive frames received from the neighbour in this session. A count that stops growing on a `CONNECTED` link means the neighbour has stopped sending them. |
| `Uptime` | Time since this FlexNet session started: `HH:MM:SS`, or `Nd HH:MM` from one day on. It restarts from zero whenever the session is re-created. |
| `Routes` | Destinations in the `D` table whose chosen next hop is this neighbour and that are reachable. Each destination counts on exactly one row, so the column adds up to the reachable part of the `D` table. It is not the number of routes the neighbour sent; that is `Learned` in the peer table. |

#### `Sessions:` line and events

`started` counts FlexNet sessions created. `closed` counts sessions ended
because the AX.25 link went down. `reaped` counts sessions removed
because their link was gone or stayed in a non-connected state for more
than 5 s. `slot-moves` counts sessions carried over when LinBPQ moved the
neighbour to a new internal link slot without the link dropping. On a
healthy node `started` equals the number of neighbours plus their genuine
reconnects.

Below it, the last four of these events, newest first: day of month and
time, neighbour, and what happened. The event is `session started`,
`closed by L2`, `reaped: L2STATE=n` (the AX.25 state the link was stuck
in), `reaped: no LINK`, `LINK slot moved`, `peer re-INIT answered`
(the neighbour restarted its side of an established session and was
answered), `routing reset sent` (`FLRESET`) or `routing reset answered`
(the neighbour answered it with its own init).

#### `Parser:` line

Counts frames from neighbours that the node could not use. `unknown` is
a FlexNet frame of a type it does not recognise. `malformed` is one of a
known type (path query, path reply, link-time probe) that did not parse.
When either is non-zero, the most recent is shown with its time,
neighbour, frame family, first byte and length:

```
Parser: unknown=1 malformed=0  last: 16 08:13:28 NODEB-2 CE unknown byte0=0x38 len=12
```

Both should stay at `0`. A count that grows means a neighbour sends
something this version does not understand; a `flexdebug` build logs the
bytes of each such frame (`CE-UNKNOWN`, `PATH-REQ-DROP`, `PATH-REP-DROP`,
`L3RTT-DROP`).

#### `FlexNet Link options`

Present when any link has
[per-link routing options](#per-link-routing-options). One row per such
link: the neighbour, its option string as configured (`F` followed by
the options), and each option spelled out: `no-neighbour` (`-`, also
part of `>` and `=`), `no-transit` (`!`, also part of `>` and `=`),
`own-only` (`=`), `+2000` (`+`, the cost added to everything learned
over the link) and `hidden` (`)`).

#### `FlexNet KISS links`

Present when any `FLEXNETLINK=` neighbour is configured. One row per
neighbour, whether or not its link is up: callsign, port, option string,
state and `opens`, the number of times this node has opened the link.
The state is `up` (FlexNet running), `L2 up` (link up, FlexNet handshake
starting), `connecting`, `closing`, `down` (no link; reconnecting
shortly), `no answer` (the last attempt failed; waiting to retry) or
`unusable` (rejected at start-up — see the console).

#### `FlexNet Local calls`

Present when `FLEXNETLOCAL`, `FLEXNETEXTERNAL` or
`FLEXNETLOCALAPPS YES` is configured, or when an `APPLICATION` call sits
on the node's base call inside the `FLEXNETSSIDRANGE` range; see
[`FLEXNETLOCAL`](#flexnetlocal-call-call--and-flexnetlocalapps-yes) for
the row format and states. Such an application call is listed as
`NODEA-8    covered by own SSID range  [APPLICATION BBS]`: it needs no
directive, the node's own range record carries it and the node answers
it. `echo-skips` counts route records for one of
these calls that a neighbour sent back to this node; they are ignored,
since the node owns the call itself.

#### Transit section

Present with `FLEXNETTRANSIT YES`.

A route record with cost `0` means the neighbour has lost its route to
that destination (one record when it loses a neighbour, a whole batch
when the lost neighbour carried many destinations). `rtt0-withdrawn`
counts those taken as a withdrawal of that neighbour's offer: the
destination moves to the next-best neighbour, or becomes unreachable and
is withdrawn from the other neighbours. `rtt0-skips` counts cost-`0`
records for destinations this node did not hold, which are ignored.

The `L2 forwarding` lines are present with `FLEXNETL2TRANSIT YES`. They
count AX.25 frames this node routed as a FlexNet hop:

| Counter | Meaning |
|---|---|
| `extended` | Frames this node sent on with the next hop added to the digipeater list. |
| `contracted` | Returning frames from which this node removed the hop it had added. |
| `declined` | Frames left to plain digipeating: the destination is an adjacent neighbour (the usual case, so a large count is normal), is not in the `D` table, has no live session to its next hop, the next hop is already in the digipeater list, the list is full (8), the next hop is on another port without cross-port routing, or the circuit table is full. |
| `circuits` | Forwarded connections currently tracked. Unlike the other counters this is a current value, not a total. |
| `repinned` | Times a connection's next hop changed mid-connection because the route changed. |
| `looped` | Frames dropped because they had already passed through this node on the same connection. |
| `evicted` | Times the circuit table was full and an idle or closed connection's entry was reused. |
| `cross-port ON/off: frames` | Whether [cross-port routing](#flexnetcrossport-yesno) is in force, and the frames sent out of a different port from the one they arrived on. |

The `Path forwarding` line is present with `FLEXNETPATHFORWARD YES`.
`forwarded` counts path queries (the queries behind `D <call>` route
lines and `FLEXPROBE`) passed on towards the target, `declined` those
that could not be passed on, and `replies-relayed` the answers passed
back towards the station that asked.

The `Range relay` line is present when an external is covered by the
node's own range ([`FLEXNETEXTERNAL`](#flexnetexternal-call-port)).
`out` counts frames relayed to such a station, `back` its replies relayed
to the peer, `dropped` frames that could not be relayed (the digipeater
list is full, or already holds this node), and `circuits` the
connections currently tracked (idle ones expire after 30 minutes).

The peer table has one row per neighbour:

| Column | Meaning |
|---|---|
| `Peer` | The neighbour's callsign. |
| `Family` | `PCF` for a PC/Flexnet neighbour, `wampes` for a neighbour that sends PC/Flexnet's keepalive but only every few minutes (WAMPES), `xnet` for any other ((X)Net and others that behave like it). It decides the pacing used towards that neighbour. |
| `Learned` | Route records currently held as received from this neighbour. |
| `Direct` | Of those, the neighbour's own entry (normally `1`). |
| `Advert` | Destinations this node is tracking as advertised to this neighbour. |
| `Queued` | Of those, changes waiting to be sent. Should drain to `0`. |
| `Tokens` | Credit for sending route frames to this neighbour. Each frame costs one token. Credit refills by one every 2 s (`xnet`, up to 4) or 5 s (`PCF`, up to 2). `0.00` with `Queued` above zero means sending is being paced, not stuck. |

### `LOCALS` — local destinations

`LOCALS` (also `LO`, as (X)Net's `LOcals`) lists every destination this
node answers or forwards for itself, and how FlexNet and NET/ROM reach
each one:

```
Local destinations
Call       Alias   Service           FlexNet     NET/ROM
NODEA-4    NODEA   node              4-12        node
NODEA-8            BBS (appl 1)      range       -
NODEA-5    CHATA   CHAT (appl 3)     range       qual 200
BBSX               BBS2 (appl 4)     advertised  -
NODEA-6            DX (ext pt 2)     range       -
DXC-1              - (ext pt 2)      advertised  -
6 local destinations
```

| Column | Meaning |
|---|---|
| `Service` | the node command that reaches the destination: `node` for the node itself, the `APPLICATION` command that answers the call (with its number), or for a `FLEXNETEXTERNAL` station the command whose `APPLICATION` alias connects to it, then `(ext pt n)` = its port; `-` when no command does |
| `FlexNet` | node row: the SSID range of its own record. `range` = carried by that record (same base call, SSID inside the range); `advertised` = a record of its own (`FLEXNETLOCAL`, `FLEXNETLOCALAPPS`, `FLEXNETEXTERNAL` outside the range); `-` = not reachable by FlexNet |
| `NET/ROM` | `qual n` = the application is in this node's NODES broadcast (it has an alias and a quality on its `APPLICATION` line); `-` = not |

An `APPLICATION` without a callsign of its own is reached only from the
node prompt and is not listed.

### `FLSTAT` — FlexNet statistics

```
FlexNet statistics since 17 21:42:20 (02:10:05)
                   now   min   max  max at       limit
Destinations       127   120   131  17 22:05:40   2000
FlexNet links        2     1     2  17 21:44:00      8
Transit circuits     0     -     -  -              128
Tables: destination rows 129/2000, learned 127/256 (NODEB), advertised 1/256, local calls 0/16
Sessions: started=3 closed=0 reaped=1

Neighbour      Ups  Downs  State  Last up      Last down
NODEB            2      1  up     17 21:50:12  17 21:49:58
NODEC            1      0  up     17 21:42:31  -
```

Counts since the node started, sampled every 10 s: reachable
destinations, FlexNet links up, and active transit circuits (with
`FLEXNETL2TRANSIT YES`). `min` counts from the first non-zero sample, so
right after a start it includes the build-up while neighbours send their
tables; `-` means the value has never been above zero. `limit` is the
table size in force (see [Table sizes](#table-sizes-flexnetmaxlinks-flexnetmaxdests-flexnetmaxroutes-flexnetmaxcircuits)).
The `Tables` line shows how full the tables are: destination rows (reachable or not), and the largest per-neighbour
learned and advertised tables. The neighbour table counts how often each
neighbour's FlexNet session started and ended, by callsign. Links with
the `)` option are left out for non-sysops.

### `FLOG` — route-event log (sysop)

```
FLOG             the last 20 route events
FLOG 100         the last 100 (up to 512 are kept)
FLOG DEST        only events naming DEST (destination or neighbour; prefix match)
FLOG 50 NODEB    combined
```

```
FlexNet route events: 1406 since start, last 512 kept, matching DEST
17 21:04:16  DEST 2-2       unreachable (was via NODEB)
17 21:09:40  DEST 2-2       reachable via NODEB, cost 305
17 21:31:05  NODEB          link down
17 21:31:05  DEST 2-2       next hop NODEB -> NODEC, cost 2040
17 21:34:23  NODEB          link up
17 21:34:51  NODEB          full-table request (3+)
```

A ring in memory of the last 512 routing events, oldest first: a
destination becoming reachable or unreachable, its next hop changing, a
FlexNet link coming up or going down, and a full-table request (`3+`)
received, and a routing reset sent with `FLRESET`. A cost change on an
unchanged next hop is not an event. The log is empty after a restart and
needs no debug build. Sysop only.

### `FLRESET` — routing reset on a live link (sysop)

```
FLRESET NODEB        reset the FlexNet link to NODEB (SSID 0)
FLRESET NODEB-2      ...to NODEB-2
FLRESET NODEB 3      ...only on port 3, when NODEB is linked on more than one
```

```
Link to 3:NODEB reset.
```

Sends the neighbour a FlexNet routing reset — an init on the established
link, without disconnecting it — as (X)Net's sysop command for it does.
The node then sends a keepalive and its whole table at once, and starts
measuring the link time afresh. Routes learned from the neighbour are
kept, and the node's other neighbours are not told anything. Use it when
a neighbour's view of this node looks stale or incomplete.

What the neighbour does with the reset depends on its software: LinBPQ
with this module answers with its own init and its whole table; (X)Net
answers with a keepalive, a link-time frame and some route records;
WAMPES acknowledges it and nothing else. A PC/Flexnet neighbour restarts
its link measurement, so its cost for the link starts high and takes
minutes to settle — the command says so when the neighbour is
PC/Flexnet. A link that is not established is not reset; a second reset
within 30 s of the first is refused. Sysop only.

### `FLINK` — FlexNet links at runtime (sysop)

```
FLINK                                                   list the FlexNet links
FLINK ADD <port> <call> [F<opts>] [<host> <udp-port>] [KEEP]
FLINK DEL <port> <call>
```

Adds, changes and removes FlexNet neighbours while the node runs, as
(X)Net's `ro flexnet add/del/list` does, on AXUDP and KISS ports. Sysop
only. Nothing is saved: every change prints the `bpq32.cfg` line that
makes it permanent.

```
FLINK
Port Call       Type  Opts  Keep Source  State  Dst Address
   2 NODEB-2    AXUDP F     -    cfg     up     121 192.0.2.10:10093
   2 NODEC      AXUDP F+    yes  runtime setup    0 198.51.100.7:10093
   5 NODED-1    KISS  F!    yes  cfg     down     0 -
3 links. Links added or removed with FLINK are not saved to bpq32.cfg.
```

`Keep` = the node opens the link itself and reopens it after it drops
(`FLEXNETLINK=`; always on a KISS port). `Source` = from `bpq32.cfg` or
added by `FLINK`. `State` = `up` (FlexNet session established), `setup`
(session starting) or `down`. `Dst` = destinations currently routed via
the neighbour. `(unresolved)` after an address means the name has not
been resolved yet.

`DEL` closes the link before it forgets the station's address, so the
disconnect reaches the neighbour; the address of a link added with
`FLINK` is kept until the link has closed (at most three minutes), and an
`ADD` in the meantime brings the entry back.

**On an AXUDP port**, `ADD` creates a `MAP` entry with the `F` flag:

```
FLINK ADD 2 NODEC F+ 198.51.100.7 10093 KEEP
Link 2:NODEC added: F+, 198.51.100.7 UDP 10093, kept up from here.
Not saved. In bpq32.cfg, port 2: MAP NODEC 198.51.100.7 UDP 10093 F+
  and before CONFIG: FLEXNETLINK=NODEC
```

- The address is a host name or an IPv4/IPv6 address as on a `MAP`
  line, followed by the neighbour's UDP port. A numeric IPv4 address is
  used at once; a name is resolved within a few seconds.
- Without `KEEP` the node waits for the neighbour to open the link, as it
  does for a configured `MAP … F` entry; (X)Net and PC/Flexnet always do.
  With `KEEP` it opens the link itself; use it towards another LinBPQ or
  a WAMPES neighbour.
- If the station already has a `MAP` entry on the port, from
  `bpq32.cfg` or a plain AXIP one, `ADD` without an address just makes it
  a FlexNet link (or changes its options); with an address it also
  changes the address.

**On a KISS port**, `ADD` takes no address and the link is always kept
up, as with `FLEXNETLINK=`. If the port has no `FLEXNET=YES`, `ADD`
enables FlexNet on it.

**Options** are written as on a `MAP` entry (`F`, `F+`, `F>`, `F!)`, …,
see [Per-link routing options](#per-link-routing-options)). `ADD` on a
link that exists replaces its options; they take effect at once, without
dropping the link, and `D` shows the new costs immediately. `ADD`
without options sets the default policy (`F`).

**`DEL`** withdraws every route learned from the neighbour, closes the
link (a DISC; a link still being opened is abandoned) and removes it:

```
FLINK DEL 2 NODEC
Link 2:NODEC removed, link closed and its routes withdrawn.
Not saved: remove it from bpq32.cfg too.
```

A `MAP` entry that came from `bpq32.cfg` loses only its `F` flag and
stays, so the station is still reachable as a plain AXIP station; an
entry `FLINK` added goes entirely. After `DEL` the neighbour is an
ordinary AX.25 station to this node: if it reconnects, it is treated as
a user. Remove the link on the neighbour too, or it will keep trying.

### `FLEXPROBE` — path query on demand (sysop)

```
FLEXPROBE DEST       ask for DEST's path now
FLEXPROBE DEST-3     ...for one SSID inside DEST's range
FLEXPROBE            the outcome of the last 8 queries sent this way
```

Sysop only. The node normally learns paths in the background, one
destination a minute, and keeps each answer for 4 hours; `FLEXPROBE`
sends the query at once, whether or not a path is cached, through the
neighbour the `D` table uses for the destination. The answer arrives
after the command has returned, so the command says where the query
went and the listing shows what came back:

```
Target       Via          QSO    Age    Result
DEST         NODEB-2      9      64     answered in 3s
  route: NODEA NODEB-2 NODEC DEST
DEST-3       NODEB-2      10     48     no answer in 16s
```

`answered` updates the path `D DEST` shows. `loop, not cached` (the
chain passes through this node) and `wrong end, not cached` (it does not
end at the destination) show the chain as `chain:` and keep the old
path. `no answer` means nothing came back within 15 s. Without an SSID
the query names the lowest SSID of the destination's range. A query for
an SSID that no station uses can go unanswered while the lowest SSID is
answered, so start there. One query every 5 s; at most 8 path queries,
background ones included, are outstanding at a time. The listing works
on every build, including the silent one.

### `LISTEN <ports> -P <pid>` — monitor one protocol

LinBPQ's `LISTEN` (`LIS`) shows the frames heard on one or more ports.
`-P` followed by a protocol identifier in hex limits it to I and UI
frames with that PID, as (X)Net's `monitor -p`:

```
NODEAL:NODEA} LIS 2 -P CE
NODEAL:NODEA} Listening on port 2, PID CE only. Use CQ to send a beacon, LIS to disable
12:15:29 NODEA>NODEB <FlexNet> 1 route:
12:15:29 NODEA>NODEB <FlexNet> end of routes (3-)
12:15:31 NODEB>NODEA <FlexNet> 2 routes:
```

`CE` is FlexNet; others are `CF` (NET/ROM), `CC` (IP), `CD` (ARP) and
`F0` (plain AX.25). Supervisory and connect frames carry no PID and are
not shown with `-P`. `LIS` alone or `LIS OFF` stops listening and clears
the filter. The filter belongs to the session that set it; other
monitors are unaffected.

### `V` — version

Shows the LinBPQ version and the FlexNet module version.

---

## Operating notes

- **Allow a few minutes after a restart** before judging routing or
  transit. Neighbours' tables take time to converge; a connect attempted
  during convergence can follow a path that no longer exists.
- **A failed connect with no route line** in a peer's `D <call>` output
  usually means the path query died somewhere upstream, not that this
  node answered wrongly.
- **PC/Flexnet recycles AXIP links** on a fixed lifetime of about
  90 minutes (5445 s). The link re-establishes by itself and the node
  re-sends its routes; this is normal.
- **Test transit from the network, not only from the node.** Whether
  peers route through the node depends on its cost relative to their
  existing paths: the same configuration can carry nothing on one node
  and much of the network on another.
- **A direct connect to an application call ignores the `S` (stay)
  flag of its `APPLICATION` alias.** A station that connects straight to
  `NODEA-8` (an `APPLICATION 1,BBS,C 1 HOST 1 S,NODEA-8` line, for
  instance) never saw the node prompt, so when the application ends it is
  disconnected. A user who typed `BBS` at the node prompt still returns
  to it. Stock LinBPQ handed the direct caller the node prompt under the
  application's call instead.
- **Monitoring can cause what it measures.** Frequent telnet polling of a
  node without `DisconnectOnClose=0` causes link resets (see
  [Configuration](#recommended-port-and-node-settings)).

## Known limitations

- FlexNet over KISS has run live with an (X)Net neighbour on two RF
  channels (1200 and 9600 Bd); not yet with a PC/Flexnet neighbour on RF.
- Routing between ports (`FLEXNETCROSSPORT`, since v2.6): tested
  live between AXUDP and KISS ports with LinBPQ and (X)Net neighbours on
  either side; not yet with a PC/Flexnet neighbour on RF.
- Sessions are forwarded end to end; the node does not acknowledge
  frames per hop as (X)Net does, so users through it see the whole
  path's round-trip time.
- Up to 16 local callsigns (they share one frame with the node's own
  record); the other table sizes are set by the
  [`FLEXNETMAX…` directives](#table-sizes-flexnetmaxlinks-flexnetmaxdests-flexnetmaxroutes-flexnetmaxcircuits).
- `C <call>` compares a NET/ROM route known only by its quality with a
  FlexNet route through an estimate (hops × `FLEXNETCHOPCOST`), not a
  measurement. Use an explicit port and digipeater (`C 3 DEST V NODEB`)
  to force the FlexNet path, or `FLEXNETCBYCOST NO` for NET/ROM first.
- `LISTEN -P` filters the node-prompt `LISTEN` only; the BPQTermTCP and
  web monitors are unchanged.
- `FLINK` changes are not written to `bpq32.cfg`: a link added or
  removed at runtime returns to its configured state at the next
  restart. The other FlexNet directives are still read once at start-up.

---

## Repository layout

| File | Contents |
|---|---|
| `FlexNetCode.c` | The FlexNet implementation (new file) |
| `flexnet_l3.c`, `flexnet_l3.h` | NET/ROM L3 envelope builders/parsers used by the L3RTT layer (new files) |
| `L2Code.c` | Modified: PID `0xCE`/`0xCF` dispatch, FlexNet SABM acceptance, L2 forwarding and local-call hooks |
| `Cmd.c` | Modified: `D`, `FL`, `V`; FlexNet routing for `C`, cost comparison with NET/ROM; `LISTEN -P` |
| `bpqaxip.c` | Modified: `F` flag and per-link options on `MAP` entries; KISS neighbours share the same lookup |
| `HTTPcode.c` | Modified: web server no longer crashes on `/Node/PortStats` or `/Node/PortBeacons` without a port number (patch 0002) |
| `Moncode.c` | Modified: monitor decodes FlexNet (PID `0xCE`) frames and shows the PID and payload of any other undecoded PID; verbose IP decode (TTL/ID, TCP flags/seq/ack/window, UDP, ICMP, payload preview); frame PID for `LISTEN -P` |
| `cMain.c` | Modified: `LISTEN -P` filter (one check in `DoListenMonitor`) |
| `L4Code.c` | Modified: `FLEXNETCFALLBACK` hook when a NET/ROM connect fails |
| `registry/` | The service behind the public node list (`FLEXNETREGISTER`): FastAPI app, systemd unit, Apache snippet, tests |
| `asmstrucs.h` | Modified: FlexNet fields and declarations |
| `makefile` | Modified: FlexNet objects, `flexdebug` target |
| `patches/` | Stand-alone LinBPQ fixes, also for stock LinBPQ; the overlay already includes them (see `patches/README.md`) |
| `win/` | Windows build: cross-compiles `LinBPQ.exe` with mingw-w64 (see `win/README.md`) |
| `tools/unit/` | Unit tests (see `tools/unit/README.md`) |
| `tools/` | Capture and analysis scripts used during development |
| `research/` | Engineering archive: captures and analyses behind the implementation |
| `plans/` | Design plans for proposed features, not yet scheduled (e.g. `plans/node-registry/`) |
| `sync-and-build.sh` | Developer helper: copy the overlay to a remote build tree and build |

| Document | For |
|---|---|
| [README.md](README.md) | Installing and configuring |
| [RELEASE_NOTES.md](RELEASE_NOTES.md) | What changed in each release |
| [ROADMAP.md](ROADMAP.md) | Planned work |
| [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md) | The FlexNet protocol, for other implementers |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Building from source for development, tests, conventions |

Related: [`flexnetd`](https://github.com/onionuser79/flexnetd), a FlexNet
daemon for Linux AX.25 / URONode by the same author;
[`g8bpq/LinBPQ`](https://github.com/g8bpq/LinBPQ), upstream LinBPQ.
