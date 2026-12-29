# Unit tests

No test framework existed in this repo; these are self-contained C
programs with no dependencies beyond libc.

`extract.sh` lifts the functions under test **verbatim out of
`FlexNetCode.c`** into `extracted.inc`, so a test can never drift from
the code that ships. The functions are `static` and the file cannot be
compiled standalone, which is why they are extracted rather than linked.

## Running

```sh
bash tools/unit/extract.sh > tools/unit/extracted.inc
gcc -std=c11 -Wall -Wextra -Wpedantic -Wshadow -g \
    -fsanitize=address,undefined -I tools/unit \
    -o /tmp/test_compact_pack tools/unit/test_compact_pack.c
/tmp/test_compact_pack
```

`extracted.inc` is generated; it is not committed.

## test_compact_pack.c

Pins the compact CE route encoding — one `'3'` per **frame**, then N
records, then `CR`. Guards the defect fixed in v2.2.0-rc6, where the
emitter sent one record per AX.25 I-frame (15 bytes of a 236-byte
`PACLEN`) while every peer packs to 205–248 bytes.

Several cases assert against **bytes captured from real (X)Net and
PC/Flexnet peers on 2026-09-19**, so the test also documents the wire
format. See `research/link_stability_2026-09-19/PACKED_ADVERTISEMENTS.md`.

## test_pcf_quiesce.c

Pins `flex_records_allowed()`, the gate added in v2.2.2 that stops us
pushing compact records at a PC/Flexnet peer once it has closed its `3+`
exchange. See `research/link_stability_2026-09-22/`.

It needs globals the other tests do not declare, so it extracts its own
function into its own include:

```sh
bash tools/unit/extract.sh FlexNetCode.c flex_records_allowed \
     > tools/unit/extracted_quiesce.inc
gcc -std=c11 -Wall -Wextra -Wpedantic -Wshadow -g \
    -fsanitize=address,undefined -I tools/unit \
    -o /tmp/test_pcf_quiesce tools/unit/test_pcf_quiesce.c
/tmp/test_pcf_quiesce
```

`test_zeroed_session_may_advertise` is the load-bearing one: a reconnect
clears the flag only because `FlexNet_InitSession` memsets the session,
so the zeroed state *must* mean "may advertise". Inverting the sense of
the flag would otherwise silence every peer after the first reconnect.

## test_l2_circuit.c

Pins the L2 transit circuit table behind `FlexNet_L2Transit()` — the
v2.2.4 hardening. The defect it guards: up to v2.2.3 every forward frame
re-resolved the next hop and overwrote the circuit's `appended` hop, so
after a route change mid-circuit the frames still returning over the old
hop were not contracted and reached the originator with a digi it never
sent. Covers the control-byte classifier (an I-frame shaped like a DISC
must not read as one), the LINGER / EVICT / IDLE slot horizons, the
re-pin policy, the teardown lifecycle, eviction order (closed first, then
the longest-silent, **never** a live circuit), the loop check, and the
route-change scenario end to end on real frame bytes.

It needs a `#define`, a `struct` and a dozen helpers, so it uses the
`define:` / `struct:` items `extract.sh` gained for it, and has a runner:

```sh
bash tools/unit/run_l2_circuit.sh     # extract + build (-Werror, ASan/UBSan) + run
```

The helpers index the frame through a byte pointer from `DEST` onward,
as BPQ does; a test that writes `m->DEST[14]` trips UBSan's bounds check
even though the layout is intended.

## test_local_calls.c

Pins v2.3's local `APPLICATION` calls (`FLEXNETLOCAL`,
`FLEXNETLOCALAPPS`, issue #1) at the four places the feature can
half-work:

- **config** — parsing, dedupe (`SR4BBX-0` is `SR4BBX`), the 16-entry cap,
  and `FLEXNETLOCALAPPS` *not* being consumed by the `FLEXNETLOCAL` parser,
  whose keyword is its prefix;
- **black holes** — an entry no `APPLICATION` answers, or one on
  NODECALL's base, is never advertised, answered for, or delivered;
- **the wire** — node record + every local call in ONE compact frame, the
  worst case (16 six-character calls) fitting `FLEXNET_ADVERT_FRAME_BYTES`,
  and with no locals the frame byte-identical to v2.2.4's;
- **the answers and L2** — `flex_target_is_us()` knows the local list, and
  `FlexNet_MarkLocalDigi()` sets the H-bit only on our own node call when
  we send as a local call.

It stubs `ConvFromAX25`, `CompareCalls` and `MYCALL` and extracts the
public `FlexNet_*` hooks too (`extract.sh` handles non-static functions
since v2.3). Has a runner:

```sh
bash tools/unit/run_local_calls.sh    # extract + build (-Werror, ASan/UBSan) + run
```

On the Raspberry Pi ASan cannot start (its shadow-memory layout does not
fit the kernel's address space — `CHECK failed:
sanitizer_allocator_primary64.h`); build there with `-fsanitize=undefined`
only.

## test_link_opts.c

Pins v2.4's per-link routing options (the `F` suffix of an AXUDP `MAP`
entry):

- **parsing** — every option, combinations (`F+)`, `F-!` = `F>`), and an
  unknown character failing with the result zeroed, so the link comes up
  with default policy;
- **the source filter** — `-`, `!`, `>` and `=` remove a link as a source
  in `flex_expected_rtt()`; a destination also reachable over an
  unrestricted link is still offered, at that link's cost, rather than
  withdrawn;
- **the neighbour test** — "the neighbour itself" matches the peer's own
  range record (`NODEB 0-15`), not only the entry session start flagged;
- **`+`** — added once, never to the withdrawal sentinel or the RTT=0
  marker, and reported to the caller;
- **the climb guard** — a failover onto a penalised link must not be
  latched as a count-to-infinity loop (a control series shows that on raw
  costs it would be).

```sh
bash tools/unit/run_link_opts.sh      # extract + build (-Werror, ASan/UBSan) + run
```

## test_kiss_links.c

Pins v2.5's FlexNet over KISS ports:

- **the PORT block parser** — `FLEXNET=` and `FLEXNETLINK=` only inside a
  block, matched exactly (`FLEXNET` must not swallow `FLEXNETLINK` or the
  global `FLEXNETTRANSIT`), numbered as `config.c` numbers ports (a later
  `PORTNUM=` wins), never read from a driver's `CONFIG` section; bad
  values, callsigns and options warn; the table is capped;
- **resolution** — usable only on an existing ASYNC or I2C port that has
  `FLEXNET=YES`; first attempt delayed with jitter;
- **the lookup** — matched like the AXIP `MAP` lookup: C/H and
  end-of-address bits ignored, SSID significant, port significant;
- **the link keeper** (with stubbed `FindLink` / `SENDSABM`) — opens when
  due, once per pass, as a circuit-less downlink from the node call;
  back-off 60 → 900 s while unanswered; starts the CE session on UA but
  not on a digipeated link; reopens 10 s after a live link drops; waits
  when no LINK slot is free;
- **next-hop cost** — reported cost plus our link time, infinity kept;
- **the KA echo gate** — one echo per 60 s per session towards
  (X)Net-like peers, always towards PC/Flexnet, and two echoing nodes
  stop after one echo each way.

`test_link_opts.c` also covers v2.5's cross-port rule in
`flex_expected_rtt()`.

```sh
bash tools/unit/run_kiss_links.sh     # extract + build (-Werror, ASan/UBSan) + run
```

## test_replace_file.c

Pins `flex_replace_file()`, the last step of the path-cache save: move
the freshly written `.tmp` over the cache file, replacing it. Windows
`rename()` refuses an existing target, so on the Windows build the cache
was written once and never refreshed; the "existing target" cases are the
ones that failed. The runner builds and runs the POSIX branch locally and,
with `WIN_HOST=<ssh host>`, cross-compiles the `MoveFileExA` branch with
mingw-w64 and runs it on that Windows machine:

```sh
bash tools/unit/run_replace_file.sh
WIN_HOST=winbox bash tools/unit/run_replace_file.sh
```

## test_logrotate.c

Debug-trace rotation (`FLEXNETLOGSIZE` / `FLEXNETLOGKEEP`): the byte
count matches the file, rotation at the limit, `keep` generations and no
more, limit 0 never rotates, an external `copytruncate` does not trigger
an early rotation (POSIX only), and a failed rename empties the file and
says so. Like `run_replace_file.sh`, `WIN_HOST=<ssh host>` also runs the
Windows build, where an open file cannot be renamed and text mode would
make the count drift — both were caught there and not on POSIX.

```sh
bash tools/unit/run_logrotate.sh
WIN_HOST=winbox bash tools/unit/run_logrotate.sh
```

## test_crossport.c

v2.6 cross-port L2 forwarding, end to end: `FlexNet_L2Transit()` and
everything it calls are extracted, and real AX.25 frames are pushed
through it forward and back over a small world (an AXUDP port with two
neighbours, two RF ports with one neighbour linked on both, an external
station). Checks the rewritten digi chain and the port each frame leaves
on: `FLEXNETCROSSPORT` off is byte-for-byte v2.5; AXUDP to RF and back;
an RF user digipeating through the node, whose replies only the circuit
table can route; an adjacent neighbour on another port; external
stations; the two-port neighbour; `DIGIFLAG=0`.

```sh
bash tools/unit/run_crossport.sh
```

## test_external.c

v2.6 `FLEXNETEXTERNAL`: parsing (port required, one per line, the
external wins over a `FLEXNETLOCAL` duplicate), advertised in the own
frame, answered for in path queries, echoes skipped — and, unlike a local
call, NOT reported by `FlexNet_IsLocalCall()`, which would make L2Code.c
deliver the frame to an application instead of forwarding it.

On the node's own base call: accepted outside the own SSID range,
refused inside it (edges and the range widened to the node SSID
included), never confused with the node itself or with another node on
the same base, and carried as a second, disjoint record in the own
frame. `FLEXNETLOCAL` on the own base stays refused.

```sh
bash tools/unit/run_external.sh
```

## test_own_record.c

v2.6 own-record guard in `flex_advertise_check()`: a transit record is
withheld only when the destination has our base call **and** an SSID
range overlapping our own record (`flex_own_ssid_range()`). The defect it
guards: the guard compared the base call alone, so a router never
advertised other nodes sharing it (`NODEA-4` next to `NODEA-12`).

```sh
bash tools/unit/run_own_record.sh
```

## test_ssid_match.c

v2.6 path queries between nodes sharing a base callsign:
`flex_call_in_range()` / `flex_chain_ends_at()` (a cached chain must end
at its destination), `flex_target_is_us()` (only SSIDs in our own
advertised range are us) and `flex_probe_session()` (a probe goes to the
destination's neighbour, healed from `via_callsign`, or to the
destination itself when adjacent — never to an arbitrary first session).

```sh
bash tools/unit/run_ssid_match.sh
```

## test_reinit.c

Pins `flex_reinit_answer()` (v2.6.2): an init that arrives on a session
already established is the peer restarting its FlexNet layer under a
live link, and is answered with ours unless we sent one in the last
`FLEXNET_REINIT_GUARD` seconds. The peer's first init is never answered.

```sh
bash tools/unit/run_reinit.sh
```

## test_flexprobe.c

Pins the `FLEXPROBE` argument parser (`flex_parse_probe_target`) and the
result ring (`flex_sysop_probe_add` / `flex_sysop_probe_close`). The ring
guards are the load-bearing part: an answer is matched to its row by QSO,
so a late answer for a row a newer probe has since taken is ignored, and a
row already closed is never reopened by the timeout sweep.

```sh
bash tools/unit/run_flexprobe.sh
```

## test_parse_stats.c

Pins the `FL` `Parser:` line: `flex_parse_note` (counting unknown vs
malformed frames, keeping the newest) and `flex_parse_footer` (the exact
line, no `last:` part before anything was seen, an empty frame shown as
`byte0=-`, truncation into a small buffer). The line must stay *below*
the link table and unlike a link row: pr-digi-mcp's `FL` parser matches
rows anchored on the trailing route count.

```sh
bash tools/unit/run_parse_stats.sh
```


## test_rtt0.c

Pins `flex_rtt0_rewrite()` (v2.11): a compact record with cost `0` is the
sender withdrawing its offer for a destination we hold, and is rewritten
to `60000` so the normal withdrawal path (failover, else infinity and
poison onward) takes it; for a destination we do not hold it is dropped.
Before v2.11 every cost-0 record was skipped as a "refresh marker", which
left lost destinations installed via a dead path. Captured evidence in
`research/xnet_capture_2026-11-17/`. Failover itself is `test_reelect`.

```sh
bash tools/unit/run_rtt0.sh
```

## test_dest_alts.c

Pins the row layout of `D <call> *` (v2.11): `flex_dest_alt_row()` and
`flex_dest_age()`. The first two columns are checked against rows
captured from (X)Net's own `D <call> *` on 2026-11-17
(`research/xnet_capture_2026-11-17/LIVE_TEST.md`), so the two read alike;
the rest (next-hop mark, rx/tx with ages) is linbpq-flexnet's.

```sh
bash tools/unit/run_dest_alts.sh
```

## test_stats.c

Pins the `FLSTAT` counters (v2.11): `flex_stat_gauge()` (now/min/max,
min counted from the first non-zero sample) and the per-neighbour
session counters `flex_stat_nbr()` / `flex_stat_link_event()` (an end
reported twice counts once, a missed end is inferred at the next start,
a full table never overwrites).

```sh
bash tools/unit/run_stats.sh
```

## test_rlog.c

Pins the `FLOG` ring (v2.11): `flex_rlog_put()` / `flex_rlog_nth()` keep
the newest `FLEX_RLOG_SIZE` events across wrap; `flex_rlog_classify()`
turns a destination row's before/after into an event only when
reachability or the next hop's callsign changes; `flex_rlog_line()` text
and `flex_rlog_match()` filter. `test_stats` pins the transition result
that keeps a double-reported link loss to one `FLOG` line.

```sh
bash tools/unit/run_rlog.sh
```

## test_locals.c

v2.11.3. Pins `flex_local_reach()` — how `LOCALS`, `FL +` and `D` say
FlexNet reaches a local call: an `APPLICATION` on the node's base call
inside `FLEXNETSSIDRANGE` is `range` (the defect: those calls were
listed nowhere), the node SSID and SSIDs outside the range are not, and
the `FlexNetLocalCalls[]` states map to `advertised` / `range` / `-`.
Also pins `FlexNet_StripStayFlag()`, which drops the `S` (stay) token from
a connect tail when the caller connected straight to an application call:
only a stand-alone `S` after the first word goes.

```sh
bash tools/unit/run_locals.sh
```

## test_flexnet_decode.c

v2.11.7. Pins the monitor decode of FlexNet frames (`Moncode.c`
`DISPLAYFLEXNET`) and of PIDs nothing else decodes (`DISPLAYOTHERPID`):
every CE type from PROTOCOL_SPEC.md Appendix A, record frames with SSID
ranges, `?` cost marker, cost-0 and infinity, the `-` withdrawal flag,
malformed records (`unparsed at byte N`), and the output budget on a
full `PACLEN` frame and on a bogus 2000-byte one. Frames are copied to
exact-size heap blocks so ASan catches any over-read; every output is
checked for NUL/0xFE/0xFF (the telnet monitor framing bytes).

```sh
bash tools/unit/run_flexnet_decode.sh
```

## test_reset.c / test_cfallback.c / test_sabm_collision.c (v2.12)

`run_reset.sh` pins `FLRESET`'s argument parser (`<call>[-ssid] [<port>]`,
bare call = SSID 0), the match of a typed call against a link call as
`ConvFromAX25` prints it (`IR2UFV` must not match `IR2UFV-3`), and the
30 s window in which a neighbour's init counts as the answer to our reset
(clock stepping back expires it, never wedges it).

`run_cfallback.sh` pins `FlexNet_CFallbackWanted()`: only a plain connect
(service -1, no spy) with a user waiting and a FlexNet route is retried
over FlexNet after NET/ROM fails.

`run_sabm_collision.sh` pins `FlexNet_AcceptSabmCollision()`: only L2
state 2 with no circuit on a FlexNet neighbour takes the crossing SABM as
the connection; a user's downlink connect and every other state keep
stock behaviour.

The live counterpart of all three is `research/v2.12_2026-12-08/` with
`tools/fake_l2_peer.py`.

## test_flink.c (`run_flink.sh`)

v2.13: the `FLINK` argument parser (verbs, options word vs a host name
that starts with F, KEEP, address + UDP port, callsign validation) and
the table-size directives (`flex_size_value` clamping, `flex_tables_sizes`
defaults and the per-neighbour ≤ destinations cap). Three mutants checked
on 2026-12-23, all caught.

Since v2.13 the tables are runtime-sized: a test that declares
`FlexNetSessions[]` etc. also defines `g_flex_max_sessions` (and the other
`g_flex_max_*` its extracted code uses); one that fills `FlexNetLearned[]`
includes `unit_learned_store.h` and calls `unit_bind_learned()` after every
memset of the array.


## v2.14: `run_cbycost.sh`, `run_registry.sh`, `run_listen_pid.sh`

`run_cbycost.sh` pins the `FLEXNETCBYCOST` arithmetic: the hop estimate
from NET/ROM quality (first hop = neighbour quality, ×192/256 per further
hop, nearest step), INP3 trip time to round-trip cost (10 ms one way →
100 ms units, at least 1, 60000 = withdrawn), and the decision (FlexNet
only when strictly cheaper; a tie stays NET/ROM).

`run_registry.sh` pins the registry report: the JSON (roles list,
optional locator/info, escaping, bytes above 0x7E as `?`, exact-fit and
one-short buffers), the reply parser (`HTTP/1.x NNN`, `latest=` only from
the body and only a dotted version), version compare, the Maidenhead
filter (a `LAT,LON` locator is never sent) and the text/host directives
(no header injection through `FLEXNETREGISTERHOST`).

`run_listen_pid.sh` pins `MonFramePIDBytes()` (`Moncode.c`): the PID of
I and UI frames through 0–8 digis, -1 for S/U frames, truncated frames,
a missing end-of-address bit and text lines from non-AX.25 drivers.

The registry server has its own pytest suite in `registry/test_app.py`.
