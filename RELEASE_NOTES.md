# Release notes

Newest first. Each entry says what changed, what an operator needs to do
when upgrading, and whether anything changed on the wire. Directive and
command details are in [README.md](README.md); protocol details in
[PROTOCOL_SPEC.md](PROTOCOL_SPEC.md).

| Version | Date | LinBPQ base | Highlights |
|---|---|---|---|
| [2.15.1](#v2151--2027-01-01) | 2027-01-01 | 6.0.26.8 | I-frames on a long digi path stay within 272 bytes (`FLEXNETL2FRAMELEN`) |
| [2.15.0](#v2150--2026-12-31) | 2026-12-31 | 6.0.26.8 | Route costs priced as (X)Net prices them; `D` shows a neighbour's link `Q/T` and no stale route line |
| [2.14.1](#v2141--2026-12-30) | 2026-12-30 | 6.0.26.8 | A call without SSID means SSID 0 in `C` and `D`; next hops follow link-time changes |
| [2.14.0](#v2140--2026-12-29) | 2026-12-29 | 6.0.26.8 | `C` chooses NET/ROM or FlexNet by cost; opt-in public node list; `LISTEN -P CE` |
| [2.13.1](#v2131--2026-12-28) | 2026-12-28 | 6.0.26.8 | Upstream rebase (ARDOP Burst fix, telnet option parsing); debug trace rotates by size |
| [2.13.0](#v2130--2026-12-24) | 2026-12-24 | 6.0.26.7 | `FLINK`: FlexNet links added and removed at runtime; table sizes set in `bpq32.cfg` |
| [2.12.1](#v2121--2026-12-21) | 2026-12-21 | 6.0.26.7 | Split horizon lets a much cheaper route through; upstream rebase |
| [2.12.0](#v2120--2026-12-08) | 2026-12-08 | 6.0.26.1 | `FLRESET`, `C` falls back to FlexNet, SABM collision recovery |
| [2.12.0-rc1](#v2120-rc1--2026-12-08) | 2026-12-08 | 6.0.26.1 | `FLRESET`, `C` falls back to FlexNet, SABM collision recovery (release candidate) |
| [2.11.7](#v2117--2026-11-26) | 2026-11-26 | 6.0.26.1 | Monitor decodes FlexNet frames; undecoded PIDs no longer drop their payload |
| [2.11.6](#v2116--2026-11-25) | 2026-11-25 | 6.0.26.1 | Monitor decodes IP datagrams in full |
| [2.11.5](#v2115--2026-11-23) | 2026-11-23 | 6.0.26.1 | Web server: a malformed port-page request no longer crashes the node |
| [2.11.4](#v2114--2026-11-22) | 2026-11-22 | 6.0.26.1 | `LOCALS` names the node command of external stations |
| [2.11.3](#v2113--2026-11-22) | 2026-11-22 | 6.0.26.1 | `LOCALS` command; range application calls in `FL +` and `D`; direct application connects end with a disconnect |
| [2.11.2](#v2112--2026-11-21) | 2026-11-21 | 6.0.26.1 | Replies on a user's FlexNet connect keep the node marked as repeated |
| [2.11.2-rc1](#v2112-rc1--2026-11-21) | 2026-11-21 | 6.0.26.1 | Replies on a user's FlexNet connect keep the node marked as repeated (release candidate) |
| [2.11.1](#v2111--2026-11-18) | 2026-11-18 | 6.0.26.1 | Quieter console: no line per connect |
| [2.11.0](#v2110--2026-11-17) | 2026-11-17 | 6.0.26.1 | Cost-0 withdrawal, `D <call> *`, `FLSTAT`, `FLOG` |
| [2.10.1](#v2101--2026-11-17) | 2026-11-17 | 6.0.26.1 | WAMPES neighbours: polls answered at once |
| [2.10.1-rc1](#v2101-rc1--2026-11-17) | 2026-11-17 | 6.0.26.1 | WAMPES neighbours: polls answered at once (release candidate) |
| [2.10.0](#v2100--2026-11-15) | 2026-11-15 | 6.0.26.1 | External stations inside the node's own SSID range, range relay |
| [2.10.0-rc3](#v2100-rc3--2026-11-15) | 2026-11-15 | 6.0.26.1 | `D` route line no longer repeats the neighbour (release candidate) |
| [2.10.0-rc2](#v2100-rc2--2026-11-03) | 2026-11-03 | 6.0.26.1 | Range relay sends a single-digi leg (release candidate) |
| [2.10.0-rc1](#v2100-rc1--2026-11-03) | 2026-11-03 | 6.0.26.1 | External stations inside the node's own SSID range (release candidate) |
| [2.9.2](#v292--2026-10-25) | 2026-10-25 | 6.0.26.1 | `FL` overview starts on its own line |
| [2.9.1](#v291--2026-10-25) | 2026-10-25 | 6.0.26.1 | Link-time frames carry the node's own measurement |
| [2.9.0](#v290--2026-10-25) | 2026-10-25 | 6.0.26.1 | (X)Net-style link overview in `FL`, AX.25 link-quality counters |
| [2.8.2](#v282--2026-10-25) | 2026-10-25 | 6.0.26.1 | `Q/T` column in `FL` |
| [2.8.1](#v281--2026-10-20) | 2026-10-20 | 6.0.26.1 | Upstream rebase |
| [2.8.0](#v280--2026-10-16) | 2026-10-16 | 6.0.25.41 | `FLEXNETEXTERNAL` on the node's own base call |
| [2.7.0](#v270--2026-10-16) | 2026-10-16 | 6.0.25.41 | `FLEXPROBE` path query on demand; parser health in `FL` |
| [2.6.2](#v262--2026-10-12) | 2026-10-12 | 6.0.25.41 | A neighbour that re-establishes the link gets its init answered |
| [2.6.1](#v261--2026-10-11) | 2026-10-11 | 6.0.25.41 | Routing-table fixes from the v2.6.0 QA pass |
| [2.6.0](#v260--2026-10-08) | 2026-10-08 | 6.0.25.41 | Routing between ports, external stations, Windows build |
| [2.5.0](#v250--2026-10-04) | 2026-10-04 | 6.0.25.41 | FlexNet over KISS (RF) ports |
| [2.4.0](#v240--2026-10-02) | 2026-10-02 | 6.0.25.41 | Per-link routing options |
| [2.3.1](#v231--2026-10-02) | 2026-10-02 | 6.0.25.41 | AX.25 connects to aliased applications run the whole alias |
| [2.3.0](#v230--2026-09-28) | 2026-09-28 | 6.0.25.41 | Local application callsigns as FlexNet destinations |
| [2.2.4](#v224--2026-09-28) | 2026-09-28 | 6.0.25.41 | L2 forwarding hardened |
| [2.2.3](#v223--2026-09-28) | 2026-09-28 | 6.0.25.41 | Upstream rebase |
| [2.2.2](#v222--2026-09-22) | 2026-09-22 | 6.0.25.40 | PC/Flexnet link drops after full-table exchange fixed |
| [2.2.1](#v221--2026-09-21) | 2026-09-21 | 6.0.25.40 | Full-table answers, count-to-infinity guard, cost clamp |
| [2.2.0](#v220--2026-09-19) | 2026-09-19 | 6.0.25.40 | Opt-in router role; packed route frames |
| [2.1.x](#v21x--2026-05-16--2026-09-14) | 2026-05 → 09 | up to 6.0.25.40 | PC/Flexnet compatibility; upstream rebases |
| [2.0.0](#v200--2026-05-15) | 2026-05-15 | 6.0.25.x | First general release |
| [1.x](#v1x--2026-04-12--2026-05-15) | 2026-04 → 05 | 6.0.25.x | Development series |

---

## Unreleased

- **The debug trace rotates itself**, on Linux and on Windows:
  `/tmp/flexnet_axudp.log` becomes `.1` at `FLEXNETLOGSIZE` MB (default
  20, 0 = never) and `FLEXNETLOGKEEP` old files are kept (default 2).
  Each file starts with a dated `LOG-OPEN` line. Debug builds only; a
  release build still never opens the file.

**Upgrade:** a node that rotates the trace with logrotate should either
drop that rule or set `FLEXNETLOGSIZE 0`: both write `.1`, `.2`. No wire
change.

## v2.15.1 — 2027-01-01

**I-frames sent over a path of three or more digipeaters stay within
272 bytes.**

- **What was wrong.** A FlexNet connect that crosses several nodes
  carries the whole digipeater chain in every frame: 7 bytes per digi.
  With three digis the address field is 35 bytes, and a full `PACLEN
  236` frame is 273 bytes long. On a 9600 Bd RF link it was observed
  on the wire that every frame over 272 bytes arrived with its last
  byte turned into NUL, whichever node software sent it, with two
  different TNC models at the receiving end: one character lost per
  full frame (`6 WAMPES` read `6 WAM ES`). Frames of 272 bytes or less
  always arrived intact. 272 = 14 address bytes + control + PID + 256
  info, the longest frame without digipeaters, so equipment sized for
  that breaks as soon as a digi path is added to a full frame.
- **Now.** Before an I-frame is sent, a text (PID F0) frame whose whole
  length, address field included, would exceed `FLEXNETL2FRAMELEN`
  (default 272) is split in two, and the rest goes out as the next
  frame. The data and its order are unchanged. NET/ROM (CF) and FlexNet
  (CE) frames are never split. With up to two digis a 236-byte frame
  fits and nothing changes; with three the longest info field is 235,
  with eight 200. `FL` shows the limit and how many frames were split.
  `FLEXNETL2FRAMELEN 0` turns the limit off.

The frames affected are the ones the node **sends** as one end of a
connection. A node cannot shorten frames it only digipeats, so the
limit helps most when the node at the far end of a long path runs it
too.

Upgrade: drop-in, no configuration change. Wire: frames on a path of
three or more digis can be shorter than `PACLEN`; the format is
unchanged.

## v2.15.0 — 2026-12-31

**Route costs follow (X)Net: the link to the neighbour told is added
when advertising, and offers are compared as received.**

- **What was wrong.** The node advertised a route at the cost it
  learned plus its own link time to the neighbour it learned it from,
  and chose between neighbours the same way. Captures show that (X)Net
  advertises its own cost plus its link time to the neighbour it is
  sending to, and takes received costs as they are. Mixed with (X)Net
  the totals roughly balanced; between two linbpq-flexnet nodes the
  link joining them was counted by neither, so a destination behind a
  slow link between two such nodes looked as cheap as one behind a
  fast link — for example a node two hops away over a link with `Q/T`
  22 showed `T=2`.
- **Now.** A route is advertised at this node's cost for it plus this
  node's own round-trip time on the link to the neighbour being told
  (nothing is added until that link has been measured). Next hops are
  chosen by the offers as received (with the `+` penalty of the link
  they arrived on). A neighbour's own destination costs the link's
  `Q/T`, as `FL` shows it. `C` with `FLEXNETCBYCOST`, `D` and the
  next-hop choice all use this one value.

Also in this release (display):

- A neighbour's own destination row is entered at cost 1 when the
  link comes up, and `D <call>`, the `D <call> *` header and the `D`
  listing printed that 1 whatever the link was like, while `FL` showed
  a `Q/T` of 9 for the same link. They now show the link's `Q/T`, as
  (X)Net does, so `D` agrees with `FL` and with what neighbours further
  away receive. Rows learned from a neighbour are unchanged: their
  offer already includes the neighbour's link time to this node.
  `D /COST` sorts by the value shown.
- The `route:` line of `D <call>` could show a hop chain cached before
  the route moved to another neighbour — for example a neighbour shown
  at its direct link cost but routed through a third station, because
  the chain was learned while the direct link was still down. A cached
  chain is now shown only when it starts at the current next hop;
  otherwise the route line is built from the D table, as for a
  destination with no cached chain.

Upgrade: drop-in, no configuration change. **Wire: the costs this node
advertises change** (the format does not). Upgrade every linbpq-flexnet
node in a mesh together: a node on an older version still adds the
link a route came in on, so routes between an old and a new node are
priced by different rules until both run v2.15.0.

## v2.14.1 — 2026-12-30

**Routing fixes: a bare callsign is SSID 0, and the destination table
follows link-time changes.**

- **A call without SSID means SSID 0.** `C DEST`, `D DEST`, the cost
  `C` compares against NET/ROM, and L2 frames forwarded for `DEST`
  used the cheapest destination row of *any* SSID range for that call.
  Where a station advertises several ranges — for example `DEST 0-3`,
  `DEST 4-5` and an external `DEST 6-6` — `C DEST` was routed by the
  `6-6` row, and with `FLEXNETCBYCOST` that row's low cost could win
  against a working NET/ROM route, so the connect failed. Now a bare
  call is matched as SSID 0, the same as `C DEST-0`. `D DEST` still
  shows the cheapest row of any range when no row covers SSID 0; the
  header names the range shown.
- **Next hops follow link time.** A destination's next hop was chosen
  again only when a neighbour sent a new record for it, but the cost
  from here also includes our own link time to each neighbour, which
  changes all the time. A route that moved away from a direct neighbour
  while that link was slow stayed on the detour after the link had
  recovered, while the node advertised the cheaper direct cost to the
  detour neighbour. That neighbour could then route the destination
  back to us, and the two nodes sent its frames between them. Every
  30 s the node now re-chooses each reachable destination's next hop
  from the neighbours' current offers, with the same rule as before
  (cheapest from here, the current next hop keeps a tie). This pass
  never removes a route; withdrawals and lost links still do. Needs
  `FLEXNETTRANSIT YES`, like the rest of next-hop selection.

Upgrade: drop-in, no configuration change. Wire: no change in format;
route changes from link-time drift now reach `FLOG` and the forwarding
decision within 30 s.

## v2.14.0 — 2026-12-29

**`C` takes the cheaper of NET/ROM and FlexNet, nodes can list
themselves on a public page, and `LISTEN` can show FlexNet frames
only.**

- **`C` chooses by cost (`FLEXNETCBYCOST`, default `YES`).** A plain
  `C <call>` for a call in both the NET/ROM nodes table and the FlexNet
  destination table used to go over NET/ROM, falling back to FlexNet
  only after NET/ROM had retried out. Now both routes are put on the
  FlexNet scale (round-trip time, 100 ms units) and the cheaper one is
  used; a tie stays on NET/ROM. An INP3 route counts as twice its trip
  time; a quality-only NET/ROM route counts as its estimated hops ×
  `FLEXNETCHOPCOST` (default 10, one second per hop). Aliases, service
  connects and explicit ports are unchanged. See
  [README](README.md#flexnetcbycost-yesno-and-flexnetchopcost-n).
- **Node registry (`FLEXNETREGISTER`, default `NO`).** A node that opts
  in sends a small report about itself — callsign, alias, versions, OS,
  number of FlexNet links, roles, size of the destination table, and an
  optional Maidenhead locator and info line — 2 minutes after start-up
  and then once a day, and is listed at
  <https://gw.iw2ohx.net/flexnet/>. Nothing about users or traffic is
  sent. The report runs in its own thread; a failure prints one console
  line. `FLEXNETREGISTERHOST` and `FLEXNETREGISTERINFO` set the server
  and the text shown. The server is in `registry/`. See
  [README](README.md#node-registry-flexnetregister-flexnetregisterhost-flexnetregisterinfo).
- **`LISTEN <ports> -P <pid>`** shows only I and UI frames of one
  protocol, e.g. `LIS 2 -P CE` for FlexNet, as (X)Net's
  `monitor -p CE`. See [README](README.md#listen-ports--p-pid--monitor-one-protocol).

**Upgrade:** `cMain.c` joins the overlaid files: copy it with the
others (README step 3). `C` behaviour changes by default: set
`FLEXNETCBYCOST NO` to keep NET/ROM first. Nothing is reported unless
`FLEXNETREGISTER YES` is set.

**Wire:** no FlexNet change. With `FLEXNETREGISTER YES` the node makes
one HTTP request a day to the registry host.

## v2.13.1 — 2026-12-28

**Rebased onto LinBPQ 6.0.26.8; the debug trace file now rotates by
size.**

- **Rebased onto LinBPQ 6.0.26.8.** Upstream changes picked up: a fix
  for possible data corruption on ARDOP ports in ARDOP Burst mode (the
  driver no longer overwrites the two bytes after a received data block
  while it hands the block on), and a fix to telnet option (IAC)
  parsing on telnet sessions. None of the files this project modifies
  changed upstream.
- **Debug trace rotation** (debug builds only): `flexnet_axudp.log` is
  closed and renamed to `.1` when it reaches `FLEXNETLOGSIZE` MB
  (default 20, 0 = never), keeping `FLEXNETLOGKEEP` old files (default
  2). Each file starts with a dated `LOG-OPEN` line. On Linux an
  external `logrotate` rule for this file is no longer needed; remove
  it. See [README](README.md#debug-trace-rotation-flexnetlogsize-flexnetlogkeep).

**Upgrade:** no configuration change. Release (silent) builds write no
trace and are unaffected by the new directives.

**Wire:** no change.

## v2.13.0 — 2026-12-24

**FlexNet links can be added, changed and removed while the node runs,
and the table sizes are set in `bpq32.cfg`.**

- **`FLINK` (sysop)** lists the FlexNet links, adds one (`FLINK ADD
  <port> <call> [F<opts>] [<host> <udp-port>] [KEEP]`) and removes one
  (`FLINK DEL <port> <call>`), as (X)Net's `ro flexnet add/del/list`
  does, on AXUDP and KISS ports and on the Windows build. On an AXUDP
  port `ADD` creates or flags the station's `MAP` entry; `KEEP` makes
  the node open and hold the link itself, as `FLEXNETLINK=` does. `ADD`
  on an existing link changes its options at once without dropping the
  link. `DEL` withdraws what was learned from the neighbour, closes the
  link and removes it; a `MAP` entry from `bpq32.cfg` loses only its `F`
  flag. The station's address is kept until the link has closed, so the
  disconnect reaches it. Changes are not saved; each reply prints the `bpq32.cfg` line
  that makes it permanent.
- **Table sizes**: `FLEXNETMAXLINKS` (default 8), `FLEXNETMAXDESTS`
  (2000), `FLEXNETMAXROUTES` (256 per neighbour, learned and advertised)
  and `FLEXNETMAXCIRCUITS` (128). The tables are allocated once at
  start-up; `FLSTAT` shows the sizes in force as `limit`. Local calls
  stay at 16, because they share one frame with the node's own record.
- `FLEXNETLINK=` accepts up to 64 links per node (was 16).

**Upgrade:** no configuration change; without the new directives the
tables keep their former sizes. A silent build has one more operator
warning string (`strings linbpq | grep -c 'FlexNet: '` is now 6).

**Wire:** no change.

## v2.12.1 — 2026-12-21

**A neighbour gets our route when it is far cheaper than its own, and
rebased onto LinBPQ 6.0.26.7.**

- **Split horizon no longer blocks a much better route.** Until now the
  node never offered a destination to a neighbour that had itself ever
  reported that destination, so a neighbour that reached it only over an
  expensive backup link kept that cost while the node had a far cheaper
  one. Observed on a live network: a destination at cost 19 through a
  direct RF neighbour, while the hub neighbour stayed at about 2000 over
  its backup link and never heard the cheap route. The route is now
  offered when the node's cost is less than half of what the neighbour
  reported (a route that cheap cannot be the neighbour's own report
  coming back), or when the neighbour has withdrawn a destination the
  node had already offered it. Routes learned from a neighbour are still
  not echoed back to it at the neighbour's own cost.
- **Rebased onto LinBPQ 6.0.26.7.** Upstream changes picked up with the
  rebase include: INP3 no longer passes a non-BPQ neighbour's RTT
  version text as a format string (the crash listed on the roadmap since
  v2.12.0 is gone upstream), the web server bounds the URL it keeps for
  a session, and the makefile links `-lexecinfo` on FreeBSD. Upstream's
  new BBS session control is part of the mail server and not built into
  LinBPQ here. The `REBOOT` crash test is still removed from the
  overlay, so `REBOOT` reboots.

**Upgrade:** no configuration change.

**Wire:** no new frames. A neighbour may now receive route records for
destinations it previously never got from this node.

## v2.12.0 — 2026-12-08

**Routing reset on demand, `C` falls back to FlexNet, and a link left
half-open by a SABM collision comes up.** Same content as
[v2.12.0-rc1](#v2120-rc1--2026-12-08), which has the details; the
release candidate ran on a test node beside an (X)Net and a WAMPES
neighbour.

- `FLRESET <call>[-ssid] [<port>]` (sysop): FlexNet routing reset on a
  live link — init, keepalive and the node's whole table at once.
- `FLEXNETCFALLBACK` (default `YES`): a plain `C <call>` that fails over
  NET/ROM is connected again over FlexNet when FlexNet routes the call.
- A neighbour's SABM that crosses the node's own on a link the node
  opens (`FLEXNETLINK=`) is taken as the connection.

**Upgrade:** drop-in. `L4Code.c` joins the overlaid files: copy it with
the others.

**Wire:** as rc1 — an init on an established link only when the sysop
sends `FLRESET`, and the node's L2 answer to a crossing SABM.

---

## v2.12.0-rc1 — 2026-12-08

**Routing reset on demand, `C` falls back to FlexNet, and a link left
half-open by a SABM collision comes up.**

- **`FLRESET <call>[-ssid] [<port>]`** (sysop) sends a FlexNet routing
  reset on a live link: an init on the established session, as (X)Net's
  sysop command does, followed at once by a keepalive and the node's
  whole table; the node's link-time measurement for the neighbour starts
  afresh. Routes learned from the neighbour are kept. A LinBPQ
  neighbour's answering init is recognised and not answered back. Shown
  in `FL +` session events and in `FLOG`.
- **`FLEXNETCFALLBACK`** (new directive, default `YES`): a plain
  `C <call>` that went to NET/ROM and failed is connected again over
  FlexNet when FlexNet has a route to the call. The user sees
  `Failure with ALIAS:CALL over NET/ROM - trying FlexNet` and then the
  FlexNet connect. Service (`C 12@NODE`) and spy (`Z`) connects are not
  retried. The two paths are not yet compared by cost: NET/ROM is still
  tried first.
- **SABM collision.** When the node is opening a FlexNet link itself
  (`FLEXNETLINK=`) and the neighbour's SABM crosses its own, stock L2
  answered with UA but stayed in the connecting state, discarding the
  neighbour's frames until one side timed out (about 80 s with
  `FRACK=3000`, `RETRIES=25`). The neighbour's SABM is now taken as the
  connection. Only links the node opens with no user session waiting
  on them change; every other connect keeps stock behaviour.

**Upgrade:** drop-in. `L4Code.c` joins the overlaid files (one call in
`L4CONNECTFAILED`): copy it with the others.

**Wire:** `FLRESET` sends an init on an established link — only when the
sysop asks. The SABM-collision change alters the node's L2 answer to a
neighbour's SABM in that one case. Nothing else changes on the wire.

---

## v2.11.7 — 2026-11-26

**The monitor decodes FlexNet frames.**

- Upstream's monitor had no decoder for PID `0xCE`, and no fallback for
  any PID it does not know: such I and UI frames showed their AX.25
  header and nothing else. A FlexNet link's whole route exchange was
  invisible in the monitor.
- FlexNet frames now carry a ` <FlexNet>` summary after the header,
  by frame type ([PROTOCOL_SPEC.md](PROTOCOL_SPEC.md) §5):

  | Frame | Monitor text |
  |---|---|
  | Init | `init, max SSID 8` |
  | Link time | `link time 5` |
  | Keepalive | `keepalive (241 bytes)`; `, CR` when CR-terminated |
  | `3+` / `3-` | `route request (3+)` / `end of routes (3-)` |
  | Route records | `N routes:` (or `N routes withdrawn:`), then the records four per line: call, SSID or SSID range, cost; `inf` for infinity |
  | Sequence | `sequence <value>` |
  | Path request / reply | `path request hop 1 qso 12:` and the callsign chain on the next line; `trace` when the trace flag is set |
  | Anything else | its type byte and a payload preview |

  Example:

  ```
  NODEB>NODEA Port=2 <I C S4 R0> <FlexNet> 3 routes:
    NODEB  2         3  NODEC  0-8      17  DEST   0        42
  NODEA>NODEB Port=2 <I C S1 R5> <FlexNet> 1 route withdrawn:
    DEST   0       inf
  ```

- A frame whose records stop parsing shows `unparsed at byte N:` and a
  preview of the rest. Output per frame is capped (600 characters);
  a frame with more records than fit ends with `... N more`.
- Any other PID the monitor does not decode now shows ` pid=XX len N`
  and up to 64 bytes of the payload, printable ASCII only.
- Applies wherever the node's monitor text is used (console monitor,
  BPQTermTCP and other telnet monitor clients, MQTT). The AGW monitor
  feed (`AGWMoncode.c`) is unchanged.

**Upgrade:** drop-in. If you build from the overlay, copy `Moncode.c`
(README step 3 lists it).

**Wire:** none.

---

## v2.11.6 — 2026-11-25

**The monitor decodes IP datagrams in full.**

- Upstream printed one summary per IP frame: addresses, length, DF/MF,
  and TCP ports or ICMP echo. The monitor line now also carries the IP
  TTL and ID, and per protocol:
  - TCP: flags, sequence, acknowledgement (when ACK is set), window and
    payload size;
  - UDP: ports and payload size (upstream printed no UDP fields);
  - ICMP: type by name or number, code, and ID/sequence for echo;
  - any other protocol: its number and payload size.
- A second line shows up to 64 bytes of the payload carried in the
  frame, printable ASCII only, `...` when the datagram holds more.
- The upstream tokens keep their text and order, with `TTL:` and `ID:`
  inserted after `LEN:`. Example:

  ```
  44.0.0.1>44.0.0.2 LEN:236 TTL:63 ID:6315 TCP Src 23 Dest 34198 Flags:ACK,PSH Seq:3862091251 Ack:3632243213 Win:2048 Data:196
    Data: Welcome to NODEA...
  ```

- Every field is read only if the frame carries it, so a truncated
  datagram prints `(truncated)` or `(bad header ...)` instead of reading
  past the frame. Upstream passed the whole buffer length here.
- Applies wherever the node's monitor text is used: the console
  monitor, BPQTermTCP and other telnet monitor clients, and IP carried
  over NET/ROM. The AGW monitor feed (`AGWMoncode.c`) is unchanged.

**Upgrade:** drop-in. If you build from the overlay, copy `Moncode.c`
too (README step 3 lists it). Scripts that parse IP monitor lines by
position after `LEN:` must allow the new `TTL:` and `ID:` tokens.

**Wire:** none.

---

## v2.11.5 — 2026-11-23

**A malformed web request no longer crashes the node.**

- `GET /Node/PortStats` or `GET /Node/PortBeacons` without the port
  number (`?n`) made the node's web server call `atoi(NULL)`; the
  SIGSEGV took down the whole node, not just the HTTP thread. Anyone
  who can reach `HTTPPORT` could trigger it, without signing in. The
  pages now treat a missing number as port 0: `PortStats` answers
  `Invalid Port`, `PortBeacons` shows the same page as `?0`.
- The bug is in upstream LinBPQ 6.0.26.1. `HTTPcode.c` joins the
  overlay with only these two lines changed; the same fix for stock
  LinBPQ is [patches/0002-http-port-null](patches/0002-http-port-null/).

**Upgrade:** drop-in. If you build from the overlay, copy `HTTPcode.c`
too (README step 3 lists it).

**Wire:** none.

---

## v2.11.4 — 2026-11-22

**`LOCALS` names the node command of every destination.**

- A `FLEXNETEXTERNAL` row now shows the node command whose `APPLICATION`
  alias connects to the station (`DX (ext pt 2)` for
  `APPLICATION 7,DX,C 2 !DXC-1`), or `-` when no command does. The port
  is shortened to `ext pt n`.

**Upgrade:** drop-in.

**Wire:** none.

---

## v2.11.3 — 2026-11-22

**Local destinations are listed in full; a direct application connect ends
with a disconnect.**

- New command `LOCALS` (`LO`), as (X)Net's `LOcals`: the node, every
  `APPLICATION` with a call of its own and every `FLEXNETEXTERNAL`
  station, with the command or port that answers it and how FlexNet
  (`range` / `advertised` / `-`) and NET/ROM (`qual n` / `-`) reach it.
- `FL +` (`FlexNet Local calls`) and the end of `D` now also list the
  `APPLICATION` calls on the node's base call inside the
  `FLEXNETSSIDRANGE` range. They were reachable through the range record
  all along but appeared nowhere, so a node whose applications all live
  in its range looked as if it had no local calls.
- A station that connects at L2 straight to an application's call or
  alias no longer gets the `S` (stay) flag of that application's alias:
  when the application ends it is disconnected instead of being handed
  this node's prompt under the application's call. Users who start the
  application from the node prompt still return to it. Applies to every
  connect form that takes `S`, including `C port HOST n S`.

**Upgrade:** drop-in. A sysop who relied on direct callers landing at the
node prompt has no switch to restore it.

**Wire:** none.

---

## v2.11.2 — 2026-11-21

**Replies on a user's FlexNet connect keep the node marked as repeated.**
Promotes 2.11.2-rc1 unchanged; see that entry for the detail.

- Responses the node builds from a received frame on a user's FlexNet
  connect (the UA to the far end's DISC, a DM, an FRMR) now carry the
  node call as a repeated digipeater, like every other frame of the
  session. The neighbour relays them, and the far end no longer repeats
  its DISC until its retry limit.
- Verified on a live node: the far end's DISC gets one UA, sent as
  `USER -> DEST via NODEA* NODEB`, and no retries follow.

**Upgrade:** drop-in.

**Wire:** as rc1 — responses on user sessions carry `NODEA*` instead of
`NODEA` in first position.

---

## v2.11.2-rc1 — 2026-11-21

**Replies on a user's FlexNet connect keep the node marked as repeated.**

- A node user's FlexNet connect goes out as
  `USER -> DEST via NODEA* NODEB`. Frames of the session kept that
  shape, but responses the node builds from a received frame (the UA to
  the far end's DISC, a DM, an FRMR) went out as
  `USER -> DEST via NODEA NODEB`: the stock address reversal clears
  every repeated bit, and the node put its own mark back only for local
  application calls (`FLEXNETLOCAL`, own SSID range).
- The neighbour does not relay such a frame, so the far end never saw
  the UA: it repeated its DISC up to its retry limit (about 20 extra
  frames per teardown), and the node, no longer holding the session,
  digipeated each retry back. Data transfer was not affected.
- The node now marks its own call as repeated whenever it is the first
  digipeater of a frame the node sends, whatever the source call. Frames
  sent from the node call itself are left as built.

**Upgrade:** drop-in.

**Wire:** responses on user sessions carry `NODEA*` instead of `NODEA`
in first position; nothing else changes.

---

## v2.11.1 — 2026-11-18

**Quieter console.**

- Release builds printed a console line for every user connect routed
  through FlexNet (`FlexNet: routing C <call> via FlexNet port <n> ...`)
  and for every connect to an external station. On a busy node these
  flooded the console. Three similar lines did the same: every incoming
  connect accepted for FlexNet routing, every new forwarded L2 circuit,
  and every forwarded L3 frame. All five now appear only in a debug
  (`flexdebug`) build, like the rest of the per-frame trace. Link up/down,
  start-up, configuration messages and operator warnings are unchanged.
  The route a connect takes is still shown by `D <call>`, and routing
  changes by `FLOG`.

**Upgrade:** drop-in.

**Wire:** no change.

---

## v2.11.0 — 2026-11-17

**Routing visibility, and lost destinations no longer linger.**

- **A route record with cost `0` now withdraws the destination.** Captures
  show (X)Net, and WAMPES, announce a destination they have lost with
  cost `0` — one record when a neighbour goes away, a whole batch when the
  lost neighbour carried many destinations. Earlier releases skipped
  those records as a "refresh", so the destination stayed in the table,
  routed through a path that no longer existed, and was offered onward.
  Now the node moves it to the next-best neighbour, or marks it
  unreachable and withdraws it from its other neighbours. A cost-`0`
  record for a destination the node does not hold is still ignored. `FL +`
  counts both (`rtt0-withdrawn`, `rtt0-skips`).
- **`D <call> *`** — for one destination, one row per FlexNet neighbour:
  in (X)Net's own layout the cost that neighbour offers, or (negative)
  what this node last advertised to it; then the neighbour in use and
  both directions with their age. A disagreement between two nodes'
  tables shows from one end.
- **`FLSTAT`** — destinations, FlexNet links and transit circuits as
  now / min / max since start against the compiled limits, how full the
  fixed tables are, and how often each neighbour's FlexNet session came
  and went.
- **`FLOG [n] [call]`** (sysop) — the last 512 routing events in memory:
  destination reachable / unreachable / next hop changed, link up / down,
  full-table requests received. No debug build needed.

**Upgrade:** drop-in. Destinations that earlier releases kept after
their neighbour had lost them disappear on the first cost-`0` record.

**Wire:** no new frames. Received cost-`0` records now act as
withdrawals, so this node withdraws such destinations from its own
neighbours instead of keeping them advertised.

---

## v2.10.1 — 2026-11-17

**WAMPES neighbours: polls answered at once.** Promotes 2.10.1-rc1
unchanged; see that entry for the detail.

- A neighbour that sends PC/Flexnet's keepalive only every few minutes
  (WAMPES) is no longer treated as PC/Flexnet: each of its polls gets a
  link-time frame at once, with the node's own measurement, and `FL`
  shows its family as `wampes`.
- Verified on a live WAMPES link: polls answered in 25–29 ms, and
  WAMPES's cost for the link stays at its measured value instead of
  climbing by about 29 s every five minutes.

**Upgrade:** drop-in.

**Wire:** as rc1 — link-time frames to a slow-polling neighbour are sent
in reply to each of its keepalives.

---

## v2.10.1-rc1 — 2026-11-17

**WAMPES neighbours: every poll is answered at once.**

- WAMPES polls a FlexNet neighbour every 300 s with the same 201-byte
  keepalive PC/Flexnet sends, and times each poll against the next
  link-time (type 1) frame it receives. The node took it for PC/Flexnet
  and sent it a link-time frame at most every 320 s, so each poll waited
  about 29 s longer than the one before: WAMPES's cost for a loopback
  link rose from 5 to 187 in 17 minutes and kept rising.
- The node now tells the two apart by timing: a neighbour whose
  CR-terminated keepalives arrive 200 s or more apart is a slow poller.
  Its polls are answered immediately with the node's own measurement,
  the node keepalives it every 300 s, and none of the PC/Flexnet
  handling applies. PC/Flexnet keepalives every ~16 s and is unaffected;
  a neighbour that speeds up again is treated as PC/Flexnet again on its
  next keepalive.
- `FL`: the peer table's `Family` column shows `wampes` for such a
  neighbour.
- Not changed yet: WAMPES's published source withdraws a route with cost
  `0`, which this node still reads as a refresh marker, and reads this
  node's withdrawal cost (`60000`) as a very slow route. Both need a
  test with routes flowing through a WAMPES neighbour first.

**Upgrade:** drop-in.

**Wire:** link-time frames to a slow-polling neighbour are sent in reply
to each of its keepalives, without the 320 s spacing; nothing else
changes.

---

## v2.10.0 — 2026-11-15

**External stations inside the node's own SSID range.** Promotes
2.10.0-rc3; the release-candidate entries below give the detail.

- `FLEXNETSSIDRANGE` can now cover stations the node does not host itself.
  A `FLEXNETEXTERNAL` whose SSID lies inside the node's own range is
  *covered*: the range record advertises it, and connects to it are
  forwarded to the station's port (rc1).
- **Range relay.** Peers address an SSID of a neighbour's range directly,
  without a path query. The node relays such a connect to the covered
  station with a single-digipeater leg (`USER > CALL-n via NODECALL*`) and
  restores the caller's own digipeater chain on the replies (rc1, rc2).
- `FL`: state `covered by own SSID range` and a `Range relay:` counter
  line. `D`: covered externals are listed as `CALL(pN,range)`.
- `D <call>`: the route line no longer repeats a neighbour that is itself
  the destination (rc3).
- Do not point a covered external at a stock BPQ32 application host on a
  dedicated relay port; see the rc2 note.
- Upgrade note: a node that had an external inside its range (reported as
  refused before) starts forwarding it. Nothing else changes.
- Wire impact: none in the route exchange. L2: frames for a covered SSID
  are relayed as described.

---

## v2.10.0-rc3 — 2026-11-15

**`D <call>` no longer repeats the neighbour in the route line** (release candidate).

- When the destination is itself a direct neighbour, `D NODEB-14` printed
  `*** route: NODEA NODEB-14 NODEB-14`. The route line now compares stations by base
  call and SSID (`CALL` = `CALL-0`) instead of as strings, so it reads
  `*** route: NODEA NODEB-14`.
- A bare `D CALL` on a range row names the station the route ends at: a neighbour inside
  the range, otherwise `CALL-n` for a single-SSID row, otherwise the base call.
- Display only: connects already compared full AX.25 callsigns.
- Upgrade note: none.
- Wire impact: none.

---

## v2.10.0-rc2 — 2026-11-03

**The range relay sends the station a single-digi leg** (release candidate).

- Towards a covered external the relay now sends only `USER > CALL-n via NODECALL*`.
  The caller's own digipeater chain is kept in the relay circuit and put back, reversed
  and unrepeated, on the station's replies — so the caller still sees
  `CALL-n > USER via <its chain>`. rc1 appended the node to the full chain.
- A reply is rewritten only when the node is its single digipeater, on a circuit the
  relay opened. Up to eight upstream digipeaters fit.
- Note for operators: do not point a covered external at a **stock BPQ32** application
  host on a dedicated relay port. In field tests a stock BPQ32 (Windows, 6.0.25.38)
  crashed repeatedly about 150 s after start whenever such a port was configured
  (AXUDP with `DONTCHECKSOURCECALL`, or KISS over UDP), with or without relay traffic.
  Stations that answer plain AX.25 (a DX cluster, a shell behind a userspace AX.25
  stack) work.
- Upgrade note: none beyond rc1.
- Wire impact: the station-side leg of a relayed session carries one digipeater.

---

## v2.10.0-rc1 — 2026-11-03

**External stations inside the node's own SSID range** (release
candidate, not yet released).

- `FLEXNETSSIDRANGE` can now aggregate stations the node does not host
  itself. A `FLEXNETEXTERNAL` whose SSID lies inside the node's own range
  is *covered*: no record of its own goes out — the range record carries
  it — and connects to it are forwarded to the station's port. Before,
  such an entry was refused and the SSID was answered by nothing.
- Peers address an SSID of a neighbour's range directly, without a path
  query, so the node relays: it adds itself to the digipeater list
  towards the station and removes itself from the replies (PROTOCOL_SPEC
  §10.7). The station keeps its callsign; the peer sees the reply it
  expects. A connect that already names the node as a digipeater is
  forwarded as for any external.
- `FL`: new state `covered by own SSID range`, new `Range relay:` counter
  line. `D`: covered externals are listed as `CALL(pN,range)`.
- The node call itself is still refused as an external, now reported as
  `NOT advertised - FLEXNETEXTERNAL names the node call`.
- Upgrade note: a node that had an external inside its range (reported
  as refused) starts forwarding it. Nothing else changes.
- Wire impact: none in the route exchange. L2: frames for a covered
  SSID are relayed as described above.

---

## v2.9.2 — 2026-10-25

**`FL` overview starts on its own line.**

- The link overview's header line now follows a line break, as in
  (X)Net's `L`. Before, it was printed straight after the node prompt
  (`NODEA} Link to …`), which shifted the header out of line with the
  table rows.
- Upgrade note: none. Scripted readers match the table rows, not the
  header line.
- Wire impact: none.

---

## v2.9.1 — 2026-10-25

**Link-time frames carry the node's own measurement.**

- The link-time frames this node sends now carry its own smoothed link
  time to that neighbour (the `Own` column of `FL +`), not the constant
  `5`. (X)Net shows a FlexNet link's `Q/T` as the average of its own
  measurement and the neighbour's report, so the constant misstated the
  link to it: an RF link measured at 13 s was shown at about half that
  at the far end, and a fast AXUDP link at 3 instead of 1.
- PC/Flexnet neighbours still receive `5`: PC/Flexnet derives the timing
  of its own link measurement from this value. Every neighbour also
  receives `5` until the first link-time round trip has been measured.
- Wire change: the value of type-1 frames (PROTOCOL_SPEC §5.4.2). The
  frame format is unchanged. Expect neighbours' `Q/T` for this node to
  move towards this node's `Own`, and routes over slow links to cost
  their real link time at the far end.

---

## v2.9.0 — 2026-10-25

**(X)Net-style link overview in `FL`.**

- `FL` opens with a link table laid out as (X)Net's `L`, column for
  column: one row per protocol on a link, `Q` (NET/ROM), `I` (INP3) and
  `F` (FlexNet), with `dst`, `Q/T`, `rtt`, queued frames, connect time,
  bytes sent and received, `txq/rxq`, `rr+%` and `bit/s`. NET/ROM and
  INP3 neighbours appear in `FL` for the first time. See README `FL`.
- For `I` and `F` rows `Q/T` is the average of this node's link time and
  the neighbour's report, which is how (X)Net computes it: captures of
  (X)Net's `L` fit that on every INP3 and FlexNet link. The v2.8.2 `Q/T`
  column was this node's half only; it is still shown in the FlexNet
  link table, now headed `Own`.
- Two AX.25 counters per link feed `rxq` and `rr+%`: I-frames received
  out of sequence or repeated, and polls sent. They start from zero when
  the link is set up, like LinBPQ's own frame and byte counters.
- `FL` alone now prints only that overview; `FL +` prints it followed by
  everything `FL` printed before (FlexNet link table, sessions, parser,
  link options, KISS links, local calls, transit).
- Upgrade note: scripts that read the FlexNet link table or any later
  `FL` section must send `FL +`. It is safe against older builds, which
  ignore the `+`. The FlexNet link table keeps its row layout; its `Q/T`
  header cell is now `Own`.
- No wire change.

## v2.8.2 — 2026-10-25

**`Q/T` column in `FL`.**

- `FL` gains a `Q/T` column after `LT`: this node's own smoothed link
  time to each neighbour, in (X)Net's `Q/T` unit (100 ms ticks), or `-`
  until measured. Until now that value was used for route costs but
  never shown; `LT` shows the neighbour's report, not this node's
  measurement. See README `FL`.
- Upgrade note: scripts that parse `FL` link rows by position must allow
  the extra column.
- README: `FL` now has a field-by-field reference for every section of
  its output. `Routes` was described as the routes a neighbour sent; it
  is the number of destinations whose chosen next hop is that neighbour.
- No wire change.

## v2.8.1 — 2026-10-20

Rebased onto **LinBPQ 6.0.26.1**. No FlexNet change; wire format
unchanged.

Upstream changes picked up with the rebase include a bounded read of
the UI beacon file, the KISS port vector being set before the port is
opened, and a Hamlib `T VFOA n` PTT form in rig control.

The two upstream defects handled since v2.1.41 remain handled in the
overlay. The `REBOOT` command's crash test is now a division by zero
rather than a null dereference; it is still removed, so `REBOOT`
reboots. The AXIP receive-error messages still pass an uninitialised
buffer as the format string upstream and are still fixed here.

## v2.8.0 — 2026-10-16

**`FLEXNETEXTERNAL` on the node's own base call.**

- A `FLEXNETEXTERNAL` station may now share the node's base call when
  its SSID is outside the node's own SSID range: node `NODEA-13` can
  advertise `NODEA-3`, a plain AX.25 station on another port, as a
  destination of its own. Until now every callsign on the node's base
  was refused as `FLEXNETSSIDRANGE`'s job, and the range, being one
  contiguous `lo-hi`, could only reach SSID 3 by also claiming 4–12.
  See README `FLEXNETEXTERNAL`.
- An external inside the own range (the node call itself included) is
  refused with a new `FL` reason, `NOT advertised - FLEXNETEXTERNAL
  inside our own SSID range`. `FLEXNETLOCAL` calls on the node's base
  are refused as before.

**Upgrade:** drop-in; a configuration that worked before behaves the
same.

**Wire:** a node using it sends two disjoint records of its base call in
its own frame (`NODEA 13-13`, `NODEA 3-3`), as PROTOCOL_SPEC §7.6.2
allows.

---

## v2.7.0 — 2026-10-16

**`FLEXPROBE`: a path query on demand; parser health in `FL`.**

- New sysop command `FLEXPROBE <call>[-ssid]` sends a path query for a
  destination now instead of waiting for the background cycle, cached
  path or not. `FLEXPROBE` alone lists the outcome of the last eight —
  answered (with the route), loop or wrong end (not cached), or no
  answer — so a silent production build shows them too. See README
  *Console commands*.

- `FL` gains a `Parser:` line: frames from neighbours the node could not
  classify (`unknown`) or parse (`malformed`) since start, with the most
  recent one. Both should stay at 0. See README *`FL` — FlexNet links*.

**Upgrade:** drop-in, nothing to configure.

**Wire:** no change — the query is the same
type-6 frame the background cycle sends. `FL` output gains one line
below `Sessions:`; the link table above it is unchanged.

---

## v2.6.2 — 2026-10-12

**A neighbour that re-establishes the link gets its init answered.**

- **Routes from a neighbour no longer stop after it re-connects the
  link.** When a neighbour re-established an AX.25 link that the node
  still held (a fresh SABM after a short stall on the link), it started a
  new FlexNet session and sent its init, but the node saw the same session
  continuing and did not reply. An (X)Net neighbour then repeated its init
  every ~190 s and sent no keepalives and no route records for as long as
  the link stayed up — hours to days: the routes learned from it froze at
  their last values and its link time drifted. The node now answers an
  init on an established session with its own init and a keepalive and
  re-sends its whole table. It does not answer if it sent an init in the
  last 60 s, so two LinBPQ nodes do not answer each other's answer.
- `FL` shows the event as `peer re-INIT answered` in the session history.

**Upgrade:** drop-in.

**Wire:** an init (and keepalive) is now also sent in reply to a
neighbour's init on an established session (PROTOCOL_SPEC §5.3.7).
Nothing else changes.

---

## v2.6.1 — 2026-10-11

**Routing-table fixes from the v2.6.0 QA pass.** No new directives.

- **Stable routes are no longer withdrawn every hour.** A learned route
  used to be dropped after an hour without being mentioned, and its
  withdrawal sent to every other neighbour. (X)Net mentions a route only
  when its cost changes, so this hit every stable route: neighbours that
  learned through the node lost destinations for minutes at a time, and
  one that depended on the node alone saw its table flap continuously.
  A learned route now lives until the neighbour withdraws it or the link
  ends (PROTOCOL_SPEC §7.4).
- **The destination table fails over.** When the neighbour a destination
  is routed through withdraws it or goes away, the node now switches at
  once to the cheapest other neighbour still offering it, or marks it
  unreachable. Before, a withdrawal made it unreachable although another
  path existed, and a dropped session left destinations pointing at no
  neighbour until each was re-announced — `FL` route counts then no
  longer added up to the `D` total.
- **A short AX.25 retransmission no longer restarts the FlexNet
  session.** A link that had sent a REJ (a lost frame being recovered)
  counted as down, and after 0.3 s the FlexNet session was torn down and
  started again on the same link — a fresh init to the neighbour, the
  whole table re-sent, which on a 1200 Bd channel is many seconds of
  airtime. A link waiting for a REJ to clear now counts as up, and a link
  in any other non-connected state gets 5 s to recover.
- **A neighbour is entered under the SSID range it declares.** A new
  neighbour used to be entered at once under its link SSID only, before
  its init arrived. A neighbour hosting a range (`NODEB 0-8`) was then
  known and re-advertised twice, as `NODEB 0-0` and `NODEB 0-8`, and
  (X)Net neighbours ended up holding whichever arrived first — connects
  to the other SSIDs took a slow fallback path. The node now enters the
  neighbour when its init arrives, under the link SSID up to the init's
  highest SSID, as (X)Net does.
- **Connects to the node's other SSIDs arrive.** A node advertising an
  SSID range (`FLEXNETSSIDRANGE 0-8`) is reached at `NODEB-8` the way a
  local call is: `user>NODEB-8 via ... NODEB`, the node being the last
  digipeater. The node repeated such a connect instead of accepting it,
  so a BBS or other application on one of its SSIDs could not be reached
  over FlexNet from more than one hop away. It now accepts it and
  replies through itself, exactly as for `FLEXNETLOCAL` callsigns.
- **`C` and `D <call>` take the cheapest route.** Where several table
  rows cover a callsign (overlapping SSID ranges are normal), the first
  row in table order was used; now the cheapest, counted from this node.
- **`FL` shows session history** on every build, including the silent
  one: `Sessions: started= closed= reaped= slot-moves=` and the last four
  session events with their reason.

**Upgrade:** drop-in. Neighbours see the effect without changes on
their side; the duplicate narrow range of a neighbour disappears from
their tables when this node's links next restart.

**Wire:** no new frame types. The node no longer sends withdrawals for
routes that are still valid, and no longer advertises a neighbour under
its link SSID alone when the neighbour declared a wider range.

---

## v2.6.0 — 2026-10-08

**Routing between ports, external stations.**

- **`FLEXNETCROSSPORT YES`** (default `NO`): a node with FlexNet
  neighbours on several ports — RF (KISS) and AXUDP — routes between
  them. Routes learned on one port are offered on the others, L2
  forwarding sends each frame out of its next hop's port, and replies go
  back to the port the connect came from (the circuit table now records
  both ports). A station digipeating through the node on a FlexNet port
  (`C DEST via NODEA`) is routed to `DEST`. Needs `FLEXNETTRANSIT` and
  `FLEXNETL2TRANSIT`.
- **`FLEXNETEXTERNAL <call> <port>`**: a plain AX.25 station (DX
  cluster, BBS) reached on `port` is advertised at cost 1 as a
  destination of the node, answered in path queries, and connects to it
  are forwarded to it at L2 — the station keeps its callsign. `C <call>`
  on the node reaches it too. Works across ports without
  `FLEXNETCROSSPORT`.
- **`FLEXNETLINK=` on AXUDP ports:** the KISS link keeper, opted into
  per neighbour, for two linbpq-flexnet nodes on AXUDP — each otherwise
  waits for the other to open the link. Needs the neighbour's `MAP … F`.
- **Fixed:** a neighbour could be offered a route to itself, learned
  about it from a third neighbour; the neighbour then installed its own
  callsign as a destination behind this node. Split horizon only
  excluded routes learned *from* it. A neighbour is now never offered
  its own callsign, as (X)Net does. Most likely with
  `FLEXNETCROSSPORT`, where it was found, but possible without it.
- **Fixed:** a path query for one of the node's direct neighbours could
  be answered with the node's own callsign twice (`route: … NODEA NODEA
  NEIGHBOUR` on the asking node). A path reply that runs back through the
  node is now never cached or served, and a direct neighbour is always
  answered `asker, node, neighbour`. Cause on the Windows build: a
  10-byte buffer given to `ConvFromAX25`, which writes 10 bytes and no
  terminator, stored the neighbour as `NEIGHBOUR` plus padding, so its
  session was not found and the probe went the long way round.
- **Fixed:** a node's own path probes went to the first FlexNet
  neighbour on the destination's port instead of the destination's next
  hop, when several neighbours share one AXUDP port.
- **Fixed:** a router never advertised a destination that shares its base
  callsign, whatever the SSID: `NODEA-12` withheld `NODEA-4` and
  `NODEA-14` from every neighbour, so a node whose only FlexNet link is
  `NODEA-12` could not be reached from the rest of the mesh. Only a
  destination whose SSID range overlaps the node's own advertised range
  (`FLEXNETSSIDRANGE`, else its own SSID) is now left to the node's own
  record. Affects every router since v2.2.0 that shares its base call
  with other nodes.
- **Fixed:** path queries between nodes that share a base callsign
  showed a wrong `route:` line (`D NODEA-12` on a neighbour of
  `NODEA-12` rendered `route: … NODEA-13`). Three causes, all fixed:
  a node answered a path query for any SSID of its base call as if it
  were the target, and now answers only for SSIDs in its own advertised
  range; a node's own path probe whose neighbour had just been cleared
  went to the first FlexNet session instead of the destination's
  neighbour, and is now sent to that neighbour (or to the destination
  itself when it is adjacent) or not at all; a path reply whose chain
  does not end at the destination is no longer cached or served, and
  such entries are dropped from the on-disk path cache when it is loaded.
- **Changed:** with `FLEXNETCROSSPORT NO`, a frame whose next hop is on
  another port is now declined instead of being sent out of the arrival
  port, where it could not be delivered.
- **Upgrading:** nothing changes until one of the two directives is set.
  Turning on `FLEXNETCROSSPORT` changes what neighbours on every port
  learn through the node.
- **Wire:** no new frame types or formats.

**Windows build.** `win/build-win.sh` cross-compiles LinBPQ for Windows
(`LinBPQ.exe`, 32-bit console) with FlexNet, using mingw-w64 on Linux or
macOS. It runs a live node carrying FlexNet links to (X)Net and
LinBPQ neighbours over AXUDP and over KISS on serial COM ports; still
new, so a longer soak is pending before it is called supported. See
[win/README.md](win/README.md).

- **Fixed (Windows build):** from its second start `LinBPQ.exe` showed
  "Program Error - program closing" and exited. Upstream bundles the
  libconfig 1.4.9 header while the kit links libconfig 1.7.3, whose
  `config_t` is larger (52 bytes against 44): reading the AXIP resolver
  cache overran the structure. The kit now compiles against the header
  of the libconfig it links.
- **Fixed (Windows only):** the on-disk path cache
  (`flexnet_path_cache.dat`) was written once and never updated.
  Replacing the file used `rename()`, which on Windows refuses an
  existing target. Linux behaviour is unchanged.
- No configuration or wire changes.

---

## v2.5.0 — 2026-10-04

**FlexNet over KISS (RF) ports.** A KISS port has no `MAP` table, so
FlexNet neighbours on it are now declared in the port's own block:

```
PORT
  PORTNUM=5
  TYPE=ASYNC
  PROTOCOL=KISS
  ...
  FLEXNET=YES               ; FlexNet on this port
  FLEXNETLINK=NODEB-2       ; a FlexNet neighbour on it (repeatable)
  FLEXNETLINK=NODEC F+      ; with per-link routing options
ENDPORT
```

- The node keeps each declared link up itself. Every AXUDP neighbour so
  far opened the link from its side, so the node never had to; two LinBPQ
  nodes on a KISS channel would each have waited for the other. It now
  connects from its node callsign, starts the FlexNet handshake as soon
  as the link is up, reconnects after a drop, and backs off while the
  neighbour does not answer (60 s, doubling to 15 minutes) so an absent
  station does not hold the channel. The neighbour may connect first;
  both ends configured alike is the normal case.
- Only the `FLEXNETLINK=` stations are FlexNet neighbours; everyone else
  on the channel is an ordinary AX.25 user.
- Per-link routing options (v2.4) work as on a `MAP` entry.
- A new link from a declared neighbour always starts a fresh FlexNet
  session (handshake, keepalive, routes). The AXUDP behaviour of quietly
  continuing the old session across a reconnect exists for PC/Flexnet's
  periodic link cycle; applied to a neighbour that had restarted, it left
  that neighbour without our handshake for up to five minutes.
- Accepted on `TYPE=ASYNC` (serial or TCP KISS) and `TYPE=I2C` ports; a
  `FLEXNETLINK=` anywhere else, or without `FLEXNET=YES` on its port, is
  reported at start-up and ignored. Stock LinBPQ prints
  `not recognised - Ignored` for both keywords — expected.
- `FL` gains a `FlexNet KISS links` section: each declared neighbour,
  its port and options, how often the link was opened, and its state
  (`up`, `L2 up`, `connecting`, `closing`, `down`, `no answer`,
  `unusable`).

Three changes that apply to every link, found by the first link between
two LinBPQ nodes:

- **Keepalive echo loop fixed.** The node answers each keepalive with
  one of its own. (X)Net and PC/Flexnet do not answer such an answer,
  but another LinBPQ node did: the first link exchanged 13 093
  keepalives in about three minutes. Towards (X)Net-like peers the node
  now echoes at most once per 60 s per link; towards PC/Flexnet nothing
  changes. An (X)Net neighbour, which keepalives about every 189 s, still
  has every keepalive answered.
- **Next-hop choice counts the node's own link cost.** The destination
  table chose between neighbours on the costs they reported, without
  adding the node's link time to each neighbour — the sum it already
  advertises. A route behind a slow RF hop looked as cheap as one behind
  a fast AXUDP link. `D` still shows the cost the neighbour reported.
- **No advertising across ports.** L2 forwarding leaves on the port a
  frame arrived on, so a route learned on one port and offered on another
  could not be carried. Such routes are no longer offered, and any that
  were are withdrawn. A node with FlexNet neighbours on one port only is
  unaffected.

Verified between two live LinBPQ nodes joined by a KISS link: either end
opens the link and the other accepts it; routes are exchanged; a
FlexNet-routed `C` from each side crosses the KISS port in the FlexNet
digipeater form and reaches the other node's prompt; keepalives settle at
one exchange per cycle; with the neighbour stopped the link goes
`down`, `connecting`, then `no answer` with growing back-off, and comes
back by itself when the neighbour returns. Per-link `F>` and `F>+` kept
the test link private on both ends while the nodes stayed peered with
(X)Net and PC/Flexnet over AXUDP.

**Upgrading:** nothing to do for AXUDP-only nodes; `FL` output is
unchanged without `FLEXNETLINK=` lines. A node with FlexNet neighbours
on more than one AXUDP port stops offering each port's routes on the
other — those routes were never carryable.

**Wire impact:** fewer keepalives towards a neighbour that echoes them
(another LinBPQ node; flexnetd). No new frame types. On KISS ports the
node now sends SABM to its declared neighbours.

---

## v2.4.0 — 2026-10-02

**Per-link routing options.** Until now transit was all or nothing for
the whole node. A suffix on the `F` flag of an AXUDP `MAP` entry now
sets the policy of that one link, using the options (X)Net defines for
its FlexNet links:

| Option | Effect |
|---|---|
| `F-` | The neighbour itself is not advertised; what is behind it is |
| `F!` | Only the neighbour is advertised, nothing behind it |
| `F>` | Neither — for private or internal links |
| `F=` | As `!`, and this neighbour is sent no destinations except the node's own |
| `F+` | Everything learned over this link costs 2000 more (about 200 s) |
| `F)` | The link is left out of `FL` for users who are not sysop |

```
MAP NODEC    198.51.100.7  UDP 10093  F+     ; Internet tunnel, penalised
MAP NODED-1  10.0.0.5      UDP 10093  F>)    ; private link, not advertised, not listed
```

- Options only narrow what `FLEXNETTRANSIT` allows, never widen it. A
  destination hidden on one link but reachable over another is still
  advertised, at the other path's cost.
- `+` applies to routes as received: `D` shows the penalised cost, the
  node prefers an unpenalised path, and neighbours are told the
  penalised cost. The count-to-infinity guard judges costs without the
  penalty, so failing over onto a penalised link is not mistaken for a
  routing loop.
- An unknown option is reported on the console and the link comes up
  with default policy.
- `FL` gains a `FlexNet Link options` section, shown only when some
  link has options. A `)` link appears in neither `FL` section to a user
  who is not sysop.
- If an AXIP port's configuration is re-read while running, changed
  options take effect within 5 seconds and narrowing a link withdraws
  what it had advertised. LinBPQ itself has no command for that re-read,
  so on LinBPQ options change with a restart.

Verified on a live node peered with (X)Net and PC/Flexnet, from
captures of what it sent each neighbour: `F>` and `F=` withheld every
record they should, `F!` and `F-` left exactly the neighbour or exactly
what is behind it, every record learned over an `F+` link went out
2000 higher, and a non-sysop connecting over AX.25 did not see a `)`
link.

**Upgrading:** nothing to do. A `MAP` entry with a plain `F` behaves
exactly as before, and `FL` output is unchanged on a node without
options. A `MAP` entry whose `F` is followed by letters or digits is
still a configuration error, as before.

**Wire impact:** none in format. With options set, the node sends fewer
route records, or higher costs, to the affected neighbours.

---

## v2.3.1 — 2026-10-02

**AX.25 connects to an application with a command alias now run the
whole alias.**

An application whose command is an alias making an outward Telnet
connection, for example a DX cluster on the same host:

```
APPLICATION 3,DX,ATTACH 2 127.0.0.1 63000 S,DXCL,DXCLUS,255
```

worked for local users and over NET/ROM, but an AX.25 connect to `DXCL`
failed. This includes a connect arriving through FlexNet as a local
callsign (v2.3.0). The link came up, then the user saw
`Error - Telnet Outward Connect needs SYSOP Status` (with
`SECURETELNET=1`, the default) or `Error - Invalid Command` (with
`SECURETELNET=0`).

The cause is in LinBPQ's own L2 accept path, which this overlay carries
in `L2Code.c`. It ran the first 12 characters of the alias text as the
connecting user (`ATTACH 2 127` in the example). The NET/ROM path runs
the application name instead, and LinBPQ then expands the whole alias
with temporary sysop status for that one command. The L2 path now does
the same.

Verified on a live node, connecting from an (X)Net neighbour over the
local-callsign path: both errors before the change, the application
reached afterwards with `SECURETELNET=1`. Local connects, the local
application command and connects to applications without an alias are
unchanged.

**Upgrading:** review your application aliases first. An AX.25 user
connecting to an aliased application now runs that alias with temporary
sysop status, as NET/ROM users and local users of the application
command already did. Nothing else to do. The fix is also available as a
stand-alone patch for stock LinBPQ:
[patches/0001-l2-appl-alias](patches/0001-l2-appl-alias/).

**Wire impact:** none.

## v2.3.0 — 2026-09-28

**Local application callsigns as FlexNet destinations.**

`FLEXNETSSIDRANGE` can only advertise SSIDs of the node's own base
callsign. A node whose applications use other callsigns — a BBS as
`BBSX` and a DX cluster as `DXCL-2` on a node called `NODEA` — could not
make them reachable from the FlexNet network at all.

New directives:

```
FLEXNETLOCAL BBSX DXCL-2       ; explicit list, up to 16 callsigns
FLEXNETLOCALAPPS YES           ; or: every APPLICATION callsign outside NODECALL's base
```

- Each callsign is advertised as its own destination at cost 1, in the
  same route frame as the node's own record, so the number of frames a
  peer receives does not change.
- Every entry is checked against the `APPLICATION` table at start-up.
  Callsigns nothing answers, and callsigns on the node's own base, are
  reported (also on a silent build) and not advertised. A warning is
  printed if `BBS=0`, which would make LinBPQ refuse every application
  connect.
- Path queries for a local callsign are answered with the chain
  `asker, node, callsign`, and the resulting connect
  (`user > callsign via node`) is delivered to the application; replies
  carry the node callsign as a repeated digipeater. A direct connect with
  no digipeater also works.
- Peers echoing a local callsign back are ignored (counted as
  `echo-skips` in `FL`).
- `FL` lists the local callsigns and their status; `D` shows them at the
  end of the listing and identifies them in the detail view.

Tested from (X)Net and PC/Flexnet neighbours, one and two hops away.

**Upgrading:** nothing to do. Without the new directives the node sends
exactly the frames v2.2.4 sent. Before enabling, see the checklist in the
README (`BBS=1`, `PERMITTEDAPPLS`, and choosing a callsign that is not in
use on FlexNet or NET/ROM).

Requested in [issue #1](https://github.com/onionuser79/linbpq-flexnet/issues/1).

## v2.2.4 — 2026-09-28

**L2 forwarding hardened.** Applies to nodes with `FLEXNETL2TRANSIT YES`.

- **Next hop pinned per circuit.** Up to v2.2.3 the next hop was looked up
  for every frame. If the route to the destination changed during a
  session, frames still returning over the old hop were not recognised
  and reached the originator carrying a digipeater it never used, which
  broke the session. The hop is now fixed on the circuit's first frame
  and kept while that neighbour's link is up; it is re-resolved only when
  the link is gone or a new connection follows a completed teardown. A
  replaced hop is still removed from frames in flight.
- **Circuit lifetime follows the AX.25 session.** DISC starts the
  teardown, UA or DM completes it, and the slot is kept 120 s for
  retransmissions. An open circuit keeps its slot through 2 h of silence
  (was 15 min). When the table is full only closed or long-silent
  circuits are reclaimed, never a live one. Table size 64 → 128.
- **Frames that loop back** to the node on a circuit it forwards are
  dropped.
- `FL` shows `circuits`, `repinned`, `looped` and `evicted`.

Wire format unchanged. Nodes without `FLEXNETL2TRANSIT YES` are
unaffected.

## v2.2.3 — 2026-09-28

Rebased onto **LinBPQ 6.0.25.41** (adds upstream's `NPING` command). No
FlexNet change.

Two upstream defects are still present in 6.0.25.41 and remain handled
in the overlay, as since v2.1.41: the crash-test null dereference in the
`REBOOT` command is removed, and the AXIP receive-error messages no
longer use an uninitialised buffer as a format string.

## v2.2.2 — 2026-09-22

**Links to PC/Flexnet no longer drop after a full-table exchange.**

PC/Flexnet asks its neighbours for their whole table (`3+`) every
75–90 minutes. After the answer is closed with `3-`, it accepts at most
two further route frames on that link and then disconnects. Since v2.2.0
changes were pushed as they happened, so a link to PC/Flexnet ended
within a minute of almost every exchange.

- New directive **`FLEXNETPCFQUIESCE`**, default `YES`: after answering a
  PC/Flexnet neighbour's `3+`, send it no further route records until its
  next `3+`. PC/Flexnet neighbours only; (X)Net neighbours are unaffected.
- When PC/Flexnet starts a new AX.25 session on a link (it recycles AXIP
  links on a fixed lifetime of about 5445 s), the node re-sends its routes
  at once, so the neighbour is never left without them.

Measured: full-table exchanges followed by a link drop went from 30 of 30
to 0 of 3 over the verification window; median session lifetime from
under 15 minutes to PC/Flexnet's full ~90-minute cycle.

**Upgrading:** nothing to do; the default is the fix. `NO` restores the
v2.2.1 behaviour.

## v2.2.1 — 2026-09-21

Four corrections to route advertisement.

- **A full-table request is answered with the full table.** A `3+` was
  being answered only with entries whose cost had changed by more than
  10 % — typically a handful out of two hundred — so every neighbour's
  view of the node was incomplete. The answer now contains every
  advertisable destination.
- **`3-` is sent after the answer, not in the middle of it.** The
  end-of-batch token went out as soon as the send queue was momentarily
  empty between rate-limit refills, and further records followed it. It
  now waits until the queue has stayed empty for two refill intervals.
- **Count-to-infinity guard.** A destination whose cost rises three times
  in a row to four times the lowest cost seen is treated as a routing
  loop: it is withdrawn once and held down. Before this, about a third of
  re-advertised destinations could be climbing at any one time.
- **Finite costs are clamped to 4095** on the wire. PC/Flexnet stores link
  cost in 12 bits; a larger value is corrupt to it. The unreachable value
  60000 is unchanged.

## v2.2.0 — 2026-09-19

**Opt-in router role**, all directives defaulting to `NO`:

- `FLEXNETTRANSIT` — re-advertise routes learned from neighbours.
  Change-driven (a record goes out when the advertised cost moves by
  ≥ 10 %), paced per neighbour (PC/Flexnet 1 frame / 5 s, (X)Net 1 / 2 s),
  with split horizon, withdrawal of routes lost with a neighbour, a hold-
  down on withdrawn routes, ageing of learned routes, and a 120 s refresh
  of direct neighbours. Requires `DIGIFLAG=1` on the FlexNet port.
- `FLEXNETL2TRANSIT` — carry sessions to multi-hop destinations by
  FlexNet L2 chain rewriting: append the next hop on the way out, remove
  it on the way back. Enabling it widens re-advertisement from direct
  neighbours to every learned destination.
- `FLEXNETPATHFORWARD` — relay other nodes' path queries by inserting the
  next hop, instead of answering from cache. Resolves paths longer than a
  single answer can express.
- `FLEXNETLT3BYTE` — accept three-byte link-time frames (default `NO`).

The compiled default of `FLEXNETTRANSIT` is now `NO`. Earlier 2.1 builds
defaulted to `YES`, so a node without the directive re-advertised routes.

**Link stability**, independent of the router role:

- **Route records are packed.** Several records now share one frame, as
  the protocol intends; previously each record used its own I-frame
  (about 15 bytes of a 236-byte frame). Re-sending a 200-destination
  table after a reset went from about 18 minutes to under 100 seconds,
  and the queue towards PC/Flexnet from busy 80 % of the time to 6 %.
- **No re-init on a healthy link.** When LinBPQ recycled a neighbour's
  internal link slot, the node reset its FlexNet session and sent a new
  init, which makes PC/Flexnet restart its measurement of the link.
  PC/Flexnet's reported cost for the node dropped to the level of its
  (X)Net neighbours.
- Path answers never contain more than 8 digipeaters. A longer chain
  cannot be expressed in AX.25; answering with one made the destination
  unreachable for the asking peer.

Also: the repository's first unit tests (`tools/unit/`).

**Upgrading:** a node that had no `FLEXNETTRANSIT` line and relied on the
old `YES` default must now set it explicitly. Recommended alongside:
`RETRIES=25` on the FlexNet port and `OnlyVer2point0=1` (see README).

---

## v2.1.x — 2026-05-16 → 2026-09-14

The 2.1 series made the node a stable neighbour for PC/Flexnet and kept
it current with upstream LinBPQ.

### Upstream rebases and maintenance

| Version | Date | Change |
|---|---|---|
| 2.1.42 | 2026-09-14 | Version marker for the upstream makefile fix below. No functional change. |
| 2.1.41 | 2026-09-10 | Rebased onto LinBPQ 6.0.25.40. Three upstream defects handled: crash-test null dereference in `REBOOT` removed; AXIP receive-error messages no longer use an uninitialised buffer as a format string (reachable from a malformed AXUDP datagram); missing `-lbacktrace` added to the makefile (upstream later fixed it the same way). |
| 2.1.40 | 2026-08-11 | Rebased onto LinBPQ 6.0.25.36. |
| 2.1.39 | 2026-07-09 | `FL` no longer shows a working link as `PENDING` after LinBPQ recreates the session internally; a link is considered established from ongoing valid FlexNet traffic, not only from the peer's one-time init. |
| 2.1.38 | 2026-06-03 | `FLEXNET_PROD` build switch: silent console for production. |
| 2.1.37 | 2026-06-03 | Version string and documentation. |
| 2.1.35 | 2026-06-02 | Rebased onto LinBPQ 6.0.25.30 (new INP3 fields in the shared header). |

### PC/Flexnet compatibility

| Version | Change |
|---|---|
| 2.1.36 | PC/Flexnet sometimes sends FlexNet frames with PID `0xF0`. They are now recognised by content and processed, instead of dropped. |
| 2.1.27 | Non-FlexNet frames on a FlexNet link are no longer answered with a LinBPQ banner, which PC/Flexnet treats as a protocol error. |
| 2.1.24 – 2.1.28 | Keepalive every ~29 s towards PC/Flexnet (it recycles quiet AXIP links); link-time value tuned so PC/Flexnet's link-cost samples settle at single digits. |
| 2.1.25 – 2.1.26 | When PC/Flexnet re-establishes the AX.25 session, the existing FlexNet session is adopted instead of restarted. |
| 2.1.14 – 2.1.16 | Sessions survive LinBPQ's internal link-slot maintenance: a transient link state no longer ends the FlexNet session, an established session is never re-handshaked, and a session is moved to a recycled link slot instead of being recreated. |
| 2.1.17 – 2.1.23 | An init rate-limit was tried and **withdrawn** in 2.1.23: PC/Flexnet expects a full handshake on every new AX.25 session. |
| 2.1.13 | **Link-time frames rate-limited** — at most one per 320 s towards PC/Flexnet, per 20 s towards (X)Net. Frames sent sooner were recorded by PC/Flexnet as saturated samples, pinning its cost for the node at 4095. |
| 2.1.12 | A different keepalive reply was tried and withdrawn in 2.1.13. |
| 2.1.11 | Routes are sent on receipt of the peer's init rather than its first keepalive; peer type inferred from the init. |
| 2.1.10 | Keepalive shape accepted from PC/Flexnet (201 bytes, `CR`-terminated). |
| 2.1.8 | A connection to a direct FlexNet neighbour carries the node callsign as a repeated digipeater; PC/Flexnet refused a bare user SABM. |
| 2.1.7 | Users' own connections to a FlexNet neighbour are no longer mistaken for the node-to-node FlexNet link. |
| 2.1.6 | Route frames no longer start with `3+`, which is a request, not a marker; PC/Flexnet was dropping the link. |
| 2.1.0 | Inbound SABM from a PC/Flexnet neighbour accepted as a FlexNet link, without the LinBPQ connect banner. |

Versions 2.1.33 and 2.1.34 were experiments that were not released.

### Operator features

| Version | Change |
|---|---|
| 2.1.9 | `D` sorting (`/COST`, `/CALL`, `/AGE`), neighbour filter (`D < call`), cached-path filters (`D !`, `D ?`). |

**Upgrading within 2.1:** nothing to do; no configuration changes.

---

## v2.0.0 — 2026-05-15

First general release. A LinBPQ node takes part in a FlexNet network with
its own destinations:

- FlexNet link protocol over AXUDP `MAP` entries flagged `F`.
- Node callsign, optionally with an SSID range (`FLEXNETSSIDRANGE`),
  advertised to neighbours.
- Destination table from several FlexNet neighbours, cheapest route per
  destination.
- `C <call>` into the FlexNet network with the node's identity preserved
  in the digipeater chain; inbound connections from FlexNet users.
- Hop-by-hop path discovery with a persistent path cache (`D <call>`
  shows the route).
- L3RTT link probes, including the "no routes" signal to peers.
- `D`, `FL` and `V` commands.

Tested against (X)Net 1.39.

## v1.x — 2026-04-12 → 2026-05-15

| Version | Date | Change |
|---|---|---|
| 1.10.0 | 2026-05-15 | `FLEXNETSSIDRANGE`: advertise an SSID range as one destination and declare its upper edge in the init handshake. |
| 1.9.9 | 2026-05-15 | Fixed corruption of NET/ROM traffic on FlexNet links (PID byte overwritten after L3RTT handling). |
| 1.9.8 | 2026-05-14 | Status frames `"1n" CR` classified instead of logged as unknown. |
| 1.9.7 | 2026-05-14 | Reverted 1.9.4 (see below). |
| 1.9.5 | 2026-05-13 | `C <flexnet-neighbour>` from the console fixed; non-L3RTT `0xCF` frames passed to NET/ROM. |
| 1.9.4 | 2026-05-13 | Re-advertisement of learned routes. **Withdrawn in 1.9.7**: it extended the digipeater chain without contracting it on the return path, which AX.25 v2 rejects. Done correctly in 2.2.0. |
| 1.9.3 | 2026-05-13 | AXIP SSID normalisation; session table cleanup. |
| 1.9.2 | 2026-05-12 | Several FlexNet neighbours with cost-based route selection. |
| 1.9.1 | 2026-05-12 | Path cache persisted to disk. |
| 1.9 | 2026-05-12 | Path discovery (CE types 6/7). |
| 1.3.x | 2026-04 | L3RTT counters and link-down signal, link-time smoothing, keepalive cadence. |
| 1.2.0 | 2026-04-22 | Node identity preserved in the outbound digipeater chain. |
| 1.1.0 | 2026-04-12 | Reconnect handling. |
| 1.0 | 2026-04-12 | First version: FlexNet link protocol, outgoing and incoming connections, `D` and `FL`. |
