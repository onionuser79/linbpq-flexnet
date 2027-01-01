# linbpq-flexnet

FlexNet **CE/CF** routing added to **LinBPQ 6.0.x**, so a BPQ node can join a
FlexNet mesh alongside its existing NET/ROM stack. C11. This repo is **public**.

> ## Link stability — the `-12` teardown is FIXED (v2.2.2)
>
> **Read `research/link_stability_2026-09-22/ROOT_CAUSE_PCF_QUIESCE.md`
> before touching advertisement emission.** From the 20.9 h quiet capture
> of 2026-09-21/22 — the first with `station-dashboard`'s 15-min telnet
> of all five nodes switched off:
>
> **PC/Flexnet tolerates our unsolicited compact records until it has
> done a `3+` exchange, and treats them as a protocol error afterwards.**
> After the `3-` that closes our answer it accepts **at most two** more
> record frames and then DISCs — 10 transactions died on the 1st, 20 on
> the 2nd, **none on the 0th and none reached a 3rd, 30/30**. It reacts
> synchronously: 30 of 32 teardowns land within **0.06 s** of one of our
> record frames, on an L2 session that is healthy to the last ack.
>
> Two things this is *not*, both of which look compelling until measured:
> * **Not the content.** `IW2OHX-14 = 2` went out 614 times harmlessly
>   and 14 times fatally; `IR2UFV 0-8 = 1`, 617 vs 11.
> * **Not the `3-` placement.** A record arriving within 5 s after a `3-`
>   — the exact shape rc3's EOB quiet window was written for — happens
>   **549 times outside a transaction with zero teardowns.**
>
> Why: `PROTOCOL_SPEC.md` §2.6 exchanges routes *inside* a `3+`…`3-`
> transaction, and PC/Flexnet obeys it literally — **162** record frames
> to our **5583** over the same capture. The event-driven push rc4
> introduced is the outlier, not PC/Flexnet's reaction to it.
>
> Fix: **`FLEXNETPCFQUIESCE`** (default YES) — after answering a PCF
> peer's `3+`, send it no further records until its next `3+`. Scoped to the
> PCF family with `flex_peer_is_pcf()`: (X)Net sent no `3+` across the 20.9 h
> baseline, but it is not incapable of it (`IW2OHX-14` sent one at session
> setup 2026-09-22T07:56:52Z), so the gate is explicit rather than implied by
> the transaction.
>
> **Verified on IR2UFV: `3+` → teardown 0/3, `frames after close = 0` in all
> three, against 30/30 and never-zero on the old build.**
>
> What remains is PC/Flexnet's own AXIP link cycle, and v2.2.2 also pinned
> it: a **fixed 5445 s link lifetime, not an idle timeout** — three
> consecutive cycles to the second, on windows with very different traffic.
> The 2026-05 `flxnod32.dll` RE left exactly that question open. Not
> reachable from our side; the gate is released and the peer re-seeded when
> it restarts (`FlexNet_NotePeerL2Restart`).
>
> ⚠ Two traps this cost a cycle each: `struct FLEXNET_SESSION` exists
> **twice** (`asmstrucs.h` live, `FlexNetCode.c` fallback under `#ifndef
> FLEXNET_DEST_DEFINED`), and a peer callsign must be compared with
> `flex_l2_same_call()` — `memcmp(...,7)` includes the C/H and
> end-of-address bits, which differ between `LINKCALL` and a frame's
> `ORIGIN`, so it never matches.
>
> The section below is the investigation as it stood. Its defect analysis
> is sound and those defects were real; its "this is the mechanism"
> claims are superseded by the above.
>
> ## Link stability — a fifth cause: we answer `3+` with only what changed
>
> **2026-09-20, after the telnet fix below: the `-12` link still recycled
> every 70-87 min.** PC/Flexnet initiates **100%** of teardowns (18/18);
> we send no DISC and no SABM. They come in **pairs exactly 60 s apart**
> and the second of each is PCF's fresh-session seed, so there are **8
> independent** teardowns, not 18.
>
> **PCF sent exactly 8 `3+` full-table requests, and there were exactly 8
> teardowns — a 1:1 mapping in both directions, p ≈ 2.5e-13.** The `3+`
> walk passed `force=FALSE`, so an explicit request for the WHOLE table
> ran through the 10% change-detection threshold (a filter for
> *unsolicited* adverts). We answered with **3, 24, 45, 3, 38, 72, 39 and
> 36 records out of 204**, then `3-` end-of-batch, and PCF hung up 7-77 s
> later. **The short answer was fixed in v2.2.1 with `force=TRUE`; the
> teardowns did not stop.**
>
> The `force=FALSE` came from `flex_advertise_seed_peer()`, where it is
> correct *and documented*: "a fresh session's advertised[] is empty, so
> every entry fires on the never-advertised sentinel anyway". **That
> precondition does not hold mid-session.** Hence the tell — the seed
> dump after a restart is complete (345 records) while a `3+` minutes
> later returns three.
>
> Read `research/link_stability_2026-09-20/DESTINATION_EXCHANGE_CLIMB.md`.
>
> **Two red herrings that survive scrutiny until you look closely**, both
> recorded there: all 8 teardowns also follow an outbound **link-time
> frame** within 90 s (p≈4e-05) and an 8x **advertisement-volume** spike —
> but we answer a `3+` with an LT *and* the walk in the same instant, so
> those are the same events seen through the wrong frame. The giveaway
> that rate was never the mechanism: **two teardowns followed answers of
> just three records.**
>
> Separately real but NOT the cause: **43 of 204 destinations climb
> geometrically** (count-to-infinity), 35.7% of everything we advertise,
> which a purely *relative* 10% jitter floor cannot stop. Contained by
> `flex_climb_is_loop()`. Its floor must **persist** across a withdrawal —
> v2.2.1-rc1 reset it, the destination re-floored at its inflated cost,
> the ladder resumed and the climbing share was **28.0% after vs 27.8%
> before**.
>
> Four counting traps, each of which made this look smaller or different:
> * **`linkstab`'s `SESSION_RESTART` under-reports** — it only sees uptime
>   going backwards, so a link that *vanishes* from `FL` and returns is
>   not counted. 1 reported, 7 real.
> * **Count teardown pairs as one event.** 18 vs 8 inverts the stats.
> * **PCF's `600` is its session seed, not a symptom** of what preceded
>   it. Its reported LT is exactly `5295/n` — a 16-slot ring holding one
>   big session-start sample, diluted.
> * **A quiet hour proves nothing.** `3+` arrives every 75-90 min; rc1 ran
>   63 min teardown-free without ever being asked for a table. Confirm a
>   `3+` actually happened (`tools/`-side: `/tmp/plus.py` on gw).
>
> ## Link stability — the fourth cause was the telnet port, not FlexNet
>
> **2026-09-20: the remaining ~1 s stall is a LinBPQ telnet disconnect.**
> Closing a telnet session runs `Sleep(1000)` on the main thread *while
> holding the global `Semaphore`* (`TelnetV6.c:2521`, reached from
> `TIMERINTERRUPT()` under the lock taken at `LinBPQ.c:1790`). For that
> second no port is polled and no AX.25 frame is acked — longer than
> (X)Net's entire ~0.6 s retry budget, so the peer silently drops the
> session. Proven by 214 flat-1002 ms semaphore holds, 4/4 gdb
> backtraces, and a control on production `-13`: 2 telnet closes → 2
> freezes; IR2UFV with the fix, 10 closes → 0.
>
> **Fix: `DisconnectOnClose=0` on the Telnet port.** Applied to IR2UFV
> *and to production IW2OHX-13* (which was measured freezing 1004 ms each
> time the dashboard cron telnetted in). `IW2OHX-15` has the directive
> too and Windows BPQ32 has the same main-loop shape, but its `-14` link
> is stable at 4h 39m — **exposure scales with how busy the link is**, so
> it waits for a scheduled restart.
> Read `research/link_stability_2026-09-20/TELNET_SLEEP_FREEZE.md`.
>
> Two consequences worth carrying:
> * **The "PC/Flexnet 60 s tick" was ours.** The 60 s cadence is the `FL`
>   poll interval driving the freeze, not a PCF timer.
> * **The monitoring caused most of what it measured.** `linkstab`
>   reconnects telnet every 60 s. Never quote a stability rate without
>   saying what was polling the node.
>
> ### Earlier causes, fixed in v2.2.0
>
> IR2UFV's three FlexNet links used to reset constantly, which made the
> destination table untrustworthy. Settled 2026-09-18/19 from a 22 h
> capture of all three links. **Read
> `research/link_stability_2026-09-19/` before touching advertisement
> emission or session setup** — it is the reference for both.
>
> Three causes. Two were ours and are fixed:
>
> 1. **We hung up on a slow peer.** `FRACK=3000 × RETRIES=5` = 15 s of
>    patience against 59 s stalls. `RETRIES` → 25. Our teardowns to `-4`:
>    38 / 4.9 h → 1 / 17.2 h.
> 2. **One route record per I-frame** (v2.2.0). One `'3'` per *frame*,
>    then N records, is the format — we sent one record per frame, 15 of
>    236 `PACLEN` bytes. Queue to PC/Flexnet: non-empty 80 % → 6 %.
> 3. ~~**PC/Flexnet's own 60 s teardown tick — not ours.**~~
>    **Superseded 2026-09-20** — see the banner above. The 60 s cadence
>    was our own telnet-poll-induced freeze.
>
> Plus one found during the soak and fixed in the same release:
> **unsolicited re-INIT on a healthy link.** BPQ recycles a peer's
> `LINKTABLE` slot during internal L2 maintenance with nothing on the
> wire; `FlexNet_InitSession`'s same-callsign/new-LINK path then reset
> the session and sent INIT, reseeding the peer's cost ring with a `600`
> outlier. v2.1.15's established-guard now covers that path too.
>
> **IW2OHX-4 is a separate, open problem.** It flaps against PC/Flexnet
> as well, on a link we never touched — its churn is its own, and is
> under separate investigation. Don't read it as a regression.
> **2026-09-21: it is no longer ours to measure at all.** IW2OHX-4 was
> cut back to a single FlexNet link (to `IW2OHX-12`), so neither prod
> nor IR2UFV peers with it any more. Its PC/Flexnet churn continues out
> of our view; any `-4` figure in this repo predates that cut.
>
> Measurement traps, both of which cost real time:
> * **Pin `axudp_teardown.py --local-ip`.** It defaults to the most
>   frequent *source*, so where the peer out-talks us it adopts the
>   peer's address and reports every direction backwards.
> * **Never trust a before/after taken across a link reset.** Check the
>   process pid and link uptimes first, and read a negative counter delta
>   as a restart marker, not data.

**Scope changed on 2026-09-21: production IW2OHX-13 is now a FlexNet
ROUTER**, aligned with IR2UFV — `FLEXNETTRANSIT`, `FLEXNETL2TRANSIT`,
`FLEXNETPATHFORWARD` and `FLEXNETLT3BYTE` all `YES`, and `DIGIFLAG=1` on the
AXIP port. RFC §11 (which kept production non-forwarding) is superseded by
Marco's decision that day. **`FLEXNETSSIDRANGE` is the one thing NOT aligned
and must stay `13-13`**: IR2UFV can advertise `0-8` because that is its own
callsign, whereas `IW2OHX-13` shares its base call with other live nodes on
the same mesh (`-1`, `-4`, `-12`, `-14`, `-15`), so `IW2OHX (0-8)` would
claim nodes this one does not own.

All four directives still **default to NO** in the code — router behaviour is
opted into, never inherited. Rollback to leaf is
`sudo bash /tmp/rollback-prod-leaf.sh` on gw. This is still not a
replacement for the three real routers — (X)Net, PC/Flexnet, RMNC/Flexnet.

⚠ **Production was a loop candidate**: `-14 → us → -4 → -12 → -14` was a
real cycle and `flex_climb_is_loop()` is what contains it. **The cycle was
broken on 2026-09-21** when IW2OHX-4 was cut back to its `-12` link only —
prod's sole FlexNet peer is now `-14`, and IR2UFV's are `-14` + `-12`. The
containment code stays (the topology can change back, and `-14`'s own
neighbours can still form one); what changed is that this particular loop is
no longer live, so a clean `flex_climb_is_loop()` counter is not evidence that
it works. Standing watch in
`/tmp/prod-router-watch/` on gw (rotating capture of `udp port 10093` plus
`FL` sampled every 5 min). **The same config is NOT the same change on the
two nodes** — on IR2UFV transit is inert (it never wins a cost tie, its
forwarding counters never left 0/0/0), whereas prod won immediately: `-4`'s
destinations via us went 1 → 71 and via `-12` 187 → 134 within a minute,
because `-4` has no direct FlexNet link to `-14`. **Never reason about the
effect of a transit setting from the test bed alone; check whether the node
is cheap or expensive relative to the incumbent path.** (That measurement is
historical from 2026-09-21 onward — `-4` no longer peers with either node, so
prod's transit has no `-4` traffic to win.)

Before enabling any of them on a node carrying real users: the purely
**relative** 10% advertisement jitter threshold used to be a known-open item
here, and on 2026-09-20 it was measured letting **43 of 204 destinations climb
geometrically — 35.7% of everything we advertised.** A ×1.3 ladder clears a 10%
floor on every rung. It was a real defect, but not the `-12` teardown cause it
was first read as (see the banner). **v2.2.1's `flex_climb_is_loop()` closes
it** (3 consecutive rises *and* ≥4×
the cheapest cost seen → withdraw once); the accompanying
**hold-down on transitions to infinity** is the existing poison hold-down,
which that withdrawal now feeds. Both were in RFC §13.3 and
`research/path_query_2026-09-18/LINK_INSTABILITY.md`; the measurement is in
`research/link_stability_2026-09-20/DESTINATION_EXCHANGE_CLIMB.md`. The append/contract
asymmetry that used to be listed here is resolved — it was a cross-restart
measuring artefact; compare deltas, never cumulative counters.

**FlexNet over KISS — v2.5.0 (2026-10-04).** IW2OHX-13 port 5 ↔ IR2UFV
port 3 are joined by a socat pty pair (`/usr/local/var/ax25/pty/kiss13` ↔
`kissufv`, started in `/etc/init.d/ax25`) and run FlexNet: `FLEXNET=YES` +
`FLEXNETLINK=<peer> [F<opts>]` **inside the KISS PORT block**, read by
`flex_parse_port_block_line()` (stock config.c just prints "not recognised").
Prod has `F>+`, IR2UFV `F>` — the link is private, prod traffic stays on
-14. `FlexNet_IsPeerFlexNetMapped()` / `FlexNet_PeerLinkOpts()` (bpqaxip.c)
fall back to `FlexNet_PortLinkOpts()`, so every existing gate treats a
declared KISS neighbour like an F-flagged MAP entry. **The link keeper
(`flex_port_links_keep`) is the real novelty:** on AXUDP the peer always
SABMs us; two LinBPQ nodes would wait forever. Plain AX.25 to the peer still
needs `!` (`C 5 !IR2UFV`) because NET/ROM wins over the port.
Station details: iw2ohx-gw-ops `hamradio-apps.md` §2bis.

**Windows `LinBPQ.exe` — `win/` (2026-10-08, unreleased).** Purpose: replace
IW2OHX-12's PC/Flexnet with LinBPQ-for-Windows, same callsign, same AXUDP
links and KISS COM ports, so no neighbour reconfigures. `win/build-win.sh`
cross-compiles on macmini (`brew install mingw-w64`) in ~20 s from a fresh
`git archive upstream/master` — John's Beta `LinBPQ.exe` is the same
6.0.25.41. Upstream's Windows project is `MailNode.vcxproj` (MSVC);
the kit follows its source list and defines. **6.0.26.8 deleted
`MailNode.vcxproj`** (and the other vcxproj/sln files); build-win.sh then
falls back to the VS2008 `MailNode.vcproj` (same 106 files, paths
`..\BPQSource\X.c`) and refuses a list under 100 files. Traps found on the way:
* `__try/__except` → `if(1)/else if(0)` (`win/winshim.h`), i.e. Linux
  behaviour. Upstream's `stdexcept.c` handler has **no closing brace** by
  design and MSVC `__asm` inside — replaced by `win/stdexcept.c`.
* "static after non-static": make the *forward declaration* static. Dropping
  `static` from the definition exports a duplicate `ReleaseTNC`/`GetAddress`.
* Upstream's MSVC `.lib`s (zlib/libconfig/miniupnpc) do not link → rebuilt
  from source; zlib **must** be `-DZLIB_WINAPI` (stdcall `inflate@8`).
* Upstream sources are CRLF: never anchor a fixup on `$`. `fixups.sh` demands
  exactly one match per fix, so a rebase that moves a line fails loudly.
* **Windows `rename()` refuses an existing target** — the path cache was
  saved once, never again. Fixed with `flex_replace_file()` (`MoveFileExA`);
  `run_replace_file.sh` with `WIN_HOST=iw2ohx-bpq` runs both branches, and
  the old `rename()` fails 4/10 there.
* **libconfig header must match the lib** (crash found at the -12 go-live,
  2026-10-08): upstream's `Win32bits/libconfig.h` is 1.4.9 (config_t 44 B),
  the kit links 1.7.3 (52 B) -> GetAXIPCache overran a stack config_t from
  the 2nd start on (axipcache2.cfg exists). build-deps.sh publishes the 1.7
  header to deps/include, build-win.sh puts it first + -DLIBCONFIG_STATIC.
* LinBPQ-Windows registers a FIRST vectored exception handler
  (`LinBPQ.c:1260`): ANY first-chance exception -> "Program error trapped",
  MessageBox on the desktop, `exit(0)` when dismissed. Task result 0x0, no
  WER. A diagnostic copy of LinBPQ.c logging code/addr/EBP chain inside that
  handler + addr2line on the unstripped exe (base 0x400000) found it.
* Smoke tests on iw2ohx-bpq: redirected stdout is block-buffered and lost on
  `Stop-Process`; link a constructor that `setvbuf(_IONBF)`s for the test.
  Use `$ProgressPreference='SilentlyContinue'` + `-EncodedCommand`.
Verified only to start (`FlexNet: initialized`); no live links on Windows yet.

**v2.6.0-rc1 (2026-10-08) — `FLEXNETCROSSPORT` + `FLEXNETEXTERNAL`.** Gate
for swapping IW2OHX-12 PC/Flexnet → LinBPQ-for-Windows (PCF bridged its RF
(X)Net neighbour IQ2LB to the AXUDP mesh, and held IQ2LB-6 = DXSpider on gw
as an `@` static link). New -12 is Marco's QA bed for both; draft cfg in
iw2ohx-bpq-ops `linbpq-iw2ohx12/bpq32.cfg`. Design, and what bites:
* Circuit = (user, dest, **in**-port) + `out_port`/`prev_out_port`. Returning
  frames are found by `flex_l2_find_rev()` on the port they ARRIVE on (= the
  out-port); `flex_l2_find()` alone looked them up on the wrong port.
* `flex_l2_choose_port()` decides the out-port for EVERY frame we digi, after
  extend/contract: returning circuit > forward circuit > external > neighbour
  > stay. Only acts with `FLEXNETCROSSPORT` or an external involved, so the
  off case is v2.5 byte-for-byte (pinned by test_crossport).
* Adjacent-on-another-port needs a circuit too (`flex_l2_note_adjacent`):
  an RF user's replies cannot be routed from the neighbour table.
* Digipeat() with toPort skips DIGIFLAG — checked in choose_port instead.
* One neighbour on two ports (IQ2LB on both KISS ports): arrival port wins,
  else cheapest link (`flex_l2_peer_port`).
* Externals live in FlexNetLocalCalls[] with `ext_port`; `FlexNet_IsLocalCall`
  must stay FALSE for them or L2Code delivers to a non-existent APPLICATION.
  Need FLEXNETTRANSIT+L2TRANSIT (else state NOFWD, not advertised).
* Also fixed: own path probes went to the first session on the dest's port.
* **Never offer a neighbour its own callsign** (flex_expected_rtt): split
  horizon only drops routes learned FROM it. Found on the first live run —
  IR2UFV gave -13 `IW2OHX 13-13` learned via -14, -13 installed it at 2005.
  (X)Net never does it; IR2UFV had been doing it to -12 on one port too.
Unit: test_crossport (35), test_external (27), test_link_opts (85); mutations
verified to fail them. **Live on IR2UFV 2026-10-08** (FLEXNETCROSSPORT YES,
flexdebug): `C IW2OHX-13 IR2UFV` from -14 crosses AXUDP 2 <-> KISS 3, 14/14
frames; research/crossport_2026-10-08/. Not yet live: externals, RF (X)Net.

The sibling `flexnetd` is the **protocol reference implementation** — cross-check
wire formats there. A live capture outranks both.

## QA — `qa/` (station test harness, 2026-10-12)

Every release is gated by a QA campaign: `qa/PLAYBOOK.md` (principles,
check catalogue, triage → bug → fix loop), driven only through `qa/qa.sh`
and the `flexnet-qa` skill. Fixed profiles (`smoke` 1 h / `standard` 6 h /
`soak` 24 h), fixed offsets from a convergence-gated T0, scorecard with
GO / CONDITIONAL / NO-GO. Results in `research/qa_runs/<run-id>/`, trend in
`qa/history.csv`. Don't poll the nodes while a campaign runs.

## This repo is an overlay, not a fork

It holds only the files that differ from upstream `g8bpq/linbpq`
(remote `upstream`), rsynced on top of a full BPQ32 source tree at build time.

| Ours only (new) | Modified from upstream |
|---|---|
| `FlexNetCode.c` — the FlexNet implementation | `Cmd.c` (`V`, `FL`, `D` commands; v2.12 `FlexNet_NetromConnectFailed` + `FlexNetCSkipNetrom`; v2.14 `FlexNet_NetromDestCost` + CBYCOST branch in CMDC00, `LISTEN -P`), `cMain.c` (v2.14: one check in `DoListenMonitor`, `L4->LISTENPID` vs `MonFramePID`) |
| `flexnet_l3.c` / `flexnet_l3.h` | `L2Code.c`, `asmstrucs.h`, `bpqaxip.c`, `makefile`, `HTTPcode.c` (v2.11.5: two NULL guards only, patch 0002), `Moncode.c` (v2.11.6: `DISPLAYIPDATAGRAM` rewritten, callers pass bytes present; v2.11.7: `DISPLAYFLEXNET` for PID 0xCE + `DISPLAYOTHERPID` default, output capped at `MON_CE_BUDGET` 600 because the smallest caller buffer is 1000), `L4Code.c` (v2.12: one hook in `L4CONNECTFAILED` → `FlexNet_NetromConnectFailed`, FLEXNETCFALLBACK) |

`patches/` holds stand-alone fixes to **stock** LinBPQ paths (0001 = L2
connect to an aliased APPL queued the first 12 chars of the alias instead of
the APPL name → Telnet `ATTACH` aliases fail via L2/FlexNet; issue #1,
2026-10-02; **live A/B passed on IR2UFV the same day**, see
`research/patch0001_2026-10-02/LIVE_TEST.md`; **folded into the overlay in v2.3.1**). A patch is not in the overlay until a release folds it in;
the upstream variant is CRLF and protected by `.gitattributes`.

Those modified files (nine since v2.14: `cMain.c` joined) are the **entire upstream-rebase conflict surface** —
the weekly upstream watcher flags exactly these. Everything else in a build
tree comes from upstream untouched.

## Commands

```bash
./sync-and-build.sh all         # production build (what prod runs)
./sync-and-build.sh flexdebug   # adds -DFLEXNET_DEBUG=1 (wire trace)
./sync-and-build.sh all EXTRA_CFLAGS=-DFLEXNET_PROD=1   # silent prod build
```

Two-stage sync: macmini → `iw2ohx-gw:…/linbpq-flexnet` (mirror, `--delete`),
then overlay → `…/linbpq-build/` (**no** `--delete`, so untouched upstream
sources survive), then remote `make`. **Never edit the remote trees** — stage 1
mirrors with `--delete` and will erase the work.

**Switching between `flexdebug` and `all` needs a `clean` first.** The
targets *assign* `CFLAGS`, so every `.o` carries the flags of whichever
target built it — and `make` then sees those objects as up to date and prints
`Nothing to be done for 'all'`. A prod build issued straight after a debug
build is the debug build, relinked, with no warning. Run
`./sync-and-build.sh clean` between flavours and check the flavour on the
binary, not on the make output.

Three compile-time switches, and the way to set them is not obvious:

- `FLEXNET_DEBUG=1` — `FlexNet_Log()` to `/tmp/flexnet_axudp.log` + verbose
  console. Use the **`flexdebug` target**, and switch back before tagging.
- `FLEXNET_PROD=1` — silences all informational console output. Pass via
  **`EXTRA_CFLAGS`**, never `CFLAGS+=` on the command line: `all:` and
  `flexdebug:` *assign* target-specific `CFLAGS`, so a command-line `CFLAGS`
  is overridden and silently does nothing. Only `EXTRA_CFLAGS` is appended.
- A silent prod build therefore looks identical whether or not the flag took.
  Verify with `strings <binary> | grep -c 'FlexNet: '` — measured at
  v2.5.0, **5** on the silent build against **96** on `flexdebug`. The
  five that survive are deliberate operator warnings, bare `Consoleprintf`
  by RFC §15 Q4 design, not chatter: `advertised[] full`, v2.3's
  `WARNING local call … NOT advertised` and `WARNING BBS=0`, and v2.4's
  `MAP … unknown link option` (in `bpqaxip.c`) and v2.5's `port %d: %s`
  (`flex_port_warn`, every KISS-config complaint). v2.13 adds a sixth,
  `flex_cfg_warn` (table-size directives, out-of-memory). Deploy gates use `≤ 6`. `/tmp/flexnet_axudp.log`
  also survives in `.rodata` on a silent build — `flexlog_open()` is still
  compiled, but `FlexNet_Log()` returns on `!FLEXNET_DEBUG` before calling
  it, so the file is never opened. Do *not* grep for `FlexNet_Info`: it is a
  macro, so it never reaches the binary and that check cannot fail.

## Live traps

- **`FLEXNETTRANSIT` compiles to `FALSE`** (`g_flexnet_transit_enabled`,
  `FlexNetCode.c`) — the §15 Q2 supersession of 2026-09-14, **shipped to
  production with v2.2.1 on 2026-09-21**. Transit is opted into, never
  inherited by omission. Both live cfgs still carry an explicit value and
  should keep it: an explicit line is what makes a node's role readable
  without knowing which build it is running. Don't reason from the compiled
  default about what a *deployed* node is doing.
- **v2.2.0 D1-D3 (was rc4), 2026-09-17** — `FlexNetAdvertised[]`,
  `flex_advertise_check()`, the per-peer token buckets, poison-reverse with
  hold-down and `learned[]` ageing are all in, and rc2's cap+cursor block is
  gone from `flex_send_own_routes`. What is still open is in RFC §13.3, and the
  two that will bite are: **poison-reverse can undo itself** (peers echo our
  withdrawal and we re-learn it — this made a count-to-infinity phantom), and
  **advertising a route we cannot carry creates a black hole** ((X)Net never
  sends CREQ; it digis and expects L2 routing, so `FLEXNETL2TRANSIT` is what
  makes a multi-hop advertisement honest).
- **`DIGIFLAG=1` is required on the port** for any advertised route to actually
  be carried. Without it the routes install on peers and every connect fails.
- **`README.md`'s banner must track `FLEXNET_VERSION_STR`** — it had drifted to
  v2.1.38 against a v2.1.42 constant. Check both in the same commit.
- **Two capture traps that silently produce an empty pcap** (both hit
  2026-09-17, cost ~40 min):
  1. `tcpdump` drops privileges to the `tcpdump` user, so it **cannot
     overwrite a pcap a previous run left behind** — it exits
     immediately with `Permission denied` into its own stderr log while
     the caller sees a stale file of the old size. Always write to a
     fresh path, and prove it is *writing* (size grows) rather than
     merely alive.
  2. `pgrep -f 'tcpdump.*<port>'` **matches the waiter's own command
     line**, so `until ! pgrep -f 'tcpdump.*10075'; do sleep; done`
     never terminates and reports the capture as running forever.
     Match the process name (`pgrep -x tcpdump`), not a pattern that
     appears in your own argv.
  `tools/capture-steady.sh`-style scripts should do both checks; a
  capture that reports "running" is not evidence that it is recording.
- **v2.3 local calls touch L2, not just the advertisement.** The type-7
  answer for a `FLEXNETLOCAL` call is `[asker, us, LOCAL]`, so peers connect
  `user>LOCAL via NODECALL` with us as the last unrepeated digi.
  `FlexNet_IsLocalCall()` in `L2Code.c`'s digi loop delivers that frame
  instead of repeating it, and `FlexNet_MarkLocalDigi()` (in
  `SETUPNEWL2SESSION` and `L2SWAPADDRESSES`) keeps `NODECALL*` repeated in
  every reply — BPQ's reversal clears H-bits. Both are no-ops unless the
  local list names the call. Pick a test call against NET/ROM `NODES` as
  well as FlexNet `D`: `IW2OHX-9` looked free in FlexNet and is `CNVMI`.
- **v2.4 per-link options live in `g_link_opts[]`**, parallel to
  `FlexNetSessions[]` (not in the struct — it is defined twice). Set in
  `FlexNet_InitSession` from the MAP entry and re-polled every 5 s by
  `flex_link_opts_poll()`. Source-side options (`- ! > =`) act in
  `flex_expected_rtt()`; `=` as a target and the climb guard's
  penalty-free view act in `flex_advertise_check()`; `+` for the D table in
  `flex_dtable_merge()`. learned[] keeps the RAW cost — adding `+` there
  too would count it twice. LinBPQ cannot re-read AXIP MAP lines live, so
  on this platform options change only with a restart.
- **v2.5 — what the first LinBPQ↔LinBPQ link exposed** (all apply to
  AXUDP too, they were just invisible against (X)Net/PCF):
  1. *KA echo loop*: we echo every KA, so does another LinBPQ → 13093 KAs
     in ~3 min. `flex_ka_should_echo()` echoes once per 60 s per session
     to non-PCF peers; PCF untouched (its cost probe times our echo).
     flexnetd still echoes unconditionally (spec §13.3 deviation).
  2. *Adoption*: `FlexNet_TryAdoptSession` silently continues a session
     across a SABM (PCF AXIP cycle). For a FLEXNETLINK peer that SABM means
     it restarted → we now `FlexNet_CloseSession` + fresh INIT.
  3. *D-table next hop ignored our own link cost* (`flex_dest_cost_here`).
  4. *Cross-port advertising*: `flex_expected_rtt()` refuses sources on
     another port — L2 forwarding cannot change port. Cross-port transit
     is still a roadmap item.
  `D <call>` `route:` lines can show a stale path from the on-disk path
  cache after a topology change — check the peer's own `D` before chasing.
  ASan unit runners do not start on the Pi (39-bit VA): run them on macmini.
- **"Connected" is `L2STATE >= 5`**, as BPQ itself tests it: 6 is
  connected with a REJ outstanding. v2.6.0 tested `== 5` and re-created
  FlexNet sessions under live links after one lost frame (QA B-5).
- **(X)Net never advertises its own call to its neighbour** and enters a
  neighbour as `<link SSID>-<INIT max>`; the entry we create for a
  neighbour is therefore the only way our other peers learn it — never
  stop offering it (QA B-3, a reverted first attempt). Learned routes
  have no lifetime; (X)Net answers a mid-session `3+` with a partial
  batch (QA B-1). See `research/qa_v2.6.0_2026-10-11/`.
- **The IR2UFV trace has time-only stamps and spans days**: slice from
  the last `PATH-CACHE-LOAD` before any time-range filter; two QA
  findings were retracted for this. Since 2026-10-16 gw rotates it
  nightly (`copytruncate`, iw2ohx-gw-ops `logrotate/`), so that marker
  may be in `.log.1` — and the live file holds at most ~a day.
- **`FL` `Parser:` line** (`g_parse_stats`, unknown CE + malformed
  PATH-REQ/REP/L3RTT) is a footer on purpose: pr-digi-mcp's `_BPQ_FL`
  regex is positional, so a new *column* breaks `bpq_flexnet_links`, the
  station dashboard and `qa/qa_lib.py` unless all three parsers change
  with it. Parser counters: 0/0 across both debug logs on 2026-10-16
  (incl. the 141 MB pre-rotation trace) — a live non-zero has not been
  seen. The one column added since, **`Q/T`** (2026-10-25,
  `our_link_time`, 100 ms ticks = (X)Net `L` unit, `-` until
  `lt_sample_count > 0`), went in with the parsers making it optional.
  `FL` `LT` is the PEER's report (-14 sends `10\r` → `0.0s` while its own
  `L` shows Q/T 3) — never read it as (X)Net's Q/T.
- **v2.9.0 `FL` opens with an (X)Net-`L` clone** (`flex_fl_link_table`),
  Q/I/F rows, widths fitted byte-for-byte to live -14 output
  (`tools/unit/test_fl_table.c`). Its rows start `NN:CALL`, which none of
  the three positional parsers match, so the FlexNet table below kept its
  rows and only its `Q/T` header became `Own`. (X)Net's `Q/T` for I/F =
  round-half-up((own + peer) / 2), F floored at 1 — fitted 9/9 on -14's
  `L` 2026-10-25; `rtt` = own/peer. Since **v2.9.1** our type-1 frames
  carry `our_link_time` (`flex_wire_lt_value`) to non-PCF peers once
  `lt_sample_count > 0`; PCF peers and unmeasured sessions still get the
  fixed `FLEXNET_WIRE_LT` 5 (PCF's link.ts depends on it, v2.1.28).
  `flex_peer_is_pcf()` is TRUE until the first KA, so a fresh session
  sends 5 regardless. `rxq`/`rr+%` come from two new LINKTABLE counters
  (`framesRXrepeated`, `pollsTXed`) in `L2Code.c`, zeroed next to the
  `hookL2Session*` calls (Events.c is not in the overlay).
  **Bare `FL` = overview ONLY; `FL +` = overview + everything else**
  (Marco, 2026-10-25). Every scripted reader must send `FL +`: pr-digi-mcp
  `bpq_flexnet_links`, dashboard `collector.py`, `qa/qa_lib.py`,
  `qa_run.py`, `tools/linkstab.py`, `tools/quad-watch.py` all switched.
  Pre-v2.9.0 builds ignore CmdTail, so `FL +` is safe fleet-wide.
- **`FLEXPROBE` is sysop-only by position, not by code**: `Cmd.c` gates every
  `COMMANDS[]` entry before `PASSWORD` (`PASSCMD`, set in `cMain.c`), so the
  entry must stay in that block. Results live in `FlexNetSysopProbes[]`,
  linked from a probe slot by the 1-based `sysop_ring` (0 = background, so
  the slot's memset keeps it so). Live 2026-10-16: base SSIDs answered, an
  unused SSID inside the range (`DB0FAA-3`) timed out 2/2.
- **v2.12 (2026-12-08)**: `FLRESET` sends init + KA + whole table at
  once — (X)Net -14 and WAMPES do NOT answer a mid-session init with an
  init (spec §5.3.9), so waiting is useless; `g_reset_tx[]` (parallel
  array) only marks a LinBPQ answer so it is not re-answered.
  `FLEXNETCFALLBACK`: `L4CONNECTFAILED` → `FlexNet_NetromConnectFailed`
  (Cmd.c) runs `C <call> [S]` via `DoTheCommand` with `FlexNetCSkipNetrom`
  set. Test right after a restart may miss: FlexNet table still empty
  (`CFALLBACK: … flexnet-port=0` in the debug trace). SABM collision:
  `FlexNet_AcceptSabmCollision` in L2Code's SABM-on-existing-link path,
  state 2 + no circuit + FlexNet peer → `L2SABM`. Live harness:
  `tools/fake_l2_peer.py` (collide + NET/ROM blackhole on one UDP port);
  evidence `research/v2.12_2026-12-08/LIVE_TEST.md`.
- **v2.12.1 split horizon (2026-12-21)**: `flex_advertise_check` used to block a
  dest to any peer that ever reported it (`flex_learned_has`), so -4 never
  gave -14 IQ2LB 4-5 (19 via RF) and -14 sat at 2002 on its `+` backup link.
  Now `flex_split_horizon_lets_through()`: offer when `2*expected < peer_rtt`,
  or the peer withdrew (infinity) after we told it. `expected <= 0` (cost-0
  withdrawal) never passes. Unit: `tools/unit/run_split_horizon.sh` (31).
- **v2.13 (2026-12-23) — tables are heap, sized at start-up.**
  `FlexNetSessions`, `FlexNetDests`, `FlexNetLearned`, `FlexNetAdvertised`,
  `FlexNetL2Transit` and the per-session parallel arrays (`g_link_opts`,
  `g_ka_echo_at`, `g_reap_bad_since`, `g_nbr_entered`, `g_reset_tx`) are
  pointers set by `flex_tables_alloc()` in `FlexNet_Init`; the limits are
  `g_flex_max_sessions/dests/routes/circuits` and are **0 until then**, so an
  entry point running before init sees empty, full tables. Never `memset` a
  learned/advertised state struct: `routes`/`advs` point into one shared block
  — use `flex_learned_clear()` / `flex_adv_clear()`; adoption swaps structs.
  Never `sizeof()` a table. Unit tests that declare these arrays need
  `g_flex_max_*` (`unit_learned_store.h` binds learned storage).
  `FLINK` (`FlexNet_CmdLink`): AXUDP side in `bpqaxip.c`
  (`FlexNet_AXIPMapAdd/Del/Get`). The resolver thread walks `arp_table[]`
  without a lock, so DEL never moves entries: a runtime entry becomes a
  `FlexNetFree` slot (zero callsign) reused by the next ADD; a cfg entry only
  loses F. AXIP sends a frame for a call with no MAP entry to the **first F
  neighbour** ("no ARP match → fallback"), so the entry must outlive the
  link: **DEL must also drop a pending L2 link** (keeper SABM run went to -14,
  found live on rc1), and a runtime entry is only marked `FlexNetDying` (F
  off, address kept) so the DISC and its retries reach the station; the
  `g_flink_purge[]` list, polled from `FlexNet_Timer`, frees the slot
  (`FlexNet_AXIPMapPurge`) once no link of ours to it is left (≥2 s, cut
  after 180 s; one carrying a user circuit waits). A re-ADD revives it. The
  first v2.13.0 build freed the slot at once and its DISC went to -14
  (found in the post-deploy test, 2026-12-23). BPQ upper-cases the command line, so host
  names arrive upper-case (harmless for DNS).
- **Debug trace self-rotates (v2.13.1)**: `FlexNet_Log` →
  `struct FLEX_LOGFILE` g_flexlog; `FLEXNETLOGSIZE` MB (default 20, 0 = off)
  / `FLEXNETLOGKEEP` (default 2). Close BEFORE rename (Windows cannot rename
  an open file) and binary mode (text mode CRLF made the byte count drift) —
  both only failed on Windows: run `WIN_HOST=iw2ohx-bpq
  tools/unit/run_logrotate.sh`. Byte count re-synced from `ftell` before
  rotating, so gw's logrotate `copytruncate` does not trigger an early
  rotation — but both write `.1`/`.2`. **Live on IR2UFV (flexdebug) since
  2026-12-24 14:00**; the gw logrotate rule and its `host-tmp.conf` drop-in
  were removed in the same deploy (Marco's decision; iw2ohx-gw-ops 30f6ad6).
  Don't reinstate logrotate for this file. Each file
  now opens with a dated `LOG-OPEN` line (helps the time-only-stamp trap).
- **v2.14 (2026-12-29)**: `FLEXNETCBYCOST` (default YES) — CMDC00's NET/ROM
  callsign match asks `FlexNet_NetromDestCost(Dest)` (route picked as
  `ACTIVATE_DEST` would: active, else INP3[0] if PREFERINP3, else NR[0]) and
  `FlexNet_RouteCost(axcalls)` (no FindRoute cache side effect); FlexNet only
  if strictly cheaper, then `break` falls to the existing FlexNet block. INP3
  STT is one-way 10 ms → cost (2*STT+5)/10. Quality → hops × FLEXNETCHOPCOST
  (192/256 decay). Alias and service connects never compared. Live check:
  `C DK0WUE` on -13 answered `Connected to DK0WUE` (FlexNet; NET/ROM answers
  `ALIAS:CALL`). Silent build logs nothing; flexdebug logs `CBYCOST:`.
  `FLEXNETREGISTER`: worker thread via `OpenHTTPSock` + `g_reg` hand-over
  under `Semaphore`; poll in `FlexNet_Timer`. `flex_parse_bool_line` returns 1
  on a longer keyword (FLEXNETREGISTERHOST matches FLEXNETREGISTER), so the
  HOST/INFO lines are parsed BEFORE the bool. First report at +120 s comes
  before -14 relinks (~3 min), so counts are low until the next day's report.
  Server: `registry/` on gw :8780, Apache port-80 exemption for
  `/flexnet/register` (markers `BEGIN flexnet-registry`). `LISTEN -P`:
  `TRANSPORTENTRY.LISTENPID` (appended at the end of the struct).
- **v2.14.1 (2026-12-30)**: a bare call is **SSID 0**, never "any SSID" —
  ConvFromAX25 never writes `-0`, so `C IQ2LB` arrives as `IQ2LB`. Read as
  any, it took the IQ2LB 6-6 external (cost 2) and CBYCOST beat NET/ROM with
  it. `flex_find_best_dest(…, -1)` survives only as D's display fallback.
  `flex_dest_reelect_all` (30 s, transit only, never withdraws) keeps D rows
  in step with link-time drift: rows used to move only on peer records while
  `flex_expected_rtt` advertises at live link times, and the gap made a
  -14/-4 L2 loop for IQ2LB 0-3 (-4 forwarded via -14 and offered -14 the
  direct 18). Check both sides with `D <call>-0 *` on each node.
- **v2.15.0 (2026-12-31, folds the unreleased v2.14.2) `D` T=**: a neighbour's offer already includes its
  link time to us ((X)Net adds the Q/T of the link it advertises on; we add
  ours in `flex_expected_rtt`), so D shows `e->rtt` as received. Only a
  neighbour's own row (entered at cost 1) shows the link Q/T
  (`flex_dest_shown_cost`, same `flex_fl_qt_avg` as FL). A first attempt
  added own link time to every row and double-counted: right after a relink
  (X)Net's Q/T is (1+600)/2 = 301, so its offers are inflated for minutes.
  Same release: D's `route:` uses a cached chain only if `path_hops[0]` is
  the current `via_callsign` — -4 showed `-14 T=1` routed via IQ2LB, a chain
  probed while the -14 link was still down after a restart. (The peer-answer
  path already treats a direct neighbour as one hop.)
- **v2.15.0 (2026-12-31) cost convention**: (X)Net SENDS T + its own rtt on
  the OUTGOING link and takes offers as received (captured, research/
  cost_convention_2026-12-31/). We used to add our rtt on the INCOMING link
  (send and elect), so a linbpq<->linbpq link was in nobody's cost. Now one
  function, `flex_offer_cost` (offer as received; neighbour's own row = link
  Q/T), drives election, D and CBYCOST; `flex_expected_rtt` adds
  `our_link_time` of `peer_idx` after the source loop. `flex_dest_cost_here`
  is gone. Trap: (X)Net `D <dest> *` negatives are NOT the wire value.
- `ConvFromAX25()` writes **more than 10 chars**. Normalised-callsign buffers
  are `char buf[20]`, never `char buf[FLEXNET_MAX_CALLSIGN]` — a real overflow
  was fixed from getting this wrong.

## Versioning and release

Two constants at the top of `FlexNetCode.c`:

- `FLEXNET_VERSION_STR` (currently `"v2.15.1"`) — user-facing, shown by `V`.
  Bump every release, **including version-string-only releases**: the string
  tracks the upstream baseline even when nothing functional changed.
- `FLEXNET_VERSION_PROTO` (currently `"linbpq-1.9"`) — wire-visible identity in
  the L3RTT version slot. Bump only when that identity changes; peers may key
  off it.

**Every release also updates the node MOTD/CTEXT** to the installed version, on
both the production node and the test instance. Never put "Digipeater" in that
string — this node is not a digipeater. Full release checklist: `CONTRIBUTING.md` § Releases.
Don't tag until production has run cleanly.

## Hard rules

1. **Capture first, then code.** Never guess a wire format; derive it from a
   capture of real peers and re-verify with a fresh capture after deploy. For
   forwarding questions run a **dual-port capture** — a shared QSO key across
   both captures is the only proof a frame propagated rather than being
   answered locally.
2. **Cite every wire constant** — a `flexnetd` file:line, a captured frame, or
   the spec. Otherwise it's a guess and stays out of the code.
3. **Observation language in public artefacts** (`CONTRIBUTING.md` § Wire-protocol
   discipline): "captures show…", "observed on the live network…" — never claims
   about a peer's internal code paths, offsets or executables.
4. **Don't add warnings; you can't yet demand zero.** The `makefile` is
   upstream's and enables **no** warning flags at all, so a clean
   `./sync-and-build.sh all` proves nothing. Measured with
   `-Wall -Wextra -Wshadow`: `flexnet_l3.c` is **clean (0)**, `FlexNetCode.c`
   has **52 pre-existing** warnings (measured v2.2.4 and v2.3.0 alike) (`-Wpointer-sign` from `ConvFromAX25`
   callers, plus shadow/unused). Check your own change in isolation:
   `gcc -DLINBPQ -MMD -g -fcommon -Wall -Wextra -Wshadow -c -o /tmp/w.o <file>`
   in the build tree, and leave the count no higher than you found it.
   Keep `flexnet_l3.c` at zero. Otherwise the global C rules hold: fixed-width
   `stdint.h` types for anything on the wire, `stdbool.h` for booleans, no
   `strcpy`/`strcat`/`sprintf`/`gets`.
5. **Test both directions.** CE type-6/7 is symmetric: an originator-role test
   (we send, peer replies) does **not** cover the target role (peer sends, we
   reply). A TX-side-correct format has shipped with an accidentally-correct
   parser before.
6. Comments default to **none**; comment the *why* — an invariant, a wire
   constraint, a captured-byte observation. Never narrate the *what*.

## Deploy

Kill the running binary first (`cp` over a running image fails `Text file
busy`), copy, relaunch detached. **Relaunch with the absolute path**
(`nohup /home/bpq-ufv/linbpq &`, not `cd /home/bpq-ufv && nohup ./linbpq &`):
the documented kill recipe matches on the full path, and a `./linbpq` argv[0]
makes `pkill -9 -f /home/bpq-ufv/linbpq` silently match nothing — so the next
deploy would install over an instance that is still running. linbpq runs as root, so the `setcap` lines in
`makefile` are moot for the deployed binary. The production and test instances
live in **different directories with different telnet/AXIP ports** — always
kill by full path, never a bare pattern that would take both down.

## Documentation set (product docs — keep them product docs)

Marco's rule, 2026-09-29: the public docs are **product documentation, not a
diary**. No station callsigns (IW2OHX-x, IR2UFV, …), no per-node test
narratives, no dated investigation logs in them — examples use fictional
calls (`NODEA`, `NODEB-2`, `USER-1`, `DEST`, `BBSX`). The diary lives here,
in `research/` and in memory.

- `README.md` — install + parameter reference + commands. Banner version must
  track `FLEXNET_VERSION_STR`.
- `RELEASE_NOTES.md` — one entry per release: what changed, upgrade notes,
  wire impact. Replaces the old `RELEASE_HISTORY.md` (in git history).
- `ROADMAP.md` — short: next release, unscheduled candidates, out of scope.
- `PROTOCOL_SPEC.md` — RFC-style interoperability spec for other
  implementers. Update it whenever a capture teaches something about the
  wire; §14 lists open questions. (Code comments citing "PROTOCOL_SPEC §2.6"
  refer to the old flexnetd numbering — route exchange is now §8.)
- `CONTRIBUTING.md` — overlay/rebase, tests, conventions, release steps.
  Replaces `AGENTS.md`. `RFC_TRANSIT_ROLE_V2.md` and `QUICK_WINS.md` were
  removed 2026-09-29 (in git history; code comments still cite "RFC §N").

## Deeper material — read on demand, not by default

- `research/` — wire-level investigations, indexed in `research/README.md` by
  what each one settled. Start there for any advertisement or session question.
- `tools/` — capture and query helpers (`xnet_agent.py`, `analyze_dual_capture.py`,
  `bpq_d_query.py`, `d_count_marks.py`, soak checks). Composable scripts, not a
  framework; extend as the question demands. For routing bugs reach for
  **`quad-watch.py`** first: it samples IR2UFV, -14, -4 and -12 within seconds
  of each other and cross-checks their tables, because a distance-vector
  inconsistency is a disagreement *between* two tables and is invisible from
  either end alone — which is why the single-sided `pcf-watch.sh` never found
  one.
