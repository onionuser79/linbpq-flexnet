# QA v2.13.0 — soak — v2.13.0-soak-20261223T1350Z
Verdict: CONDITIONAL — after triage; the scorer printed NO-GO  (baseline none; regressions: 0)
Pollers during the run: 2 on gw (station-dashboard */15, xnet-web-status */10), as in every campaign.

Stopped at the operator's request at 18.3 h of 24 h (T0 2026-12-23T14:00:20Z, 56 snapshots,
4 connect rounds, 2 path-query rounds). No end-of-run wire audit (`wire.json`) because the run was stopped.
Matrix 2026-12-23.1 (first campaign with RC-10..12).

## Summary
- Links: 0 unexplained resets on 5 of 6 links. The 1 reset on IW2OHX-4>IW2OHX-14 is a plain L2 drop
  that both sides saw (F-01/F-02).
- Inter-node routing (new): RC-10 100 % on every observer, RC-11 IW2OHX-2 never visible outside IR2UFV,
  RC-12 560/560 `D * ` probes on the expected next hop.
- Routing: coverage 100 %, cost ratio 1.23, 0 orphans, 0 stale routes, IW2OHX-14 cost to each node 1.
- The two FAILs (RC-06) and the RC-07 WARNs are upstream: IW2OHX-14 itself lost and re-learned the
  same destinations at the same times, and sent cost-0 withdrawals (see "Not ours").
- No bug in v2.13.0 was found. FLINK, the table sizes and the deferred MAP purge were not involved in any finding.

## Bugs (ours)
None.

## Not ours
- **F-04/F-06/F-08 RC-06 vanish-and-return** (K1YMI 0-15, NC2C 1-9, IR1UAW 8-8): IW2OHX-14's own D table
  lacks the same destination in the same snapshot in 6 of 7 events. The odd one, IR2UFV at 05:20Z,
  is in the IR2UFV trace: `06:15:10 RTT0-WITHDRAW: K1YMI (0-15) from session 1` and
  `06:18:40 RTT0-WITHDRAW: NC2C (1-9) from session 1` (CET; session 1 = IW2OHX-14). IW2OHX-14
  withdrew them, and IR2UFV was read about 1 min before IW2OHX-14 sent them again.
  Our nodes copied what upstream did.
- **F-05/F-07/F-09 RC-07 NC2C climb 79 -> 494 (peak ~4600)**: the same climb shows on IW2OHX-14 (70 -> 4125)
  and on IW2OHX-1. A count-to-infinity climb on the US/IGATE side, not caused by our nodes.
- **F-10 RE-04 IR0AAB-2 no route line (6/30)**: IR0AAB-2 is in no D table (IW2OHX-13, IR2UFV, IW2OHX-4,
  IW2OHX-14, IW2OHX-1) in any of the 56 snapshots. The destination has left the network.
  Its slot in the `path_queries` list is out of date (harness, see below).
- **F-01 LS-02 / F-02 LS-03 IW2OHX-4>IW2OHX-14 reset at 2026-12-23T22:31:08Z**: the L2 link went to
  L2STATE=0, the reaper cleaned up the session (`reaped: L2STATE=0`), and the link was re-established at 22:32:46Z.
  IW2OHX-14's L table shows the same reset (`7m 36s` at 22:40Z), so both sides agree it was a real L2 drop.
  IW2OHX-14's other LinBPQ links did not reset, so IW2OHX-14 did not restart.
  FLSTAT: IW2OHX-14 ups 2 / downs 1. The FLOG ring had wrapped (1238 events) and no longer held the event.
  There is nothing in the Windows System/Application log 23:24–23:36 CET. Cause unknown; 1 drop in 18 h on the Windows/LAN path.
  Watch it in the next campaign; one occurrence is not filed as a bug.

## Known, unchanged
- F-03 LS-04 IW2OHX-14 sees IW2OHX-4 rr+ max 2.4 % (Q/T 1): same as health-smoke 2026-11-21 (2.7 %).
- RE-01 IW2OHX-4 `C IQ2LB` timeouts 4/4 rounds (RF, IQ2LB side); 88/92 first-try overall.
- RE-KNOWN I-1 IW2OHX-13>IR1UAW-10 NET/ROM-first `C` (ROADMAP).
- IQ2LB observer unreachable on 44.134.24.18:23 in all snapshots (LS-04/RC-10/RC-11 SKIP).
- IW2OHX-4 `reaped 1` at baseline = the FLINK DEL test of 14:40:46 CET, before T0.

## Harness notes
- RC-06/RC-07 count events on our nodes without checking whether the upstream observer lost the
  same destination at the same time. Proposal: count an event only when the upstream observer
  (IW2OHX-14 for nodes whose only link is to it) still held the destination; otherwise
  report it as INFO "upstream". Not done in this run; thresholds unchanged.
- Replace IR0AAB-2 in `path_queries.dests` with a destination that is present (matrix bump).

## Recommendation
Release v2.13.0: no finding is in our code. Before the next campaign, make the RC-06/RC-07 upstream
change and replace IR0AAB-2 in the harness, so a scorer NO-GO again means a problem in our code.

## Addendum 2026-12-24 — harness changes (matrix 2026-12-24.1)
Both proposals done: RC-06/RC-07 list events the reference observer shows too as "upstream" and do not
score them; IK6IHL-6 replaces IR0AAB-2 in `path_queries`. Re-scored with the new scorer (scratch copy,
committed scorecard left as printed): CONDITIONAL, PASS 76 / WARN 5 / FAIL 0. The remaining RC-06 WARN
is IR2UFV 05:20Z NC2C. The trace shows a cost-0 withdrawal from -14, but -14 had advertised it again
before the harness read -14, so the same-snapshot rule cannot see it.
No new campaign run (Marco, 2026-12-24): the next campaign uses this matrix.
