# Research index

> **Engineering archive, not product documentation.** These are the
> dated captures and analyses from the development of linbpq-flexnet,
> taken on the author's own test network. Conclusions that held up are in
> [`../PROTOCOL_SPEC.md`](../PROTOCOL_SPEC.md) and
> [`../RELEASE_NOTES.md`](../RELEASE_NOTES.md); read those first. Some
> documents here reference files that have since been removed or
> renamed (`RFC_TRANSIT_ROLE_V2.md`, `RELEASE_HISTORY.md`,
> `QUICK_WINS.md`, `AGENTS.md`) — they are in the git history.

Wire-level investigations behind the implementation. Each entry says
what it settled, so you can tell from here whether you need to open it.

**Hard rule for everything in this directory: capture first, then code.**
Never guess a wire format — derive it from a capture of real peers and
re-verify with a fresh capture after deploying.

## Current

| Investigation | Settled |
|---|---|
| [`v2.12_2026-12-08/`](v2.12_2026-12-08/) | v2.12.0-rc1 live tests on IR2UFV with `tools/fake_l2_peer.py`. **SABM collision A/B**: v2.11.7 UAs the neighbour's crossing SABM and stays half-open (init ignored, SABM every 3 s for 128 s); rc1 takes it as the connection, session up in 40 ms. **FLRESET**: (X)Net -14 and WAMPES do NOT answer a mid-session init with an init (-14: records + KA + LT, 12 of 126 records; WAMPES: L2 RR only) → reset sends init + KA + whole table at once (spec §5.3.9). **C fallback**: staged NET/ROM blackhole, `Failure with … over NET/ROM - trying FlexNet` then `Connected to IW2OHX-4` 50 ms later; a run right after a restart missed (FlexNet table still empty). |
| [`release_v2.11.4_2026-11-22/`](release_v2.11.4_2026-11-22/) | v2.11.3/v2.11.4 release record: `LOCALS`, range APPLICATION calls in `FL +`/`D`, alias `S` dropped for direct APPLCALL connects (live test from IW2OHX-1: `B` → `*** reconnected to IW2OHX-1`). Tag + GH release without a QA campaign; bulletin text sent to BPQ.WW #1749 / AX25.WW #1750. |
| [`xnet_capture_2026-11-17/`](xnet_capture_2026-11-17/) | v2.11-cycle capture on live (X)Net -14 against IR2UFV (`LIVE_TEST.md`; pcap local only). **`ro flexnet reset` = a type-0 init on the live session** (no DISC/SABM); v2.10.1 already answers it (`peer re-INIT answered`). **Link removal = init + DISC, then cost `0` (not `60000`) to the other neighbours** — linbpq-flexnet's rtt0 skip kept the lost destination as a phantom on -13; no cost-0 refresh round after init was seen. Then a live count-to-infinity through remote routers (0→174 in 15 min, no infinity), made longer by a `+` link (2001 loses to the ghost). (X)Net accepts **one** option character per link. Also the reference output of (X)Net `D <call> *` for v2.11. |
| [`range_relay_2026-11-03/`](range_relay_2026-11-03/) | v2.10.0-rc1 live A/B on IR2UFV: a `FLEXNETEXTERNAL` inside the node's own `FLEXNETSSIDRANGE` is forwarded (v2.9.2 refused it). **Wire finding: (X)Net connects an SSID of a neighbour's range directly (`USER -> CALL-n via ITSELF*`), no path query, no digi slot for the neighbour** — hence the range relay (spec §10.7). `tools/axudp_responder.py` is the throwaway AXUDP test station. `BPQ32_CRASH.md`: a stock BPQ32 application host crashed (`bpq32.dll` 0x150ca3) ~150 s after start whenever its relay port was AXUDP+DONTCHECKSOURCECALL or KISS-over-UDP, with or without traffic — relay into BPQ32 abandoned; rc2 = single-digi leg. |
| [`link_stability_2026-09-20/`](link_stability_2026-09-20/) | **Start here.** Two causes, found the same day. `TELNET_SLEEP_FREEZE.md`: closing a telnet session makes LinBPQ `Sleep(1000)` on the main thread holding the global semaphore (`TelnetV6.c:2521` under `DisconnectOnClose`), freezing all AX.25 for a second — fixed with `DisconnectOnClose=0`, and it also corrects the "PC/Flexnet 60 s tick" (that cadence was our own `FL` poll). `DESTINATION_EXCHANGE_CLIMB.md`: with that fixed the `-12` link still recycled every 70-87 min — 43 of 204 destinations were climbing geometrically (count-to-infinity), 35.7 % of everything we advertised, which a *relative* 10 % jitter threshold cannot stop. Also records the teardown **pairing** (18 teardowns = 8 real), that PC/Flexnet initiates 100 % of them, and two plausible hypotheses the data killed. **`V2_2_1_OUTCOME.md` is the verdict — read it before re-opening this:** the `3+` defects are fixed and verified, and the `-12` teardown is **not** fixed (23 of 23 inbound `3+` still end the session, 0.83/h before against 1.12/h after). It also carries the rc1/rc2/rc3/v2.2.1 cutover timestamps for slicing the captures, and names the one thing never yet tested: what PC/Flexnet does with a *correct but large* answer. |
| [`link_stability_2026-09-19/`](link_stability_2026-09-19/) | Two defects found and fixed in v2.2.0 — one route record per I-frame, and unsolicited re-INIT on a healthy link. Also documents what is *not* fixed: ~~PC/Flexnet's own 60 s teardown tick~~ (**that reading was wrong** — the 60 s cadence was our own `FL` poll driving the telnet freeze, and the 70-87 min cycle follows the peer's `3+`; see the 09-20 entry), and IW2OHX-4's independent flapping. Its follow-up `POLL_BUDGET_AND_STALLS.md` covers the post-`-4`-removal watch: (X)Net's 0.6 s retry budget vs our rare ~1 s stall. |
| [`link_stability_2026-09-18/`](link_stability_2026-09-18/) | Who tears down each link, from the wire. Split the problem into two unrelated faults and proved the `-4` `RETRIES` fix. Superseded in conclusions by the 09-19 work, still the reference for the teardown census method. |
| [`qa_v2.6.0_2026-10-11/`](qa_v2.6.0_2026-10-11/) | **v2.6.0 QA pass 1**, all six FlexNet nodes. Reachability good (LinBPQ D tables cover 100 % of `-14`'s, 19/21 connects first try, far-end banner in 0.1-0.5 s). Bugs: **B-1** the 3600 s `learned[]` age prune withdraws stable routes every hour ((X)Net only sends on change) - 139 prunes/h on IR2UFV, `-4` loses routes for 1-11 min, proven end to end; **B-2** the D table never ages (orphans after a reap, entries the peer no longer holds); **B-3** the synthetic neighbour row (`IR2UFV 0-0`) clobbers the neighbour's own range (`0-8`) downstream; **B-4** `FindRoute` first-match; **B-5** (open) sessions re-created under a live L2 on the silent nodes - reaper runs at 10 Hz and counts REJ-sent state 6 as dead. Improvement: NET/ROM always beats FlexNet in `C`, no fallback (IR1UAW-10). Tools: `qa_snap.py`, `qa_diff.py`, `ufv_log_bench.py`, `conntest.py`. |
| [`crossport_2026-10-08/`](crossport_2026-10-08/) | v2.6.0-rc1 `FLEXNETCROSSPORT` on IR2UFV (AXUDP port 2: (X)Net `-14`, PC/Flexnet `-12`; KISS port 3: LinBPQ `-13`). `C IW2OHX-13 IR2UFV` from `-14`: SABM to DISC/UA, every frame crossing 2→3 as `circuit` and back 3→2 as `returning`, chain `[IW2OHX-14* IR2UFV]` / `[IR2UFV* IW2OHX-14]`, 14 frames = 14 decisions. Found and fixed: a neighbour offered a route to **itself** learned via a third one (`-13` installed `IW2OHX 13-13` at 2005); (X)Net never does it, and IR2UFV had been doing it to `-12` on the same port too. Open, not ours: `-13`'s path cache holds `IW2OHX 4-4` → `IR2UFV IW2OHX-13` from before the test. |
| [`link_opts_2026-10-02/`](link_opts_2026-10-02/) | v2.4.0 per-link routing options field test on IR2UFV (peers: (X)Net `-14`, PC/Flexnet `-12`), one restart per option set, each with a capture decoded per record. `F+` on -14: D `T=2001`, every -14-learned record to -12 ≥2000. `F>)` on -12: IW2OHX-12 never advertised to -14, row hidden from a non-sysop AX.25 user. `F!`: -12 gets only `IW2OHX 14-14`. `F-`: -12 gets 184 records, none `IW2OHX 14-14`. `F=` on -12: -12 gets own records only, -14 still told IW2OHX-12. `F*`: console warning, default policy. Two traps: the first capture of a run includes the OLD process's queue (filter on start time), and a connect from -14 right after a restart uses the unsettled NET/ROM `Q` link and fails. LinBPQ has no live AXIP re-read, so the withdraw-on-change path is unit-tested only. |
| [`patch0001_2026-10-02/`](patch0001_2026-10-02/) | Live A/B for `patches/0001-l2-appl-alias` on IR2UFV (issue #1). An `ATTACH 1 127.0.0.1 … S` application reached over FlexNet from `-14`: unpatched v2.3.0 reproduces both of SR4DON's errors exactly (`needs SYSOP Status` at SECURETELNET=1, `Invalid Command` at 0); patched reaches the app at SECURETELNET=1. Local `C`, the APPL command and the un-aliased BBS unchanged. Harness included (creds from env). |
| [`local_calls_2026-09-28/`](local_calls_2026-09-28/) | v2.3.0-rc1 `FLEXNETLOCAL` field test on IR2UFV: `IR2UFX` advertised in the node's own frame, installed at cost 1 by (X)Net `-14` and PC/Flexnet `-12`, type-7 `[asker, IR2UFV, IR2UFX]`, and `C IR2UFX` reached the application from both (1 and 2 hops). Captures the L2 shape: the SABM names us as last unrepeated digi, our replies carry `IR2UFV*`. Also the first test call's mistake — `IW2OHX-9` was free in FlexNet but is `CNVMI` on NET/ROM — and how slowly PC/Flexnet forgets a withdrawn local call. |
| [`l2_circuit_2026-09-28/`](l2_circuit_2026-09-28/) | Field test of the v2.2.4 circuit table (hop pinned per circuit, teardown lifecycle). A 2-hop transit `-4 → IR2UFV → -14 → -13` captured with every forward frame extended and every reply contracted, and the slot freed 120 s after the DISC/UA. Also shows why the normal test bed cannot produce transit: (X)Net and PC/Flexnet keep the entry node in the chain, so from `-14` the next hop is always already there. A mid-circuit route change is unit-tested only. **`WIRE_ARCHIVE.md`** closes the rest of the milestone from 11 days of existing captures: no peer ever sends the "consumed chain, remote DEST" shape; two (X)Net nodes and PC/Flexnet emit our egress shape exactly; 92 real frame-plane loops, none of which completed; and (X)Net acknowledges per hop (0-1 ms local RR) where we digipeat end to end. |
| [`l2_forwarding_2026-09-17/`](l2_forwarding_2026-09-17/) | FlexNet multi-hop transit = symmetric digi-chain rewriting. Implemented as `FLEXNETL2TRANSIT`. |
| [`path_query_2026-09-18/`](path_query_2026-09-18/) | CE type-6 is a *traversal*, not a query: non-adjacent nodes insert their next hop and forward. Implemented as `FLEXNETPATHFORWARD`. |
| [`transit_v2/`](transit_v2/) | Transit-role behaviour study. Multi-hop transit rides NetROM L4 CREQ over PID=CF; 1-hop is AX.25 V2 with 2 digis. |

## Superseded — kept for the evidence, not the conclusions

| Investigation | Note |
|---|---|
| [`fix_finder_2026-09-18/`](fix_finder_2026-09-18/) | Named the relative 10 % jitter threshold as "the one defect left". **Wrong** — see `link_stability_2026-09-19/`. The drain was 19× too small; the jitter floor is minor by comparison. |
| [`OPEN_NEXT_link_instability.md`](OPEN_NEXT_link_instability.md) | The original uptime table and PC/Flexnet cost rings that opened the investigation. |
| [`ir2ufv-pcf12-2026-05-25/`](ir2ufv-pcf12-2026-05-25/) | Early PC/Flexnet link study. |
| [`status_10_framing_investigation_2026-06-02.md`](status_10_framing_investigation_2026-06-02.md) | `STATUS_10` pong does not reduce PCF's cost. Don't re-try it. |
| [`ir2ufv-pcf-v2.1.35-capture-analysis-2026-06-02.md`](ir2ufv-pcf-v2.1.35-capture-analysis-2026-06-02.md) | v2.1.35-era capture analysis. |

## Tools

In [`../tools/`](../tools/). The ones that earned their keep:

| Tool | Use |
|---|---|
| `axudp_teardown.py` | Who tore a link down, from an AXUDP pcap. **Always pass `--local-ip` and `--link-only`.** |
| `disc_context.py` | The frames immediately before each teardown — distinguishes N2 exhaustion from a peer that forgot the session. |
| `linkstab.py` | 24 h watch: `FL` sampling, advertisement volume, connect probes. Needs `LS_USER_UFV` / `LS_PW_UFV`. |
| `linkstab_report.py` | Episodes, distributions and volume from a `linkstab` run. |
| `advert_breakdown.py` | Why each advertisement fired. |
| `frames.py` | Frame trace with the **command/response bits** decoded — the only way to read a poll burst. |
| `poll_latency.py` | Our reply latency against the peer's retry budget, and which bursts ended in a teardown. |
| `ack_latency.py` + `proc_sampler.py` | Ack latency per inbound I-frame, annotated with what the process was doing (CPU vs `wchan`). |
| `sem_watch.py` | **Counts the node's global-semaphore holds and names the acquiring call site**, read-only from `/proc/<pid>/mem`. The before/after number for any whole-node stall. |
| `sem_stack.py` | Catches a long hold in the act and attaches gdb for one backtrace — turns "the lock was held" into the exact blocking callee. |
| `linkwatch-start.sh` / `linkwatch-report.sh` | Arm and read out the standing watch (captures + linkstab + sampler). |
| `../tools/unit/` | C unit tests, with the functions extracted verbatim from the source so they cannot drift. |
