# QA scorecard — v2.13.0 (soak)

**Verdict: NO-GO** · T0 2026-12-23T14:00:20Z · 18.33 h · 56 snapshots · matrix 2026-12-23.1

| PASS | WARN | FAIL | SKIP | INFO |
|---|---|---|---|---|
| 71 | 8 | 2 | 3 | 12 |

## Findings to triage (WARN/FAIL)

### F-01 WARN LS-02 — IW2OHX-4>IW2OHX-14:2

- value: `0.33`
- evidence: 1 unexplained in 18.3 h (per 6 h: 0.33); explained: 0; 2026-12-23T22:40:20Z uptime reset
- look first: session lifecycle: FlexNet_InitSession / reaper in FlexNet_Timer / re-INIT answer; first rule out peer restarts, pollers and LS-07 stalls. research/link_stability_2026-09-19/.
- owner (ours / peer / environment / harness): _triage_

### F-02 WARN LS-03 — IW2OHX-4

- value: `1`
- evidence: reaped 1 -> 2
- look first: reaper fired: L2STATE >= 5 rule and grace (QA v2.6.0 B-5); FL Sessions history names the reason.
- owner (ours / peer / environment / harness): _triage_

### F-03 WARN LS-04 — IW2OHX-14 sees IW2OHX-4 (port 1)

- value: `{'qt_p90': 1, 'rr_max': 2.4}`
- evidence: Q/T p90 1 (max 2), rr+ max 2.4%
- look first: link quality as the peer sees it: ack latency / stalls (tools/poll_latency.py, ack_latency.py on a capture).
- owner (ours / peer / environment / harness): _triage_

### F-04 FAIL RC-06 — IW2OHX-13

- value: `2.29`
- evidence: 7 vanish-and-return: 2026-12-23T21:20:20Z K1YMI 0-15; 2026-12-24T01:00:20Z IR1UAW 8-8; 2026-12-24T01:20:20Z K1YMI 0-15; 2026-12-24T02:00:20Z K1YMI 0-15; 2026-12-24T03:20:20Z NC2C 1-9; 2026-12-24T04:20:20Z NC2C 1-9; 2026-12-24T05:40:20Z K1YMI 0-15
- look first: routes vanish and return: withdrawals / prunes / hold-down (B-1); slice the trace for POISON.
- owner (ours / peer / environment / harness): _triage_

### F-05 WARN RC-07 — IW2OHX-13

- value: `1`
- evidence: NC2C 1-9 79->494
- look first: count-to-infinity climb: flex_climb_is_loop floor must persist (research/link_stability_2026-09-20/DESTINATION_EXCHANGE_CLIMB.md).
- owner (ours / peer / environment / harness): _triage_

### F-06 FAIL RC-06 — IR2UFV

- value: `2.29`
- evidence: 7 vanish-and-return: 2026-12-23T21:20:20Z K1YMI 0-15; 2026-12-24T01:00:20Z IR1UAW 8-8; 2026-12-24T01:20:20Z K1YMI 0-15; 2026-12-24T02:00:20Z K1YMI 0-15; 2026-12-24T03:20:20Z NC2C 1-9; 2026-12-24T04:20:20Z NC2C 1-9; 2026-12-24T05:20:20Z NC2C 1-9
- look first: routes vanish and return: withdrawals / prunes / hold-down (B-1); slice the trace for POISON.
- owner (ours / peer / environment / harness): _triage_

### F-07 WARN RC-07 — IR2UFV

- value: `1`
- evidence: NC2C 1-9 79->494
- look first: count-to-infinity climb: flex_climb_is_loop floor must persist (research/link_stability_2026-09-20/DESTINATION_EXCHANGE_CLIMB.md).
- owner (ours / peer / environment / harness): _triage_

### F-08 WARN RC-06 — IW2OHX-4

- value: `1.96`
- evidence: 6 vanish-and-return: 2026-12-23T21:20:20Z K1YMI 0-15; 2026-12-24T01:20:20Z K1YMI 0-15; 2026-12-24T02:00:20Z K1YMI 0-15; 2026-12-24T03:20:20Z NC2C 1-9; 2026-12-24T04:20:20Z NC2C 1-9; 2026-12-24T05:40:20Z K1YMI 0-15
- look first: routes vanish and return: withdrawals / prunes / hold-down (B-1); slice the trace for POISON.
- owner (ours / peer / environment / harness): _triage_

### F-09 WARN RC-07 — IW2OHX-4

- value: `1`
- evidence: NC2C 1-9 79->494
- look first: count-to-infinity climb: flex_climb_is_loop floor must persist (research/link_stability_2026-09-20/DESTINATION_EXCHANGE_CLIMB.md).
- owner (ours / peer / environment / harness): _triage_

### F-10 WARN RE-04 — all

- value: `0.8`
- evidence: 24/30 valid; IW2OHX-13>IR0AAB-2: no route line; IR2UFV>IR0AAB-2: no route line; IW2OHX-4>IR0AAB-2: no route line; IW2OHX-13>IR0AAB-2: no route line; IR2UFV>IR0AAB-2: no route line; IW2OHX-4>IR0AAB-2: no route line
- look first: no route line: >8 digis, probe timeout, peer prefers another port, stale path cache.
- owner (ours / peer / environment / harness): _triage_

## All checks

| ID | Scope | Status | Value | Detail |
|---|---|---|---|---|
| PF-01 | all | PASS | `{'IW2OHX-13': 'v2.13.0', 'IR2UFV': 'v2.13.0', 'IW2OHX-4': 'v2.13.0'}` | expected v2.13.0; mismatched {} |
| PF-02 | IW2OHX-13 | PASS | `6` | flavour silent: 'FlexNet: ' strings 6 (silent <= 6); sha256 e0f74bffcbb5 |
| PF-02 | IR2UFV | PASS | `101` | flavour flexdebug: 'FlexNet: ' strings 101 (silent <= 6); sha256 8d0a6bfeca26 |
| PF-03 | IW2OHX-13 | PASS | `DisconnectOnClose=0` |  |
| PF-03 | IW2OHX-13 | PASS | `OnlyVer2point0` |  |
| PF-03 | IR2UFV | PASS | `DisconnectOnClose=0` |  |
| PF-03 | IR2UFV | PASS | `OnlyVer2point0` |  |
| PF-03 | IW2OHX-4 | PASS | `DisconnectOnClose=0` |  |
| PF-03 | IW2OHX-4 | PASS | `OnlyVer2point0` |  |
| PF-04 | gw | INFO · | `2` | pollers active during the campaign (declare them with every number): */15 * * * * /home/iw2ohx/station-dashboard; */10 * * * * /home/iw2ohx/xnet-web-status |
| PF-05 | all | PASS | `{'passed': True, 'waited_s': 569}` | waited 569 s for links >= 900 s up |
| LS-01 | IW2OHX-13>IW2OHX-14:3 | PASS | `0` | 0/56 samples not CONNECTED |
| LS-02 | IW2OHX-13>IW2OHX-14:3 | PASS | `0.0` | 0 unexplained in 18.3 h (per 6 h: 0.0); explained: 0;  |
| LS-01 | IR2UFV>IW2OHX-14:2 | PASS | `0` | 0/56 samples not CONNECTED |
| LS-02 | IR2UFV>IW2OHX-14:2 | PASS | `0.0` | 0 unexplained in 18.3 h (per 6 h: 0.0); explained: 0;  |
| LS-01 | IR2UFV>IW2OHX-2:2 | PASS | `0` | 0/56 samples not CONNECTED |
| LS-02 | IR2UFV>IW2OHX-2:2 | PASS | `0.0` | 0 unexplained in 18.3 h (per 6 h: 0.0); explained: 0;  |
| LS-01 | IW2OHX-4>IW2OHX-14:2 | PASS | `0` | 0/56 samples not CONNECTED |
| LS-02 | IW2OHX-4>IW2OHX-14:2 | WARN | `0.33` | 1 unexplained in 18.3 h (per 6 h: 0.33); explained: 0; 2026-12-23T22:40:20Z uptime reset |
| LS-01 | IW2OHX-4>IQ2LB:3 | PASS | `0` | 0/56 samples not CONNECTED |
| LS-02 | IW2OHX-4>IQ2LB:3 | PASS | `0.0` | 0 unexplained in 18.3 h (per 6 h: 0.0); explained: 0;  |
| LS-01 | IW2OHX-4>IQ2LB:4 | PASS | `0` | 0/56 samples not CONNECTED |
| LS-02 | IW2OHX-4>IQ2LB:4 | PASS | `0.0` | 0 unexplained in 18.3 h (per 6 h: 0.0); explained: 0;  |
| LS-03 | IW2OHX-13 | PASS | `0` | reaped 0 -> 0 |
| LS-03 | IR2UFV | PASS | `0` | reaped 0 -> 0 |
| LS-03 | IW2OHX-4 | WARN | `1` | reaped 1 -> 2 |
| LS-04 | IW2OHX-14 sees IW2OHX-13 (port 2) | PASS | `{'qt_p90': 1, 'rr_max': 0.0}` | Q/T p90 1 (max 1), rr+ max 0.0% |
| LS-04 | IW2OHX-14 sees IR2UFV (port 14) | PASS | `{'qt_p90': 1, 'rr_max': 0.4}` | Q/T p90 1 (max 1), rr+ max 0.4% |
| LS-04 | IW2OHX-14 sees IW2OHX-4 (port 1) | WARN | `{'qt_p90': 1, 'rr_max': 2.4}` | Q/T p90 1 (max 2), rr+ max 2.4% |
| LS-04 | IQ2LB sees IW2OHX-4 | SKIP · | `None` | observer unreadable in all 56 snapshots: TimeoutError(110, "Connect call failed ('44.134.24.18', 23)") |
| LS-05 | IW2OHX-13>IW2OHX-14#0 | PASS | `1.0` | Queued==0 in 100% of samples, max queued 0 |
| LS-05 | IR2UFV>IW2OHX-2#0 | PASS | `1.0` | Queued==0 in 100% of samples, max queued 0 |
| LS-05 | IR2UFV>IW2OHX-14#1 | PASS | `1.0` | Queued==0 in 100% of samples, max queued 0 |
| LS-05 | IW2OHX-4>IQ2LB#0 | PASS | `1.0` | Queued==0 in 100% of samples, max queued 0 |
| LS-05 | IW2OHX-4>IQ2LB#1 | PASS | `1.0` | Queued==0 in 100% of samples, max queued 0 |
| LS-05 | IW2OHX-4>IW2OHX-14#2 | PASS | `1.0` | Queued==0 in 100% of samples, max queued 0 |
| LS-06 | IW2OHX-4>IQ2LB:3 | PASS | `0` | keeper opens 1 -> 1 |
| LS-06 | IW2OHX-4>IQ2LB:4 | PASS | `0` | keeper opens 0 -> 0 |
| LS-07 | IW2OHX-13 | PASS | `0` | 0 holds >= 250 ms, 0 >= 500 ms, max 0 ms |
| LS-07 | IR2UFV | PASS | `0` | 0 holds >= 250 ms, 0 >= 500 ms, max 0 ms |
| RC-01 | IW2OHX-13 | PASS | `1.0` | median coverage of IW2OHX-14 100.0%, worst sample 100.0% |
| RC-01 | IR2UFV | PASS | `1.0` | median coverage of IW2OHX-14 100.0%, worst sample 98.3% |
| RC-01 | IW2OHX-4 | PASS | `1.0` | median coverage of IW2OHX-14 100.0%, worst sample 100.0% |
| RC-02 | IW2OHX-13 | PASS | `0.0` | last sample:  |
| RC-02 | IR2UFV | PASS | `0.0` | last sample:  |
| RC-02 | IW2OHX-4 | PASS | `0.0` | last sample:  |
| RC-05 | IW2OHX-13 | PASS | `0.0` | last sample:  |
| RC-05 | IR2UFV | PASS | `0.0` | last sample:  |
| RC-05 | IW2OHX-4 | PASS | `0.0` | last sample:  |
| RC-04 | IW2OHX-13 | PASS | `{'median_ratio': 1.25, 'outliers': 0.0}` | median cost ratio 1.25, outliers 0.0:  |
| RC-04 | IR2UFV | PASS | `{'median_ratio': 1.25, 'outliers': 0.0}` | median cost ratio 1.25, outliers 0.0:  |
| RC-04 | IW2OHX-4 | PASS | `{'median_ratio': 1.25, 'outliers': 0.0}` | median cost ratio 1.25, outliers 0.0:  |
| RC-03 | IW2OHX-13 | PASS | `0.0` | median /sum(FL Routes) - D/ / D = 0.0% |
| RC-06 | IW2OHX-13 | FAIL | `2.29` | 7 vanish-and-return: 2026-12-23T21:20:20Z K1YMI 0-15; 2026-12-24T01:00:20Z IR1UAW 8-8; 2026-12-24T01:20:20Z K1YMI 0-15; 2026-12-24T02:00:20Z K1YMI 0-15; 2026-12 |
| RC-07 | IW2OHX-13 | WARN | `1` | NC2C 1-9 79->494 |
| RC-08 | IW2OHX-13 | PASS | `0` |  |
| RC-03 | IR2UFV | PASS | `0.0` | median /sum(FL Routes) - D/ / D = 0.0% |
| RC-06 | IR2UFV | FAIL | `2.29` | 7 vanish-and-return: 2026-12-23T21:20:20Z K1YMI 0-15; 2026-12-24T01:00:20Z IR1UAW 8-8; 2026-12-24T01:20:20Z K1YMI 0-15; 2026-12-24T02:00:20Z K1YMI 0-15; 2026-12 |
| RC-07 | IR2UFV | WARN | `1` | NC2C 1-9 79->494 |
| RC-08 | IR2UFV | PASS | `0` |  |
| RC-03 | IW2OHX-4 | PASS | `0.0` | median /sum(FL Routes) - D/ / D = 0.0% |
| RC-06 | IW2OHX-4 | WARN | `1.96` | 6 vanish-and-return: 2026-12-23T21:20:20Z K1YMI 0-15; 2026-12-24T01:20:20Z K1YMI 0-15; 2026-12-24T02:00:20Z K1YMI 0-15; 2026-12-24T03:20:20Z NC2C 1-9; 2026-12-2 |
| RC-07 | IW2OHX-4 | WARN | `1` | NC2C 1-9 79->494 |
| RC-08 | IW2OHX-4 | PASS | `0` |  |
| RC-09 | IW2OHX-13 | PASS | `0` | IW2OHX-14 cost for IW2OHX-13: min 1 max 1 |
| RC-09 | IR2UFV | PASS | `0` | IW2OHX-14 cost for IR2UFV: min 1 max 1 |
| RC-09 | IW2OHX-4 | PASS | `0` | IW2OHX-14 cost for IW2OHX-4: min 1 max 1 |
| RC-10 | IW2OHX-13 | PASS | `1.0` | worst 100.0% over 4 targets |
| RC-10 | IR2UFV | PASS | `1.0` | worst 100.0% over 4 targets |
| RC-10 | IW2OHX-4 | PASS | `1.0` | worst 100.0% over 2 targets |
| RC-10 | IW2OHX-14 | PASS | `1.0` | worst 100.0% over 5 targets |
| RC-10 | IW2OHX-1 | INFO · | `1.0` | worst 100.0% over 5 targets |
| RC-10 | IQ2LB | SKIP · | `None` | no readable D table |
| RC-11 | IQ2LB:IW2OHX-2 | SKIP · | `None` | no readable D table |
| RC-11 | IW2OHX-1:IW2OHX-2 | PASS | `0` | IW2OHX-2 held in 0 samples |
| RC-11 | IW2OHX-13:IW2OHX-2 | PASS | `0` | IW2OHX-2 held in 0 samples |
| RC-11 | IW2OHX-14:IW2OHX-2 | PASS | `0` | IW2OHX-2 held in 0 samples |
| RC-11 | IW2OHX-4:IW2OHX-2 | PASS | `0` | IW2OHX-2 held in 0 samples |
| RC-12 | IW2OHX-13 | PASS | `1.0` | 224/224 probes on the expected next hop |
| RC-12 | IR2UFV | PASS | `1.0` | 224/224 probes on the expected next hop |
| RC-12 | IW2OHX-4 | PASS | `1.0` | 112/112 probes on the expected next hop |
| RE-KNOWN | IW2OHX-13>IR1UAW-10 | INFO · | `False` | I-1 NET/ROM-first C without FlexNet fallback (ROADMAP v2.12): still fails |
| RE-KNOWN | IW2OHX-13>IR1UAW-10 | INFO · | `False` | I-1 NET/ROM-first C without FlexNet fallback (ROADMAP v2.12): still fails |
| RE-KNOWN | IW2OHX-13>IR1UAW-10 | INFO · | `False` | I-1 NET/ROM-first C without FlexNet fallback (ROADMAP v2.12): still fails |
| RE-KNOWN | IW2OHX-13>IR1UAW-10 | INFO · | `False` | I-1 NET/ROM-first C without FlexNet fallback (ROADMAP v2.12): still fails |
| RE-01 | all | PASS | `0.957` | 88/92 first-try; failed: IW2OHX-4>C IQ2LB (90.2s: ) // IW2OHX-4>C IQ2LB (90.2s: ) // IW2OHX-4>C IQ2LB (90.1s: ) // IW2OHX-4>C IQ2LB (90.1s: ) |
| RE-01 | IR2UFV | INFO · | `1.0` | 20/20 |
| RE-01 | IW2OHX-1 | INFO · | `1.0` | 8/8 |
| RE-01 | IW2OHX-13 | INFO · | `1.0` | 24/24 |
| RE-01 | IW2OHX-14 | INFO · | `1.0` | 12/12 |
| RE-01 | IW2OHX-4 | INFO · | `0.857` | 24/28 |
| RE-SKIP | all | INFO · | `4` | IQ2LB>F3KT: harness error: TimeoutError(110, "Connect call failed ('44.134.24.18', 23)"); IQ2LB>F3KT: harness error: TimeoutError(110, "Connect call failed ('44 |
| RE-02 | axudp | PASS | `0.4` | p90 0.4s, max 61.6s over 84 connects |
| RE-02 | rf | PASS | `3.8` | p90 3.8s, max 3.8s over 4 connects |
| RE-03 | all | PASS | `1.0` | TR-4-XPORT r0: ok=True xport+9 declined+0; TR-4-XPORT r1: ok=True xport+12 declined+0; TR-4-XPORT r2: ok=True xport+13 declined+0; TR-4-XPORT r3: ok=True xport+ |
| RE-04 | all | WARN | `0.8` | 24/30 valid; IW2OHX-13>IR0AAB-2: no route line; IR2UFV>IR0AAB-2: no route line; IW2OHX-4>IR0AAB-2: no route line; IW2OHX-13>IR0AAB-2: no route line; IR2UFV>IR0A |

`·` = informational, not part of the verdict.
