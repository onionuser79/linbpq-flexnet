# Who adds the link time — (X)Net vs linbpq-flexnet (2026-12-31)

Trigger: on IQ2LB (linbpq-flexnet) `D IW2OHX-14` showed `T=2` via IW2OHX-4
although the IQ2LB↔-4 link alone had Q/T 22. The link between two
linbpq-flexnet nodes was in nobody's cost.

## Capture

26 min, 08:31–08:57 local, stopped early on Marco's request.

- gw: `udp port 10093 or 10075` — IW2OHX-13 and IR2UFV, both AXUDP to
  IW2OHX-14 (-14's own rtt 0 on both, Q/T 1).
- IQ2LB: `udp port 130 or 131` — its NPR and HAMNET (`+`) AXUDP links to
  IW2OHX-14 (-14's own rtt 2–3, Q/T 2–3).
- `tools/xnet_cost_watch.py` on -14 every ~110 s: `L` + `D <dest> *` for
  10 destinations (14 samples).
- `tools/xnet_cost_check.py` matches every CE `'3'` record to the
  nearest sample. Output: `xnet_cost_check.txt`.

## Results

**Sending.** The cost -14 puts on the wire is its own `T` for the
destination plus its own rtt on the link it sends on:

| link | -14 own rtt | wire − T |
|---|---|---|
| to IW2OHX-13 | 0 | +0 (DK0WUE 3 = T 3) |
| to IR2UFV | 0 | +0 (DK0WUE 3 = T 3) |
| to IQ2LB | 2 | **+2** on all three records of 08:48:17 (IR2UFV 1→3, DK0WUE 2→4, IGATE 1→3) |

The Q/T of that link was 3 before the frame and 2 after it, so "T + Q/T"
or "T + Q/T − 1" are each contradicted by one of the two links; "T + own
rtt" fits both. (Four IQ2LB-0-3 records to -13/IR2UFV with ±2–3 are T
changing between two 2-min samples, not a rule.)

**Receiving.** -14 lists a received offer unchanged: IR2UFV's own record
`1` is listed as `1` (12/12); IQ2LB's `1` over the `+` link as `2001`
(penalty only; 3 of 10 samples show 2002/2003, not explained, not the
link's Q/T). `T` is the cheapest listed value; for a neighbour that does
not advertise itself (any (X)Net neighbour) the row is the link.

**Trap.** The negative numbers in (X)Net's `D <dest> *` are NOT the wire
value: -14 listed DK0WUE as `-4` towards -13 / IR2UFV while sending `3`.
An earlier reading of `D *` alone suggested "T + 2 + Q/T".

## linbpq-flexnet up to v2.14.2

Advertised: offer + our rtt on the link the route came IN on
(`flex_expected_rtt`), elected on offer + that same link
(`flex_dest_cost_here`). Toward (X)Net the totals roughly balance (the
incoming link counted twice, the outgoing one not at all). Between two
linbpq-flexnet nodes the link joining them is never counted.

## v2.15.0

- Election and `D`: an offer as received (+ `+` penalty); a neighbour's
  own row at the link's Q/T (`flex_offer_cost`).
- Advertised: that value + our own rtt on the link to the neighbour told
  (`flex_expected_rtt`), nothing while that link is unmeasured.
