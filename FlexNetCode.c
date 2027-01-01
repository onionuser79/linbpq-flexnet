/*
 * FlexNetCode.c — FlexNet CE/CF protocol support for LinBPQ
 *
 * Adds native FlexNet routing to LinBPQ via AXUDP MAP entries with the F flag.
 * Protocol implementation based on flexnetd v0.3.0 by IW2OHX.
 *
 * MAP IW2OHX-14 44.134.24.4 UDP 10093 B F
 *                                         ^-- enables FlexNet on this link
 *
 * Author: IW2OHX, April 2026
 * License: GPL v2 (same as LinBPQ)
 */

#include "cheaders.h"
#include "asmstrucs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>   /* unlink() for the path-cache atomic-rename save */

#include "flexnet_l3.h"

/* ── FlexNet protocol constants (self-contained) ─────────────────────── */

#ifndef FLEXNET_PID_CE
#define FLEXNET_PID_CE        0xCE
#define FLEXNET_PID_CF        0xCF
#define FLEXNET_RTT_INFINITY  60000
#define FLEXNET_KEEPALIVE_LEN 241
#define FLEXNET_MAX_DESTS     2000
#define FLEXNET_MAX_CALLSIGN  10
#define FLEXNET_MAX_ALIAS     8
#define FLEXNET_SSID_BASE     0x30
#endif

/* ── Module version (single source of truth) ────────────────────────── */
/*
 * Bump these together when releasing a new version of linbpq-flexnet.
 *
 *   FLEXNET_VERSION_STR   — user-facing, shown by Cmd.c's V command:
 *                              "Version 6.0.x.y (64 bit) and FlexNet v1.3"
 *   FLEXNET_VERSION_PROTO — protocol identity in the L3RTT version slot:
 *                              "L3RTT: ... LEVEL3_V2.1 linbpq-1.3 $M..."
 *
 * FlexNetVersion below has external linkage so Cmd.c can refer to it
 * without including this file.
 */
#define FLEXNET_VERSION_STR   "v2.15.1"
#define FLEXNET_VERSION_PROTO "linbpq-1.9"

const char FlexNetVersion[] = FLEXNET_VERSION_STR;

/* These may not be in the header — define if missing */
/* v2.13 — table sizes are chosen at start-up (FLEXNETMAXLINKS,
   FLEXNETMAXDESTS, FLEXNETMAXROUTES, FLEXNETMAXCIRCUITS) and the tables
   allocated once by flex_tables_alloc(). Until then every limit below is
   0, so any entry point that runs before FlexNet_Init() sees empty, full
   tables instead of unallocated ones. */
#define FLEXNET_DEF_SESSIONS        8
#define FLEXNET_DEF_DESTS        2000
#define FLEXNET_DEF_ROUTES        256    /* learned[] / advertised[] per neighbour */
#define FLEXNET_DEF_CIRCUITS      128    /* L2 transit circuits */
#define FLEXNET_CAP_SESSIONS       64
#define FLEXNET_CAP_DESTS       20000
#define FLEXNET_CAP_CIRCUITS     2048
#define FLEXNET_MIN_SESSIONS        1
#define FLEXNET_MIN_DESTS         100
#define FLEXNET_MIN_ROUTES         64
#define FLEXNET_MIN_CIRCUITS       16

int g_flex_max_sessions = 0;
int g_flex_max_dests    = 0;
int g_flex_max_routes   = 0;
int g_flex_max_circuits = 0;
/* As configured; 0 = directive absent, use the default. */
static int g_cfg_max_sessions = 0;
static int g_cfg_max_dests    = 0;
static int g_cfg_max_routes   = 0;
static int g_cfg_max_circuits = 0;
#ifndef FLEXNET_MAX_PATH_HOPS
#define FLEXNET_MAX_PATH_HOPS 16
#endif
#define FLEXNET_MAX_PROBES         4
#define FLEXNET_MAX_PATH_PROBES    8   /* CE type-6 outstanding probes */

/* v2.2 transit-role constants (RFC_TRANSIT_ROLE_V2.md). */
#define FLEXNET_MAX_TRANSIT_SESSIONS       32
#define FLEXNET_ADVERT_INTERVAL            120  /* seconds, per Phase 1 */
#define FLEXNET_TRANSIT_SESSION_TIMEOUT    600  /* seconds, idle reap */
#define FLEXNET_MAX_RECORDS_PER_BATCH      5

/* rc4 event-driven re-advertisement (RFC §5.9). Emission is driven by
   table mutations, gated by a per-peer token bucket — the cap+rotating-
   cursor model these replace is preserved in RFC §16/§17, along with the
   three soaks it lost. The refill rates are xnet's own observed cadence
   to each peer family (Phase 2: ~1 record / 50 s to PC/Flexnet) with a
   safety margin, because exceeding a PCF peer's ingestion rate saturates
   its RTT to 4095 and puts it in a state that needs a manual reset. */
#define FLEXNET_REFRESH_THRESHOLD_PCT      10   /* relative jitter floor */
#define FLEXNET_REFRESH_THRESHOLD_ABS      1    /* absolute floor, 100ms ticks */
#define FLEXNET_BUCKET_REFILL_PCF_S        5    /* 1 record / 5 s to PC/Flexnet */
#define FLEXNET_BUCKET_REFILL_XNET_S       2    /* 1 record / 2 s to (X)Net-like */
#define FLEXNET_BUCKET_SIZE_PCF            2
#define FLEXNET_BUCKET_SIZE_XNET           4

/* COUNT-TO-INFINITY CONTAINMENT.
 *
 * The decision rule above fires on a 10 % relative move, which is the
 * right test for a route whose cost wanders. It is the wrong test for
 * one that is looping: a distance-vector loop raises the cost by a
 * roughly constant factor each lap, so every rung of the ladder clears
 * a 10 % floor and each one buys a frame.
 *
 * Measured 2026-09-20 on IR2UFV -> IW2OHX-12 over 8.6 h: 43 of 204
 * destinations climbed geometrically (K1YMI 109 -> 4910, 279 records
 * with 235 distinct values; IW2OHX-44 7 -> 2384), and those 43 alone
 * were 35.7 % of the 6701 records we pushed at a peer that sent us 481.
 * The bursts they produced ran at 8x our own baseline in the minute
 * before each of PC/Flexnet's teardowns.
 *
 * A cost that has risen FLEXNET_CLIMB_RATIO-fold above the cheapest we
 * have seen, over at least FLEXNET_CLIMB_MIN_STEPS consecutive rises,
 * is a lap counter rather than a path. Withdraw it once and let the
 * poison hold-down keep it quiet; a genuine re-route arrives as a FALL,
 * which resets the floor and costs nothing.
 *
 * MIN_STEPS is what keeps a single honest re-route from tripping this:
 * one worse path replacing a better one is one rise, not three.
 */
#define FLEXNET_CLIMB_RATIO                4   /* x cheapest = a loop */
#define FLEXNET_CLIMB_MIN_STEPS            3   /* consecutive rises */

/* How long the advertisement queue must stay EMPTY before a '3-'
 * end-of-batch may follow a '3+' response, as a multiple of the peer's
 * bucket refill interval.
 *
 * Measured 2026-09-20, IR2UFV -> IW2OHX-12, the '3+' at 18:56:29: we
 * emitted 16 records per frame at one frame per 5 s, the queue hit zero
 * at t+37 s after 146 of 213 records, we sent '3-' — and 3 s later the
 * next 16 records went out. PC/Flexnet sent DISC **20 ms** after that
 * frame. Every one of the nine '3+' exchanges in the capture has the
 * same shape.
 *
 * Two refill intervals is the shortest window that cannot be crossed by
 * the bucket's own cadence, which is what produced the false "empty".
 */
#define FLEXNET_EOB_QUIET_REFILLS          2

/* flex_climb_is_loop() verdicts. */
#define FLEX_CLIMB_OK        0   /* advertise normally */
#define FLEX_CLIMB_WITHDRAW  1   /* poison once — first time we decide */
#define FLEX_CLIMB_SUPPRESS  2   /* already withdrawn; say nothing */

/* Largest finite cost we will put on the wire. PC/Flexnet carries its
   link cost in a 12-bit field — the 4095 saturation in its `L *` table
   is that field pinned — so a larger number is not a worse route to it,
   it is a corrupt one. Above this a destination is not worth
   advertising at all, which is what the climb guard already concludes.
   Kept as a separate backstop so no future call site can reintroduce
   an unrepresentable value. FLEXNET_RTT_INFINITY is exempt: it is the
   withdrawal sentinel, not a cost. */
#define FLEXNET_RTT_WIRE_MAX            4095

/* Records packed into ONE compact CE frame. The wire format is one '3'
   per FRAME, then N fixed-shape records, then '\r' — which is what
   every peer in the mesh already sends us (measured 2026-09-19 over
   17 h: (X)Net fills to 248 info bytes, PC/Flexnet to 205). We were
   emitting one record per I-frame, 15 bytes of a 236-byte PACLEN, so a
   ~210-destination re-dump took 210 frames — 17.6 minutes at the PCF
   bucket rate — and the queue to -12 was non-empty 80 % of the time
   because it was fed at ~27 records/min and drained at 12.

   A token now buys a FRAME, not a record, so the I-frame rate PC/Flexnet
   sees is UNCHANGED. That distinction is the whole safety argument: the
   rc1 flood (§16.2) saturated PCF with ~50 I-frames in under 2 s, and
   nothing here raises frames per second. Bytes per frame is the only
   thing that grows, and it grows to what PCF itself transmits.

   The byte budget stays under the 236-byte PACLEN with headroom for the
   '3' prefix and the '\r' terminator. */
#define FLEXNET_ADVERT_FRAME_BYTES         200
#define FLEXNET_ADVERT_RECS_PCF            16
#define FLEXNET_ADVERT_RECS_XNET           20

/* Loop containment. These two exist because of one incident
   (2026-09-17, RFC §13.3): a test node flapped, IR2UFV withdrew it
   correctly, the peers echoed the route straight back, we re-learned
   it and re-advertised a finite cost — contradicting our own
   withdrawal — and the destination then circulated for half an hour
   with the cost climbing, outliving the node it named.

   Learned routes have NO lifetime of their own. Neither the (X)Net
   1.38 manual nor any capture gives a FlexNet destination a timeout: a
   route lives while the link that taught it is up, and ends with an
   explicit withdrawal (cost 60000 or a '-' frame, PROTOCOL_SPEC §7.4) or
   with that link. (X)Net sends a record only when a cost changes, so a
   stable route goes unmentioned for hours. v2.2.0-v2.6.0 pruned
   learned[] after 3600 s of silence and withdrew the route from every
   other peer: on 2026-10-11 IR2UFV fired 139 prunes/h, all of them live
   routes, and IW2OHX-4 - fed only by a LinBPQ node running the same
   timer - lost destinations for 1-11 min at a time
   (research/qa_v2.6.0_2026-10-11/QA_REPORT.md, B-1).

   The incident that timer was written for (IR2UFX, 2026-09-17) was a
   count-to-infinity phantom plus PC/Flexnet withdrawing only at its
   next '3+' — not a peer dropping a route silently — and the climb
   guard and poison hold-down below handle that shape.

   A full-table '3+' resync was tried in its place and dropped: (X)Net
   answers a mid-session '3+' with a partial batch closed by '3-' —
   once empty, once ~40 of ~170 routes (IW2OHX-14, 2026-10-11) — so its
   answer cannot say what is gone, and (X)Net itself only sends '3+'
   around session setup. LinBPQ peers answer with the whole table but
   always withdraw explicitly, so they never needed it. */

/* FLEXNET_POISON_HOLDDOWN stops us un-poisoning a destination on
   hearsay. A finite path reappearing within seconds of our withdrawal
   is our own poison echoing back through the mesh, not a recovery. A
   direct neighbour is exempt — its return is proven by our own session
   coming up, not by what a peer tells us. */
#define FLEXNET_POISON_HOLDDOWN             90  /* s — don't un-poison */

/* ADVERTISEMENT SCOPE — always exactly what we can CARRY.
 *
 * No longer a compile-time choice: the scope is derived from
 * g_flexnet_l2_transit_enabled, because the two are the same question.
 * `flex_advertise_direct_only()` below is the single place that decides.
 *
 *   FLEXNETL2TRANSIT NO  -> direct neighbours only. All we can deliver
 *                           is a destination adjacent to us, reached by
 *                           the stock digipeat.
 *   FLEXNETL2TRANSIT YES -> everything we know. L2 forwarding carries
 *                           multi-hop, verified IW2OHX-14 -> IR2UFV ->
 *                           IW2OHX-4 -> IQ2LB-6.
 *
 * Encoding it this way makes the black hole unreachable by
 * construction. The history below is why that matters:
 *
 *   - A destination that is our DIRECT neighbour works. (X)Net connects
 *     to it with an AX.25 two-digi chain `<peer>* <us>`, we repeat it
 *     (DIGIFLAG=1) and the frame arrives. Proven: `C IW2OHX-4 IR2UFV`
 *     on IW2OHX-14 connects, with our H-bit set in both directions.
 *
 *   - A destination 2+ hops beyond us DOES NOT work, and RFC §4.3's
 *     premise is why. (X)Net does not send a NetROM L4 CREQ for it: it
 *     sends the SAME two-digi chain and expects us to route the frame
 *     onward at layer 2. We repeat it, all digis are then consumed, the
 *     destination is remote, and no node downstream has any role in the
 *     chain — `*** link failure`. Verified with a destination we had
 *     never answered a path query for, so nothing we said misled the
 *     peer: zero CF frames, CF-TRANSIT-FWD stayed 0.
 *
 * Advertising the second class made IW2OHX-4 install 67 destinations
 * via us and PREFER us (67 vs 48 via PC/Flexnet) — 67 black holes on a
 * live network. Re-advertisement makes peers prefer us, so advertising
 * a route we cannot carry is worse than advertising nothing.
 *
 * That milestone landed: FlexNet_L2Transit() implements the symmetric
 * digi-chain rewriting the real routers use, so the second class is now
 * carryable and advertising it is correct — but only on a node that has
 * L2 forwarding switched on. The decision function sits beside
 * g_flexnet_l2_transit_enabled, further down, so it can see it. */
#define FLEXNET_PATH_CACHE_TTL  14400  /* 4h — covers a full round-robin probe
                                          cycle. With ~190 dests at 60s/probe
                                          the cycle is ~3h, so 4h leaves
                                          headroom and avoids re-rendering
                                          stale fallback paths between probes
                                          for the same target. (item #9 partial) */
/* AX.25's address field holds at most 8 digipeaters, and that ceiling is
   FlexNet's only hop limit — AX.25 has no TTL. It bounds TWO things:
   how far FlexNet_L2Transit() may grow a chain, and how long a path we
   may answer a PATH_REQ with. Answering with more digis than this hands
   the asking peer a chain it cannot express, which is strictly worse
   than silence (see flex_handle_path_req). */
#define FLEXNET_L2_MAX_DIGIS        8
/* How long a departed peer's learned routes stay adoptable. Long enough
   to cover a DISC/SABM cycle (seconds) and an operator restart, short
   enough that a peer genuinely gone does not come back to a stale view. */
#define FLEXNET_LEARNED_ADOPT_MAX_AGE 600
#define FLEXNET_PROBE_TIMEOUT     15   /* seconds before probe times out */
#define FLEXNET_PATH_PROBE_TIMEOUT 15  /* seconds before CE type-6 probe times out */
#define FLEXNET_PATH_PROBE_INTERVAL 60 /* seconds between background path probes (item #10) */
#define FLEXNET_SYSOP_PROBE_GAP    5   /* FLEXPROBE: seconds between sysop probes */
#define FLEXNET_SYSOP_PROBE_RING   8   /* FLEXPROBE: results kept for the listing */

/* flex_send_path_req_ex() failures */
#define FLEX_PROBE_ERR_FULL   (-1)
#define FLEX_PROBE_ERR_NO_NBR (-2)
#define FLEX_PROBE_ERR_BUILD  (-3)

/* FLEXPROBE result states */
#define FLEX_SPROBE_PENDING   0
#define FLEX_SPROBE_ANSWERED  1
#define FLEX_SPROBE_LOOP      2
#define FLEX_SPROBE_WRONG_END 3
#define FLEX_SPROBE_TIMEOUT   4

/* On-disk path cache (v2.x item #1).
   Eliminates the ~3h post-restart re-probe warm-up by reloading the
   last-known path_hops[] + path_updated from a flat file. Entries
   older than FLEXNET_PATH_CACHE_PERSIST_TTL are skipped on load.
   Saved periodically (every FLEXNET_PATH_CACHE_SAVE_INTERVAL seconds)
   from FlexNet_Timer when at least one entry has changed since the
   last save — bounds disk writes without depending on a clean
   shutdown hook. */
#define FLEXNET_PATH_CACHE_FILE         "flexnet_path_cache.dat"
#define FLEXNET_PATH_CACHE_PERSIST_TTL  (5 * 3600)  /* 5h freshness window */
#define FLEXNET_PATH_CACHE_SAVE_INTERVAL 300        /* 5 min */

/* v2.x #3 — multi-FlexNet-neighbour bootstrap.
   Scan all connected L2 links every FLEXNET_PROACTIVE_INIT_INTERVAL
   seconds and send CE init to any FlexNet-mapped peer that doesn't
   yet have a FlexNet session. Without this, two peers can stall
   waiting for each other to send the first CE frame. */
#define FLEXNET_PROACTIVE_INIT_INTERVAL 30

/* CE type-6/7 wire constants (matches flexnetd/ce_proto.c) */
#define CE_PATH_HOP_BYTE_BASE  0x20   /* hop_byte = base + hop_count */
#define CE_PATH_QSO_FIELD_LEN  5      /* fixed 5-char ASCII numeric */
#define CE_PATH_TRACE_BIT      0x40   /* high bit on QSO field byte 0 */
#define CE_PATH_KIND_ROUTE     0
#define CE_PATH_KIND_TRACE     1

/* ── Debug control ──────────────────────────────────────────────────── */
/*
 * Set FLEXNET_DEBUG=1 for verbose protocol trace to console and
 * traffic log to /tmp/flexnet_axudp.log.
 *
 * Rebuild with:  make CFLAGS+="-DFLEXNET_DEBUG=1"
 * Or uncomment:  #define FLEXNET_DEBUG 1
 */
/* #define FLEXNET_DEBUG 1 */
#ifndef FLEXNET_DEBUG
#define FLEXNET_DEBUG 0
#endif

/* ── Production build switch ────────────────────────────────────────────
 *
 * FLEXNET_PROD=1 silences ALL informational FlexNet console output
 * (session lifecycle, route advertisement, neighbour add, etc.). Per-
 * frame trace gated by FLEXNET_DEBUG is silenced separately.
 *
 * Rebuild silent (production):
 *     make CFLAGS+="-DFLEXNET_PROD=1"
 * Rebuild verbose (development — default):
 *     make
 */
#ifndef FLEXNET_PROD
#define FLEXNET_PROD 0
#endif

/* FlexNet_Info — informational Console output, suppressed in production
 * builds (FLEXNET_PROD=1). All previous unconditional
 * FlexNet_Info("FlexNet: ...") sites should use this macro. */
#define FlexNet_Info(...) \
    do { if (!FLEXNET_PROD) Consoleprintf(__VA_ARGS__); } while (0)

/* FlexNet_Trace — the v2.2 transit state-machine lines (RFC §10.1.a:
 * ADVERT-CHECK / BUCKET / POISON / 3PLUS-WALK, plus SEED and
 * NBR-REFRESH). These four are the substitute for unit tests, and
 * "grep, diff and reason about" needs a time base the console does not
 * carry — so they go to the timestamped traffic log as well. Both
 * halves are FLEXNET_DEBUG-gated, so a production build emits neither.
 */
#define FlexNet_Trace(...) \
    do { if (FLEXNET_DEBUG) { FlexNet_Log(__VA_ARGS__); \
                              FlexNet_Info(__VA_ARGS__); } } while (0)

/* ── FlexNet data structures (self-contained) ────────────────────────── */

#ifndef FLEXNET_DEST_DEFINED
#define FLEXNET_DEST_DEFINED

struct FLEXNET_DEST_ENTRY
{
    char callsign[FLEXNET_MAX_CALLSIGN];
    int  ssid_lo;
    int  ssid_hi;
    int  rtt;
    int  is_infinity;
    char via_callsign[FLEXNET_MAX_CALLSIGN];
    int  port;
    int  via_session_idx;   /* index into FlexNetSessions[]; -1 = unknown */
    time_t last_updated;
    /* L3RTT path cache */
    char path_hops[FLEXNET_MAX_PATH_HOPS][FLEXNET_MAX_CALLSIGN];
    int  path_len;          /* 0 = no cached path */
    time_t path_updated;    /* when path was last populated */
};

struct FLEXNET_SESSION
{
    LINKTABLE * LINK;
    int  port;
    BOOL active;
    BOOL got_peer_init;
    /* v2.1.39 — establishment inferred from sustained peer traffic when
       the peer's one-shot type-0 INIT was missed (BPQ recycled our
       LINKTABLE slot mid-session while the peer's L2 link stayed up, so
       its INIT — emitted once at L2 setup — is long gone). Kept separate
       from got_peer_init so the latter stays the literal "we saw the
       peer's INIT frame" signal. See flex_note_peer_established(). */
    BOOL flex_est_inferred;
    BOOL sent_routes;
    int  peer_max_ssid;
    int  keepalive_count;
    long peer_link_time;
    int  our_link_time;
    /* Link-time IIR filter (item #5). Internal state in 10ms ticks;
       our_link_time above stays in 100ms wire units. */
    uint32_t lt_smoothed_10ms;
    uint32_t lt_tx_tick;
    uint32_t lt_sample_count;
    BOOL     lt_tx_pending;
    time_t last_keepalive;
    time_t session_start;
    /* Peer KA shape, captured from the last KA we accepted. Used by
       flex_build_keepalive to echo a matching-shape frame so PC/Flexnet
       (201 B, '2'+199 sp+CR) and (X)Net (241 B, '2'+240 sp, no CR) peers
       each receive what they emit. Zero = no KA seen yet → fall back to
       the (X)Net default. */
    int           peer_ka_len;
    unsigned char peer_ka_term;
    /* v2.10.1 — slow-poller detection; see asmstrucs.h. */
    time_t        peer_ka_rx_at;
    BOOL          peer_polls_slow;
    /* v2.1.12 — PCF active-probe pong heartbeat (see asmstrucs.h). */
    time_t        last_status10;
    /* v2.1.13 — last outbound LT TX; see asmstrucs.h for the rate-
       limit rationale (PCF's link.ts math forces ≥ 320s for PCF). */
    time_t        last_lt_tx;
    /* v2.1.14 — reap hysteresis (see asmstrucs.h). */
    int           reap_strikes;
    /* v2.2.2 — TRUE once we have answered this peer's '3+' and emitted
       the closing '3-'. While set, no compact record may go to this
       peer until its next '3+'. See FLEXNETPCFQUIESCE. Cleared by the
       memset in FlexNet_InitSession, so it cannot survive a reconnect. */
    BOOL          pcf_quiesced;
    time_t        quiesced_since;
    /* v2.6.2 — when we last sent our type-0 INIT; guards the answer to a
       peer re-INIT (flex_reinit_answer). */
    time_t        last_init_tx;
};

#endif

/* ── External LinBPQ globals ─────────────────────────────────────────── */

extern struct DATAMESSAGE * REPLYBUFFER;
extern char MYCALL[];          /* node callsign in AX.25 format (7 bytes) */
extern char MYALIASTEXT[];     /* node alias, 6 chars space-padded, NOT NUL-term */

/* Forward declarations for LinBPQ functions */
extern char * Cmdprintf(TRANSPORTENTRY * Session, char * Bufferptr,
                        const char * format, ...);
extern VOID __cdecl Consoleprintf(const char * format, ...);

/* ── FlexNet globals ─────────────────────────────────────────────────── */

struct FLEXNET_DEST_ENTRY * FlexNetDests = NULL;
/* L2 transit circuits; the struct is defined with its code further down. */
struct FLEXNET_L2_TRANSIT;
static struct FLEXNET_L2_TRANSIT * FlexNetL2Transit = NULL;
static struct FLEXNET_L2_TRANSIT * flex_circuits_calloc(size_t n);
/* Sort scratch for the D listing, one slot per destination row. */
static int * g_dest_order = NULL;
int FlexNetDestCount = 0;

struct FLEXNET_SESSION * FlexNetSessions = NULL;
int FlexNetSessionCount = 0;

struct FLEXNET_PROBE
{
    int  active;
    char target_call[FLEXNET_MAX_CALLSIGN];
    int  target_ssid;       /* -1 = any */
    int  dest_index;        /* index into FlexNetDests[] */
    time_t sent_time;
    BOOL got_reply;
    char reply_hops[FLEXNET_MAX_PATH_HOPS][FLEXNET_MAX_CALLSIGN];
    int  reply_hop_count;
};

struct FLEXNET_PROBE FlexNetProbes[FLEXNET_MAX_PROBES];

/* v2.2 — per-neighbour table of destinations learned FROM this neighbour.
   Used by the periodic transit re-advertisement timer to re-emit these
   destinations into OTHER sessions, with RTT = learned_rtt + link_rtt
   to this session's peer. Split-horizon: never re-advertise back to
   the source session. Defined OUTSIDE the FLEXNET_DEST_DEFINED guard
   (asmstrucs.h defines that guard for FLEXNET_SESSION but doesn't carry
   our new v2.2 types). */
struct FLEXNET_LEARNED_ROUTE
{
    char    dest_call[FLEXNET_MAX_CALLSIGN];
    int     ssid_lo;
    int     ssid_hi;
    int     rtt_at_neighbour;
    time_t  last_heard;
    /* Set by FlexNet_InitSession for the neighbour's own call, never
       cleared: direct neighbours are the load-bearing transit-shape
       carriers, so RFC §5.5 refreshes them on a timer even when their
       RTT hasn't moved. Everything else is emitted on change only. */
    BOOL    is_direct_neighbour;
};

struct FLEXNET_LEARNED_STATE
{
    struct FLEXNET_LEARNED_ROUTE * routes;   /* g_flex_max_routes, owned by flex_tables_alloc() */
    int     count;
    BOOL    dirty;
    time_t  last_advert;
    /* RFC §15 Q6 — anchor for trigger (b). `expected` depends on our
       link RTT to this peer, but walking 200+ learned routes on every
       IIR wiggle would be pathological, so trigger (b) only fires once
       our_link_time has moved >= 1 tick from this anchor. */
    int     lt_anchor;
    /* Whose table this is, and when its session went away. Session
       slots are reused, so the slot index alone cannot tell us whether
       a reconnecting peer is the previous occupant — and rebuilding a
       returning peer's table from scratch is what turns a link blip
       into a full re-advertisement. See flex_learned_adopt(). */
    char    peer_call[20];
    time_t  died_at;
};

/* Parallel to FlexNetSessions[] — indexed by the same session_idx.
   Kept separate from FLEXNET_SESSION so we don't have to modify the
   external struct definition in asmstrucs.h. */
struct FLEXNET_LEARNED_STATE * FlexNetLearned = NULL;

/* v2.2 rc4 — what we have TOLD each peer, per destination (RFC §5.1).
   Same key space as learned[] but indexed by the peer we advertise TO,
   not the peer we learned FROM. This is the source of truth for "does
   this peer need an update?", and it is what makes emission idempotent:
   without it the only way to know what a peer already knows is to
   re-send everything, which is how rc1 flooded PC/Flexnet. */
struct FLEXNET_ADVERTISED_ROUTE
{
    char    dest_call[FLEXNET_MAX_CALLSIGN];
    int     ssid_lo;
    int     ssid_hi;
    /* Last RTT actually put on the wire to this peer. -1 = never
       advertised, which always fires the decision rule and is also
       what suppresses poisoning a route the peer never heard. */
    int     last_advertised_rtt;
    time_t  last_advertised_at;
    /* Queue slot. advs[] doubles as the pending queue so a burst of
       changes to one destination collapses into a single wire frame:
       pending_rtt is overwritten in place while the bucket is dry. */
    BOOL    pending;
    int     pending_rtt;
    /* v2.4 — how much of pending_rtt / last_advertised_rtt is the '+'
       link penalty, so the climb guard can judge the path itself. */
    int     pending_pen;
    int     last_pen;
    /* Count-to-infinity containment (see FLEXNET_CLIMB_RATIO).
       rtt_floor is the cheapest cost seen for this destination and
       PERSISTS across a trip — resetting it was the v2.2.1-rc1 defect,
       because the destination then re-floored at its inflated cost and
       the ladder simply resumed. climb_steps counts consecutive rises
       away from the floor; looping latches once we have declared the
       destination a loop and stays set until its cost is credible
       again. -1 = no floor yet. */
    int     rtt_floor;
    int     climb_steps;
    BOOL    looping;
};

struct FLEXNET_ADVERTISED_STATE
{
    struct FLEXNET_ADVERTISED_ROUTE * advs;  /* g_flex_max_routes, owned by flex_tables_alloc() */
    int     count;
    /* Token bucket (RFC §5.4). Fractional credit, so a 2 s refill on a
       1 s timer tick accumulates correctly instead of truncating to 0. */
    double  tokens;
    time_t  last_tokens_refill;
    /* A trailing '3-' owed to this peer after its `3+` walk drains, and
       the time the queue first went quiet. The '3-' must not go out on
       a MOMENTARILY empty queue: that queue is shared between the walk
       and ordinary change-driven advertisements, so it empties between
       bucket refills while the response is still in flight. See
       FLEXNET_EOB_QUIET_REFILLS. */
    BOOL    eob_pending;
    time_t  eob_empty_since;
    BOOL    warned_full;
};

struct FLEXNET_ADVERTISED_STATE * FlexNetAdvertised = NULL;

/* Empty one slot's per-neighbour table but keep its storage: the routes
   live in a block of their own, so a struct memset would drop it. */
static void flex_learned_clear(int idx)
{
    struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[idx];
    struct FLEXNET_LEARNED_ROUTE * keep = st->routes;
    memset(st, 0, sizeof(*st));
    st->routes = keep;
    if (keep) memset(keep, 0, sizeof(*keep) * (size_t)g_flex_max_routes);
}

static void flex_adv_clear(int idx)
{
    struct FLEXNET_ADVERTISED_STATE * st = &FlexNetAdvertised[idx];
    struct FLEXNET_ADVERTISED_ROUTE * keep = st->advs;
    memset(st, 0, sizeof(*st));
    st->advs = keep;
    if (keep) memset(keep, 0, sizeof(*keep) * (size_t)g_flex_max_routes);
}

/* v2.2 — in-flight transit-forwarded NetROM L4 sessions. One entry
   per CREQ we accept and forward to a downstream neighbour. */
struct FLEXNET_TRANSIT_SESSION
{
    BOOL    active;
    int     in_session_idx;
    int     in_circuit_index;
    int     in_circuit_id;
    int     out_session_idx;
    int     out_circuit_index;
    int     out_circuit_id;
    char    origin_user[7];
    char    origin_node[7];
    char    dest_call[7];
    time_t  last_activity;
};

struct FLEXNET_TRANSIT_SESSION FlexNetTransitSessions[FLEXNET_MAX_TRANSIT_SESSIONS];

/* FLEXNETTRANSIT directive master enable.
   Compiled default NO — RFC §15 Q2 as superseded 2026-09-14 (rc4 D1).
   Transit is a role a node opts into, never one it inherits by omission:
   a YES default silently enabled re-advertisement on any node whose
   bpq32.cfg lacked the directive, which is how production ended up
   emitting transit records for months. When FALSE the node behaves as a
   pure v2.1 behaviour — no re-advertisement, no CREQ forwarding, no transit
   bookkeeping. A transit node must set `FLEXNETTRANSIT YES` explicitly. */
BOOL g_flexnet_transit_enabled = FALSE;

/* FLEXNETPATHFORWARD — relay CE type-6 path traversals (see
   flex_forward_path_req). Separate switch, separately defaulted off:
   forwarding puts our callsign into other stations' path queries and
   generates a frame per hop, which is router behaviour a node should
   not begin doing because it inherited a setting. */
BOOL g_flexnet_path_forward_enabled = FALSE;
static unsigned long g_path_fwd_sent     = 0;
static unsigned long g_path_fwd_declined = 0;
static unsigned long g_path_rep_relayed  = 0;

/* FLEXNETL2TRANSIT — the L2 forwarding switch (see FlexNet_L2Transit).
   Default NO, and deliberately a SEPARATE directive from
   FLEXNETTRANSIT: advertising routes is comparatively harmless, whereas
   rewriting other stations' frames is not something a node should begin
   doing because it inherited a setting. Requires FLEXNETTRANSIT too —
   carrying traffic for destinations we do not advertise would be
   pointless, and advertising without carrying is the black hole this
   whole exercise started from. */
BOOL g_flexnet_l2_transit_enabled = FALSE;

/* FLEXNETCROSSPORT — routes learned on one port are offered to FlexNet
   neighbours on the others, and L2 forwarding carries the frames across.
   Default NO: up to v2.5 a node kept each port's routes to that port,
   because forwarding left on the arrival port; a node that starts
   bridging its RF and AXUDP neighbours changes the mesh around it, so it
   is opted into. Needs FLEXNETTRANSIT and FLEXNETL2TRANSIT. */
BOOL g_flexnet_crossport_enabled = FALSE;

/* FLEXNETPCFQUIESCE — after answering a PC/Flexnet peer's '3+', send it
   no further compact records until its next '3+'. Default YES: this is
   the fix for the IR2UFV <-> IW2OHX-12 teardown, open since 2026-09-18.

   Measured on the 20.9 h quiet capture of 2026-09-21/22 (no poller
   touched a node; see research/link_stability_2026-09-22/):

     - 30 inbound '3+', 32 independent teardowns, and every one of the
       30 transactions ended the session.
     - PC/Flexnet sends DISC/DM **synchronously** on one of our record
       frames: 30 of 32 teardowns land within 0.06 s of one.
     - After we close the answer with '3-', PC/Flexnet accepts at most
       TWO further record frames: 10 transactions died on the 1st, 20 on
       the 2nd, none on the 0th and none reached a 3rd.
     - It is not the content. 'IW2OHX-14 = 2' went out 614 times
       harmlessly and 14 times fatally; 'IR2UFV 0-8 = 1', 617 vs 11.
     - It is not the '3-' placement. 549 unsolicited '3-' followed
       within 5 s by a record — the exact shape rc3's quiet window was
       written for — produced ZERO teardowns outside a transaction.

   So PC/Flexnet tolerates our unsolicited records until it has done a
   '3+' exchange, and treats them as a protocol error afterwards. That
   matches PROTOCOL_SPEC 2.6: routes are exchanged INSIDE a '3+'..'3-'
   transaction at cycle boundaries, not pushed. PC/Flexnet itself obeys
   that — 162 record frames to our 5583 over the same capture — so the
   event-driven push rc4 introduced is the outlier, not its reaction.

   Scope is deliberately the PCF family only (flex_peer_is_pcf). (X)Net
   never sent a single '3+' in the same capture, so it would never arm
   this anyway; keeping the gate explicit means the known-good IW2OHX-14
   link cannot be changed by this release. */
BOOL g_flexnet_pcf_quiesce = TRUE;

/* FLEXNETCFALLBACK — v2.12: a plain `C <call>` that went to NET/ROM and
   timed out is tried again over FlexNet when FlexNet has a route to the
   call. Default YES. In the v2.6.0 QA pass a call in both tables failed
   after 90 s over a NET/ROM path whose CREQ nobody answered, while the
   same call over FlexNet connected in 0.5 s. */
BOOL g_flexnet_cfallback_enabled = TRUE;

/* Should a failed NET/ROM connect be retried over FlexNet?
 *
 * @param enabled     FLEXNETCFALLBACK
 * @param service     the session's NET/ROM-X service, -1 for a plain connect
 * @param spy         the connect asked for the BBS callsign (`Z`)
 * @param has_partner a user session is waiting for the result
 * @param flex_port   FlexNet_FindRoute() for the call, > 0 when routed
 * @return TRUE to retry over FlexNet
 * @note A service connect names an application on a NET/ROM node, which
 *       a FlexNet connect cannot address; a spy connect changes the
 *       calling callsign, which the retry cannot reproduce.
 */
BOOL FlexNet_CFallbackWanted(BOOL enabled, int service, BOOL spy,
                             BOOL has_partner, int flex_port)
{
    return enabled && service == -1 && !spy && has_partner && flex_port > 0;
}

BOOL FlexNet_CFallbackEnabled(void)
{
    return g_flexnet_cfallback_enabled;
}

/* FLEXNETCBYCOST — v2.14: a plain `C <call>` for a call in both the
   NET/ROM and the FlexNet table goes the cheaper way, instead of NET/ROM
   always first. Default YES; NO restores the v2.12 order (NET/ROM, then
   FLEXNETCFALLBACK). FLEXNETCHOPCOST is the FlexNet cost one NET/ROM hop
   counts as when the NET/ROM route has only a quality. */
BOOL g_flexnet_cbycost_enabled = TRUE;
#define FLEXNET_CHOPCOST_DEFAULT 10
#define FLEXNET_CHOPCOST_MAX     6000
int  g_flexnet_chopcost = FLEXNET_CHOPCOST_DEFAULT;

/* FLEXNETL2FRAMELEN — v2.15.1: the longest whole AX.25 frame (address
   field + digis + control + PID + info, no FCS) an I-frame we originate
   may have. 272 = 14 address + 2 + 256 info, the classic "frame without
   digis" maximum. 2026-12-30/2027-01-01: every frame over 272 bytes on
   the IQ2LB <-> IW2OHX-4 9k6 hop arrived with byte 273 turned into NUL
   (`6 WAMPES` read `6 WAM ES`), under (X)Net and LinBPQ at IQ2LB and with
   TNC2H and TNC3S at -4. A 3-digi FlexNet chain (37-byte header) plus
   PACLEN 236 is 273 bytes; with 0-2 digis the cap is above 236 and
   nothing changes. 0 turns the cap off. */
#define FLEXNET_L2_FRAMELEN_DEFAULT 272
#define FLEXNET_L2_FRAMELEN_MIN     80
#define FLEXNET_L2_FRAMELEN_MAX     330
#define FLEXNET_L2_INFO_FLOOR       32
int  g_flexnet_l2_framelen = FLEXNET_L2_FRAMELEN_DEFAULT;
static unsigned long g_l2_framelen_splits = 0;

/* 192 is the classic NET/ROM default link quality: the per-hop decay the
   hop estimate assumes beyond the first hop, whose quality is known. */
#define FLEXNET_NR_REF_QUALITY 192
#define FLEXNET_NR_MAX_HOPS    30

/* FlexNet-equivalent cost of a NET/ROM route known only by quality.
 *
 * @param quality     the route's quality to the destination (1-255)
 * @param nbr_quality the quality of the first-hop neighbour
 * @param hop_cost    FLEXNETCHOPCOST, cost units (100 ms) per hop
 * @return hops x hop_cost, or -1 when the route is unusable
 * @note Hops are counted from the neighbour's quality down to the route's,
 *       each further hop multiplying by 192/256 and stopping at the nearer
 *       step, so a route at the neighbour's own quality is one hop.
 */
int FlexNet_NetromQualityCost(int quality, int nbr_quality, int hop_cost)
{
    if (quality <= 0 || hop_cost < 0)
        return -1;
    if (nbr_quality <= 0 || nbr_quality > 255)
        nbr_quality = quality;

    int  hops = 1;
    long pred = nbr_quality;
    while (hops < FLEXNET_NR_MAX_HOPS && pred > quality)
    {
        long next = pred * FLEXNET_NR_REF_QUALITY / 256;
        if (pred - quality <= (pred - next) / 2)
            break;
        pred = next;
        hops++;
    }
    long cost = (long)hops * hop_cost;
    return cost < FLEXNET_RTT_INFINITY ? (int)cost : FLEXNET_RTT_INFINITY - 1;
}

/* FlexNet cost of an INP3 route.
 *
 * @param stt the route's INP3 trip time: one way, 10 ms units
 * @return the round trip in 100 ms units (at least 1), or -1 when the
 *         route is withdrawn (60000)
 */
int FlexNet_Inp3Cost(int stt)
{
    if (stt < 0 || stt >= 60000)
        return -1;
    int cost = (2 * stt + 5) / 10;
    return cost < 1 ? 1 : cost;
}

/* Should a call in both tables be connected over FlexNet?
 *
 * @param enabled     FLEXNETCBYCOST
 * @param netrom_cost FlexNet_NetromQualityCost / FlexNet_Inp3Cost of the
 *                    route NET/ROM would use; -1 if it has none usable
 * @param flex_cost   FlexNet_RouteCost(); -1 if FlexNet has no route
 * @return TRUE for FlexNet. A tie stays on NET/ROM, the stock path.
 */
BOOL FlexNet_CPrefersFlexNet(BOOL enabled, int netrom_cost, int flex_cost)
{
    if (!enabled || flex_cost < 0 || flex_cost >= FLEXNET_RTT_INFINITY)
        return FALSE;
    return netrom_cost < 0 || flex_cost < netrom_cost;
}

BOOL FlexNet_CByCostEnabled(void)
{
    return g_flexnet_cbycost_enabled;
}

/* ── Node registry (v2.14) ─────────────────────────────────────────────
 *
 * FLEXNETREGISTER YES sends one small JSON report about the node (never
 * about its users or traffic) 2 min after start-up and then about once a
 * day, to http://FLEXNETREGISTERHOST/flexnet/register. Off by default.
 * The POST runs in its own thread: a dead or slow server must never hold
 * the main loop, where even 1 s drops FlexNet links. Plan and privacy
 * terms: plans/node-registry/README.md.
 */
#define FLEX_REG_HOST_DEFAULT "gw.iw2ohx.net"
#define FLEX_REG_PATH         "/flexnet/register"
#define FLEX_REG_HOST_MAX     64
#define FLEX_REG_INFO_MAX     80
#define FLEX_REG_FIRST_DELAY  120
#define FLEX_REG_PERIOD       86400
#define FLEX_REG_JITTER       3600
#define FLEX_REG_RETRY        21600
#define FLEX_REG_BODY_MAX     1024
#define FLEX_REG_REPLY_MAX    2048

BOOL g_flexnet_register = FALSE;
char g_flexnet_register_host[FLEX_REG_HOST_MAX + 1] = FLEX_REG_HOST_DEFAULT;
char g_flexnet_register_info[FLEX_REG_INFO_MAX + 1] = "";

struct FlexRegReport
{
    char callsign[12];
    char alias[10];
    char flexnet_version[16];
    char linbpq_version[24];
    const char * os;
    int  links_axudp;
    int  links_kiss;
    BOOL transit;
    BOOL l2transit;
    BOOL crossport;
    int  destinations;
    char locator[8];
    char info[FLEX_REG_INFO_MAX + 1];
};

static void flex_registry_poll(time_t now);

/* `KEY text` directive: the rest of the line, blanks trimmed, cut at cap-1
 * bytes. Returns 1 if the line is KEY, 0 otherwise. */
static int flex_parse_text_line(const char * line, const char * key,
                                char * out, size_t cap)
{
    while (*line == ' ' || *line == '\t') line++;
    size_t klen = strlen(key);
    for (size_t i = 0; i < klen; i++)
        if (toupper((unsigned char)line[i]) != key[i]) return 0;
    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 0;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    size_t n = 0;
    while (p[n] && p[n] != '\r' && p[n] != '\n') n++;
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
    if (n > cap - 1) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    return 1;
}

/* A registry host name: letters, digits, dots and hyphens only, since it
 * goes into the Host header and the resolver as written. */
static BOOL flex_registry_host_ok(const char * h)
{
    if (!h[0]) return FALSE;
    for (const char * p = h; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-')
            return FALSE;
    return TRUE;
}

/* A Maidenhead locator of 4, 6 or 8 characters, normalised to its first
 * 6 (AA00aa) or 4 when that is all there is; "" for anything else,
 * including LinBPQ's LAT:LON form, so exact coordinates are never sent. */
static void flex_registry_locator(const char * in, char * out, size_t cap)
{
    out[0] = '\0';
    size_t n = strlen(in);
    while (n > 0 && in[n - 1] == ' ') n--;
    if ((n != 4 && n != 6 && n != 8) || cap < 7) return;

    char l[8];
    for (size_t i = 0; i < n && i < 6; i++)
        l[i] = in[i];
    if (toupper((unsigned char)l[0]) < 'A' || toupper((unsigned char)l[0]) > 'R' ||
        toupper((unsigned char)l[1]) < 'A' || toupper((unsigned char)l[1]) > 'R' ||
        !isdigit((unsigned char)l[2]) || !isdigit((unsigned char)l[3]))
        return;
    if (n >= 6 &&
        (toupper((unsigned char)l[4]) < 'A' || toupper((unsigned char)l[4]) > 'X' ||
         toupper((unsigned char)l[5]) < 'A' || toupper((unsigned char)l[5]) > 'X'))
        return;
    if (n == 8 && (!isdigit((unsigned char)in[6]) || !isdigit((unsigned char)in[7])))
        return;

    size_t keep = n >= 6 ? 6 : 4;
    for (size_t i = 0; i < keep; i++)
        out[i] = (char)(i < 2 ? toupper((unsigned char)l[i])
                        : i < 4 ? l[i] : tolower((unsigned char)l[i]));
    out[keep] = '\0';
}

/* Append s to out as a JSON string. Bytes above 0x7E become '?': the info
 * text comes from bpq32.cfg in whatever code page the sysop used, and
 * one invalid UTF-8 byte would make the server refuse the whole report.
 * Returns the new length, or -1 when it does not fit. */
static int flex_json_str(char * out, size_t cap, int len, const char * s)
{
    if (len < 0) return -1;
    size_t n = (size_t)len;
    if (n + 1 >= cap) return -1;
    out[n++] = '"';
    for (const unsigned char * p = (const unsigned char *)s; *p; p++)
    {
        char esc[8];
        size_t el;
        if (*p == '"' || *p == '\\')
        {
            esc[0] = '\\'; esc[1] = (char)*p; el = 2;
        }
        else if (*p < 0x20)
            el = (size_t)snprintf(esc, sizeof(esc), "\\u%04x", *p);
        else
        {
            esc[0] = *p > 0x7E ? '?' : (char)*p; el = 1;
        }
        if (n + el + 1 >= cap) return -1;
        memcpy(out + n, esc, el);
        n += el;
    }
    if (n + 1 >= cap) return -1;
    out[n++] = '"';
    out[n] = '\0';
    return (int)n;
}

static int flex_json_raw(char * out, size_t cap, int len, const char * fmt, ...)
{
    if (len < 0 || (size_t)len >= cap) return -1;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(out + len, cap - (size_t)len, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= cap - (size_t)len) return -1;
    return len + w;
}

/* The registry report as JSON. Locator and info appear only when set.
 *
 * @return the length written to out, or -1 when it does not fit in cap
 */
static int flex_registry_json(const struct FlexRegReport * r, char * out,
                              size_t cap)
{
    int n = flex_json_raw(out, cap, 0, "{\"callsign\":");
    n = flex_json_str(out, cap, n, r->callsign);
    n = flex_json_raw(out, cap, n, ",\"alias\":");
    n = flex_json_str(out, cap, n, r->alias);
    n = flex_json_raw(out, cap, n, ",\"flexnet_version\":");
    n = flex_json_str(out, cap, n, r->flexnet_version);
    n = flex_json_raw(out, cap, n, ",\"linbpq_version\":");
    n = flex_json_str(out, cap, n, r->linbpq_version);
    n = flex_json_raw(out, cap, n, ",\"os\":");
    n = flex_json_str(out, cap, n, r->os ? r->os : "");
    n = flex_json_raw(out, cap, n,
                      ",\"links\":{\"axudp\":%d,\"kiss\":%d},\"roles\":[",
                      r->links_axudp, r->links_kiss);
    const char * sep = "";
    if (r->transit)   { n = flex_json_raw(out, cap, n, "%s\"transit\"", sep); sep = ","; }
    if (r->l2transit) { n = flex_json_raw(out, cap, n, "%s\"l2transit\"", sep); sep = ","; }
    if (r->crossport) { n = flex_json_raw(out, cap, n, "%s\"crossport\"", sep); }
    n = flex_json_raw(out, cap, n, "],\"destinations\":%d", r->destinations);
    if (r->locator[0])
    {
        n = flex_json_raw(out, cap, n, ",\"locator\":");
        n = flex_json_str(out, cap, n, r->locator);
    }
    if (r->info[0])
    {
        n = flex_json_raw(out, cap, n, ",\"info\":");
        n = flex_json_str(out, cap, n, r->info);
    }
    return flex_json_raw(out, cap, n, "}");
}

/* The registry's HTTP answer: status code, and the release it names in a
 * body of the form "ok latest=2.14.0" (latest stays "" if none or if it
 * is not a dotted version).
 *
 * @return the HTTP status, or -1 for a reply that is not HTTP
 */
static int flex_registry_parse_reply(const char * reply, char * latest,
                                     size_t cap)
{
    latest[0] = '\0';
    if (strncmp(reply, "HTTP/1.", 7) != 0 || !reply[7] || reply[8] != ' ')
        return -1;
    int status = 0;
    for (int i = 9; i < 12; i++)
    {
        if (!isdigit((unsigned char)reply[i])) return -1;
        status = status * 10 + (reply[i] - '0');
    }
    const char * body = strstr(reply, "\r\n\r\n");
    if (!body) return status;
    const char * l = strstr(body + 4, "latest=");
    if (!l) return status;
    l += 7;
    size_t n = 0;
    while ((isdigit((unsigned char)l[n]) || l[n] == '.') && n < cap - 1) n++;
    if (n == 0 || !isdigit((unsigned char)l[0]) || !isdigit((unsigned char)l[n - 1]))
        return status;
    memcpy(latest, l, n);
    latest[n] = '\0';
    return status;
}

/* Compare dotted versions ("2.14.0", an optional leading 'v' ignored).
 * @return <0, 0 or >0 as a is older than, equal to or newer than b */
static int flex_version_cmp(const char * a, const char * b)
{
    if (*a == 'v' || *a == 'V') a++;
    if (*b == 'v' || *b == 'V') b++;
    while (*a || *b)
    {
        long x = strtol(a, (char **)&a, 10);
        long y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
        if (!isdigit((unsigned char)*a) && *a) break;
        if (!isdigit((unsigned char)*b) && *b) break;
    }
    return 0;
}

int FlexNet_CHopCost(void)
{
    return g_flexnet_chopcost;
}

/* FLEXNETLT3BYTE — accept a 3-byte "1n\r" as LINK_TIME. Default NO, so
   production cannot inherit it.

   Captured 2026-09-17: (X)Net answers our 3-byte LT within 1 ms, and the
   reply's LENGTH follows the VALUE — IW2OHX-4 sends '1600\r',
   IW2OHX-12 '12348\r', IW2OHX-14 '10\r'. But flex_parse_ce_frame only
   reaches CE_FRAME_LINK_TIME for len > 3, so the STATUS_10 / STATUS_1N
   branches claim the 3-byte forms and we discard exactly the SMALLEST
   link times — the ones a fast link reports. `lt_sample` has fired twice
   each for -4 and -12 and never once for -14.

   It matters because our_link_time is the second term in every cost we
   advertise (expected = learned_rtt + our_link_time); with no sample
   folded it stays at the 2 FlexNet_InitSession seeds.

   Gated rather than simply fixed: the LINK_TIME path REPLIES, so
   enabling this makes us answer frames we currently ignore, a cadence
   change on any link whose peer reports a single-digit time.
   PC/Flexnet is unaffected either way — it already sends len > 3. */
BOOL g_flexnet_lt3byte_enabled = FALSE;

/* v2.4 — PER-LINK ROUTING OPTIONS.
 *
 * A suffix on the F flag of an AXUDP MAP entry, using the six options
 * the (X)Net 1.38 manual defines for its FlexNet links (§4.3.24.3.1):
 *
 *   F-   the neighbour itself is not advertised; what is behind it is
 *   F!   the neighbour only, nothing behind it
 *   F>   neither — a private or internal link
 *   F=   as '!', and this neighbour is sent nothing but our own records
 *   F+   everything learned over the link costs FLEXNET_LINK_PENALTY more
 *   F)   the link is left out of FL for non-sysops (display only)
 *
 * Options NARROW what FLEXNETTRANSIT allows and never widen it: every
 * one of them either removes a source from flex_expected_rtt(), removes
 * a target in flex_advertise_check(), or raises a cost. With transit
 * off only '+' (the D table) and ')' (FL) have anything to act on.
 *
 * The bits are what the code tests; '>' and '=' are composites. */
#define FLEX_LOPT_NO_NBR      0x01   /* '-' and '>' */
#define FLEX_LOPT_NO_BEHIND   0x02   /* '!', '>' and '=' */
#define FLEX_LOPT_OWN_ONLY    0x04   /* '=' */
#define FLEX_LOPT_PENALTY     0x08   /* '+' */
#define FLEX_LOPT_HIDDEN      0x10   /* ')' */

/* The manual gives '+' as 2000 run-time points and equates that with
   about 200 s, i.e. 100 ms per point — the unit flex_build_route_rec()
   puts on the wire, so the constant needs no conversion. */
#define FLEXNET_LINK_PENALTY  2000

/* How often the MAP options of live sessions are re-read. They live in
   the AXIP port's arp table, which a port re-read rebuilds; polling is
   what lets that edit act on a link that stays up. */
#define FLEXNET_LINK_OPTS_POLL   5   /* s */
#define FLEXNET_REELECT_POLL    30   /* s, v2.14.1 next-hop re-election */

/* Options in force per session, parallel to FlexNetSessions[]. Kept out
   of FLEXNET_SESSION because that struct is defined twice (asmstrucs.h
   and the fallback above) and must not drift. */
static int    * g_link_opts = NULL;
static time_t g_link_opts_polled = 0;
static time_t g_reelect_polled   = 0;

/* v2.5 — when we last ECHOED a KA to this session. Parallel to
   FlexNetSessions[] for the same reason as g_link_opts. */
static time_t * g_ka_echo_at = NULL;

/* At most one echo per session per gap. Two LinBPQ nodes both echo every
   KA, so without this they echo each other indefinitely: 13093 KAs in
   about 3 minutes on the first LinBPQ-LinBPQ link (KISS test bed,
   2026-10-04). (X)Net and PC/Flexnet never echo an echo, which is why
   AXUDP never showed it. Keyed on our echoes, not on every KA we send, so
   the KA we open a session with does not cost an (X)Net peer its echo;
   (X)Net's own KA cadence (189 s) is well outside the gap. */
#define FLEXNET_KA_ECHO_GAP  60   /* s */

/* Echo the KA that just arrived on session `sidx`? Stamps the echo when
 * the answer is yes. */
static BOOL flex_ka_should_echo(int sidx, BOOL peer_is_pcf, time_t now)
{
    if (sidx < 0 || sidx >= g_flex_max_sessions) return FALSE;
    if (!peer_is_pcf && now - g_ka_echo_at[sidx] < FLEXNET_KA_ECHO_GAP)
        return FALSE;
    g_ka_echo_at[sidx] = now;
    return TRUE;
}

/* v2.10.1 — a peer whose CR-terminated keepalives come at least this far
   apart is a slow poller, not PC/Flexnet. Captured 2026-11-17: WAMPES
   sends '2' + 199 spaces + CR every 300 s and times its poll against the
   next type-1 it receives; PC/Flexnet sends the same bytes every ~16 s
   (research/xnet14-pcf-2026-06-02.pcapng). Treated as PC/Flexnet, WAMPES
   was answered only every 329 s, so each poll waited 29 s longer than the
   last and its cost for the link climbed 5 -> 40 -> 103 -> 187 in 17 min. */
#define FLEXNET_SLOW_POLL_GAP  200  /* s */

/* Is the keepalive that arrives at `now` from a slow poller?
 *
 * @param term  last byte of the keepalive ('\r' = PC/Flexnet shape)
 * @param prev  when the previous keepalive from this peer arrived, 0 if none
 * @param now   arrival time of this one
 * @return TRUE only for a CR-terminated keepalive at least
 *         FLEXNET_SLOW_POLL_GAP after the previous one. Re-evaluated on every
 *         keepalive, so one quiet spell from PC/Flexnet flips back at once.
 */
static BOOL flex_ka_gap_is_slow(unsigned char term, time_t prev, time_t now)
{
    if (term != '\r' || prev == 0 || now < prev) return FALSE;
    return (now - prev) >= FLEXNET_SLOW_POLL_GAP;
}

/* Parse the option characters after the F of a MAP entry.
 *
 * @param suffix   the characters after 'F', NUL-terminated
 * @param opts_out receives the FLEX_LOPT_* bits; 0 on failure
 * @return 0 on success, -1 on an unknown character or NULL argument
 * @note Any combination is accepted ('F+)' is a penalised, hidden link).
 *       Combinations compose bitwise, so 'F-!' is the same as 'F>'.
 */
int FlexNet_ParseLinkOpts(const char * suffix, int * opts_out)
{
    int opts = 0;

    if (!opts_out) return -1;
    *opts_out = 0;
    if (!suffix) return -1;

    for (const char * c = suffix; *c; c++)
    {
        switch (*c)
        {
        case '-': opts |= FLEX_LOPT_NO_NBR;                        break;
        case '!': opts |= FLEX_LOPT_NO_BEHIND;                     break;
        case '>': opts |= FLEX_LOPT_NO_NBR | FLEX_LOPT_NO_BEHIND;  break;
        case '=': opts |= FLEX_LOPT_NO_BEHIND | FLEX_LOPT_OWN_ONLY; break;
        case '+': opts |= FLEX_LOPT_PENALTY;                       break;
        case ')': opts |= FLEX_LOPT_HIDDEN;                        break;
        default:  return -1;
        }
    }
    *opts_out = opts;
    return 0;
}

/* Canonical spelling of a set of options, "F" included, for FL and the
 * console. Writes "F" for no options.
 */
static void flex_link_opts_format(int opts, char * out, size_t outlen)
{
    char   tmp[8];
    size_t n = 0;

    tmp[n++] = 'F';
    if (opts & FLEX_LOPT_OWN_ONLY)
    {
        if (opts & FLEX_LOPT_NO_NBR) tmp[n++] = '-';
        tmp[n++] = '=';
    }
    else if ((opts & FLEX_LOPT_NO_NBR) && (opts & FLEX_LOPT_NO_BEHIND))
        tmp[n++] = '>';
    else if (opts & FLEX_LOPT_NO_NBR)
        tmp[n++] = '-';
    else if (opts & FLEX_LOPT_NO_BEHIND)
        tmp[n++] = '!';
    if (opts & FLEX_LOPT_PENALTY) tmp[n++] = '+';
    if (opts & FLEX_LOPT_HIDDEN)  tmp[n++] = ')';
    tmp[n] = '\0';

    if (!out || outlen == 0) return;
    snprintf(out, outlen, "%s", tmp);
}

/* May a destination learned over a link with `opts` be offered onward?
 * `is_neighbour` is TRUE when the destination is that link's peer
 * itself rather than something behind it.
 */
static BOOL flex_link_opts_source_allows(int opts, BOOL is_neighbour)
{
    if (is_neighbour) return (opts & FLEX_LOPT_NO_NBR)    ? FALSE : TRUE;
    return                   (opts & FLEX_LOPT_NO_BEHIND) ? FALSE : TRUE;
}

/* Cost of a route learned over a link with `opts`. The withdrawal
 * sentinel and the RTT=0 marker pass through untouched — they are
 * signals, not costs — and a penalised cost never reaches the sentinel.
 */
static int flex_link_opts_cost(int opts, int rtt)
{
    if (!(opts & FLEX_LOPT_PENALTY)) return rtt;
    if (rtt <= 0 || rtt >= FLEXNET_RTT_INFINITY) return rtt;
    if (rtt >= FLEXNET_RTT_INFINITY - FLEXNET_LINK_PENALTY)
        return FLEXNET_RTT_INFINITY - 1;
    return rtt + FLEXNET_LINK_PENALTY;
}

static int flex_sess_link_opts(int sess_idx)
{
    if (sess_idx < 0 || sess_idx >= g_flex_max_sessions) return 0;
    return g_link_opts[sess_idx];
}

/* L2 forwarding outcome counters, surfaced by `FL`. `declined` being
   large is not a fault: it counts every frame we looked at and left to
   the stock digipeat, which is the correct answer for an adjacent
   destination. */
static unsigned long g_l2_fwd_extended = 0;
static unsigned long g_l2_fwd_contracted = 0;
static unsigned long g_l2_fwd_declined = 0;
/* Circuit-table events: a hop re-pinned (its session died, or a new
   connection followed a teardown), a frame dropped because it looped back
   to us, a silent or closed slot reclaimed because the table was full. */
static unsigned long g_l2_fwd_repinned = 0;
static unsigned long g_l2_fwd_looped = 0;
static unsigned long g_l2_fwd_evicted = 0;
/* Frames L2 forwarding sent out of a port other than the one they came
   in on (FLEXNETCROSSPORT, or a FLEXNETEXTERNAL station). */
static unsigned long g_l2_fwd_crossport = 0;
/* v2.10 range relay (FlexNet_RangeRelayOut/Back) */
static unsigned long g_relay_out = 0, g_relay_back = 0, g_relay_drop = 0;
static int flex_relay_live(void);
static int flex_l2_active_circuits(void);

/* Cross-port routing is in force: advertise across ports and carry the
   frames. Without L2 forwarding nothing could carry them. */
static BOOL flex_crossport_active(void)
{
    return g_flexnet_crossport_enabled && g_flexnet_transit_enabled &&
           g_flexnet_l2_transit_enabled;
}

/* Advertisement scope — see the note beside the bucket constants.
   We advertise exactly what we can carry: direct neighbours only until
   L2 forwarding is switched on, everything once it is. */
static BOOL flex_advertise_direct_only(void)
{
    return !g_flexnet_l2_transit_enabled;
}

/* B-5 — is this L2 link connected? BPQ's own rule is L2STATE >= 5
 * (L3Code.c, Cmd.c, CommonCode.c): 5 is connected and 6 is connected
 * with a REJ outstanding, entered on any out-of-sequence I-frame
 * (L2Code.c, "REJ?"). FlexNet tested "== 5", so one lost frame made a
 * healthy link look dead - to the session reaper, the link keeper, the
 * FL display and the proactive init scan alike. */
static BOOL flex_l2_connected(const LINKTABLE * L)
{
    return L && L->L2STATE >= 5;
}

/* B-5 — session reaper decision, one slot per call.
 *
 * Grace is in SECONDS. It used to be FLEXNET_REAP_STRIKES (3)
 * consecutive passes of FlexNet_Timer, which L2TimerProc calls every
 * 100 ms - 300 ms of a non-5 L2STATE, i.e. one REJ. A LINK that is gone
 * (NULL) is reaped at once; a disconnecting or zeroed one after
 * FLEXNET_REAP_GRACE seconds without recovering, which is long enough
 * for BPQ to move a peer into a new LINKTABLE slot (the migration below)
 * and short enough that a dead peer's routes are withdrawn promptly.
 * `bad_since` is per slot, 0 while healthy. */
#define FLEXNET_REAP_GRACE  5   /* s */
#define FLEX_REAP_KEEP      0
#define FLEX_REAP_WAIT      1
#define FLEX_REAP_NOW       2

static int flex_reap_decide(const LINKTABLE * L, time_t * bad_since,
                            time_t now)
{
    if (!L)
        return FLEX_REAP_NOW;
    if (flex_l2_connected(L) && L->LINKCALL[0] != 0)
    {
        *bad_since = 0;
        return FLEX_REAP_KEEP;
    }
    if (*bad_since == 0)
        *bad_since = now;
    return (now - *bad_since) >= FLEXNET_REAP_GRACE ? FLEX_REAP_NOW
                                                   : FLEX_REAP_WAIT;
}
static time_t * g_reap_bad_since = NULL;

/* B-3 — the neighbour's own entry has been entered for this session
   (flex_add_neighbour_entry). Parallel to FlexNetSessions[]. */
static BOOL * g_nbr_entered = NULL;

/* v2.12 FLRESET — when the sysop's routing reset went out on a session,
   0 = none pending. Parallel to FlexNetSessions[] like g_link_opts[]: the
   session struct is defined twice. */
static time_t * g_reset_tx = NULL;

/* How long a LinBPQ neighbour's init after our FLRESET counts as its
   answer. The 2026-11-17 capture saw an answer 22 ms after the reset on
   AXUDP; 30 s leaves room for a 1200 Bd channel with a queue in front. */
#define FLEXNET_RESET_WAIT 30   /* s */

#define FLEX_RESET_NONE    0
#define FLEX_RESET_WAITING 1
#define FLEX_RESET_EXPIRED 2

static int flex_reset_state(time_t reset_tx, time_t now)
{
    if (reset_tx == 0) return FLEX_RESET_NONE;
    /* now < reset_tx: wall clock stepped back; expire, never wedge. */
    if (now < reset_tx || now - reset_tx >= FLEXNET_RESET_WAIT)
        return FLEX_RESET_EXPIRED;
    return FLEX_RESET_WAITING;
}

/* FLRESET arguments: `<call>[-ssid] [<port>]`. A bare call means SSID 0,
 * as a link callsign is written everywhere else. Port 0 = any port.
 *
 * @return 0 parsed, -1 nothing given, -2 malformed */
static int flex_parse_reset_args(const char * tail, char * call,
                                 size_t call_len, int * ssid, int * port)
{
    if (!call || call_len < 7 || !ssid || !port) return -2;
    call[0] = '\0';
    *ssid = 0;
    *port = 0;
    if (!tail) return -1;

    while (*tail == ' ') tail++;
    if (*tail == '\0' || *tail == '\r' || *tail == '\n') return -1;

    size_t n = 0;
    while (isalnum((unsigned char)*tail))
    {
        if (n == 6) return -2;
        call[n++] = (char)toupper((unsigned char)*tail++);
    }
    call[n] = '\0';
    if (n == 0) return -2;

    if (*tail == '-')
    {
        tail++;
        int v = 0, digits = 0;
        while (isdigit((unsigned char)*tail))
        {
            if (++digits > 2) return -2;
            v = v * 10 + (*tail++ - '0');
        }
        if (digits == 0 || v > 15) return -2;
        *ssid = v;
    }
    if (*tail != '\0' && *tail != ' ' && *tail != '\r' && *tail != '\n')
        return -2;

    while (*tail == ' ') tail++;
    if (isdigit((unsigned char)*tail))
    {
        int v = 0, digits = 0;
        while (isdigit((unsigned char)*tail))
        {
            if (++digits > 2) return -2;
            v = v * 10 + (*tail++ - '0');
        }
        if (v < 1) return -2;
        *port = v;
        while (*tail == ' ') tail++;
    }
    if (*tail != '\0' && *tail != '\r' && *tail != '\n') return -2;
    return 0;
}

/* Does a link callsign as ConvFromAX25 prints it (`CALL` or `CALL-N`)
 * name `call` with `ssid`? */
static BOOL flex_reset_call_match(const char * peer, const char * call,
                                  int ssid)
{
    if (!peer || !call) return FALSE;
    size_t n = strlen(call);
    if (n == 0 || strncmp(peer, call, n) != 0) return FALSE;
    if (peer[n] == '\0') return ssid == 0;
    if (peer[n] != '-') return FALSE;
    return atoi(peer + n + 1) == ssid;
}

/* B-5 — session lifecycle, shown by FL on every build including the
   silent one: on 2026-10-11 IW2OHX-13's session to IW2OHX-14 was 49 min
   old on a 2d10h L2 link, and nothing on the node could say why. */
#define FLEX_SESS_EVENTS 4
static struct { time_t t; char peer[12]; char what[28]; }
    g_sess_events[FLEX_SESS_EVENTS];
static int g_sess_event_next = 0;
static unsigned long g_sess_started  = 0;
static unsigned long g_sess_closed   = 0;
static unsigned long g_sess_reaped   = 0;
static unsigned long g_sess_migrated = 0;

static void flex_sess_event(const char * peer, const char * what)
{
    int k = g_sess_event_next;
    g_sess_events[k].t = time(NULL);
    snprintf(g_sess_events[k].peer, sizeof(g_sess_events[k].peer), "%s",
             peer ? peer : "?");
    snprintf(g_sess_events[k].what, sizeof(g_sess_events[k].what), "%s",
             what ? what : "");
    g_sess_event_next = (k + 1) % FLEX_SESS_EVENTS;
}

/* ── FLSTAT — statistics since start (v2.11) ──────────────────────────
 * A gauge's minimum is only meaningful once the node has converged: at
 * start every count is 0, so min counts from the first non-zero sample
 * (seen) — otherwise it would read 0 forever. */
struct FLEX_STAT_GAUGE
{
    int    now, min, max;
    time_t max_at;
    BOOL   seen;
};

static void flex_stat_gauge(struct FLEX_STAT_GAUGE * g, int v, time_t now)
{
    g->now = v;
    if (!g->seen)
    {
        if (v <= 0) return;
        g->seen = TRUE;
        g->min = g->max = v;
        g->max_at = now;
        return;
    }
    if (v < g->min) g->min = v;
    if (v > g->max) { g->max = v; g->max_at = now; }
}

/* Per neighbour, by callsign: session slots are reused, a callsign is
   what the sysop asks about. A session that starts while the previous
   one was never seen to end counts the missed end too, so ups - downs
   stays 0 or 1. */
#define FLEX_STAT_NBRS 16
struct FLEX_STAT_NBR
{
    char          call[12];
    unsigned long ups, downs;
    time_t        last_up, last_down;
    BOOL          up;
};
static struct FLEX_STAT_NBR g_stat_nbrs[FLEX_STAT_NBRS];

/* Find the row for `call`; with `create`, take a free row. NULL when the
   table is full (the 17th neighbour is not counted, never overwrites). */
static struct FLEX_STAT_NBR * flex_stat_nbr(struct FLEX_STAT_NBR * tab,
                                            int n, const char * call,
                                            BOOL create)
{
    if (!call || !call[0]) return NULL;
    for (int i = 0; i < n; i++)
        if (tab[i].call[0] && strcasecmp(tab[i].call, call) == 0)
            return &tab[i];
    if (!create) return NULL;
    for (int i = 0; i < n; i++)
        if (!tab[i].call[0])
        {
            snprintf(tab[i].call, sizeof(tab[i].call), "%s", call);
            return &tab[i];
        }
    return NULL;
}

/* TRUE when this is a real transition (every start; an end only of a
   session that was up), so FLOG logs a double-reported end once. A
   neighbour the full table cannot hold still counts as a transition. */
static BOOL flex_stat_link_event(struct FLEX_STAT_NBR * tab, int n,
                                 const char * call, BOOL up, time_t now)
{
    struct FLEX_STAT_NBR * r = flex_stat_nbr(tab, n, call, up);
    if (!r) return up && call && call[0];
    if (up)
    {
        if (r->up) { r->downs++; r->last_down = now; }
        r->ups++;
        r->last_up = now;
        r->up = TRUE;
        return TRUE;
    }
    if (!r->up) return FALSE;
    r->downs++;
    r->last_down = now;
    r->up = FALSE;
    return TRUE;
}

#define FLEX_STAT_SAMPLE_SECS 10
static struct FLEX_STAT_GAUGE g_stat_dests, g_stat_links, g_stat_circuits;
static time_t g_stat_since = 0, g_stat_last = 0;

static void flex_stat_sample(time_t now)
{
    if (g_stat_since == 0) g_stat_since = now;
    if (now - g_stat_last < FLEX_STAT_SAMPLE_SECS && now >= g_stat_last)
        return;
    g_stat_last = now;

    int dests = 0, links = 0;
    for (int i = 0; i < FlexNetDestCount; i++)
        if (FlexNetDests[i].rtt < FLEXNET_RTT_INFINITY) dests++;
    for (int i = 0; i < g_flex_max_sessions; i++)
        if (FlexNetSessions[i].active && FlexNetSessions[i].LINK &&
            flex_l2_connected(FlexNetSessions[i].LINK))
            links++;
    flex_stat_gauge(&g_stat_dests, dests, now);
    flex_stat_gauge(&g_stat_links, links, now);
    flex_stat_gauge(&g_stat_circuits, flex_l2_active_circuits(), now);
}

/* ── FLOG — route-event log (v2.11) ───────────────────────────────────
 * Release builds keep no trace file, so a routing question ("when did
 * DEST go away, and through whom?") had no answer on the node. An
 * in-memory ring keeps the last FLEX_RLOG_SIZE events; a cost change on
 * an unchanged next hop is not an event (it is the bulk of the traffic). */
#define FLEX_RLOG_SIZE 512

#define FLEV_LINK_UP     1
#define FLEV_LINK_DOWN   2
#define FLEV_REACHABLE   3   /* unreachable/new -> reachable via `to`   */
#define FLEV_UNREACHABLE 4   /* reachable via `from` -> unreachable     */
#define FLEV_NEXTHOP     5   /* reachable, next hop `from` -> `to`      */
#define FLEV_TABLE_REQ   6   /* full-table request (3+) from `from`     */
#define FLEV_RESET       7   /* sysop routing reset sent to `from`      */

struct FLEX_ROUTE_EVENT
{
    time_t t;
    int    type;
    char   dest[10];
    int    lo, hi;
    char   from[12];
    char   to[12];
    int    cost;
};

struct FLEX_RLOG
{
    struct FLEX_ROUTE_EVENT ev[FLEX_RLOG_SIZE];
    int                     next;
    unsigned long           total;
};
static struct FLEX_RLOG g_rlog;

static void flex_rlog_put(struct FLEX_RLOG * log,
                          const struct FLEX_ROUTE_EVENT * e)
{
    log->ev[log->next] = *e;
    log->next = (log->next + 1) % FLEX_RLOG_SIZE;
    log->total++;
}

/* k-th newest event (0 = newest), NULL past the oldest one kept. */
static const struct FLEX_ROUTE_EVENT * flex_rlog_nth(const struct FLEX_RLOG * log,
                                                     unsigned long k)
{
    unsigned long kept = log->total < FLEX_RLOG_SIZE ? log->total
                                                     : FLEX_RLOG_SIZE;
    if (k >= kept) return NULL;
    int i = (int)((log->next + FLEX_RLOG_SIZE - 1 - (int)k) % FLEX_RLOG_SIZE);
    return &log->ev[i];
}

/* What a destination row's change amounts to, from its state before and
 * after: reachability and the next hop's callsign (not its session slot,
 * which can be re-resolved without the route changing). 0 = no event. */
static int flex_rlog_classify(BOOL was_up, const char * was_via,
                              BOOL is_up, const char * is_via)
{
    if (!was_up && is_up)  return FLEV_REACHABLE;
    if (was_up && !is_up)  return FLEV_UNREACHABLE;
    if (was_up && is_up && strcasecmp(was_via ? was_via : "",
                                      is_via ? is_via : "") != 0)
        return FLEV_NEXTHOP;
    return 0;
}

/* One FLOG line, without the timestamp. */
static void flex_rlog_line(const struct FLEX_ROUTE_EVENT * e,
                           char * buf, size_t buflen)
{
    char d[24];
    snprintf(d, sizeof(d), "%s %d-%d", e->dest, e->lo, e->hi);
    switch (e->type)
    {
    case FLEV_LINK_UP:
        snprintf(buf, buflen, "%-14s link up", e->from);             break;
    case FLEV_LINK_DOWN:
        snprintf(buf, buflen, "%-14s link down", e->from);           break;
    case FLEV_TABLE_REQ:
        snprintf(buf, buflen, "%-14s full-table request (3+)", e->from);
        break;
    case FLEV_RESET:
        snprintf(buf, buflen, "%-14s routing reset sent", e->from);  break;
    case FLEV_REACHABLE:
        snprintf(buf, buflen, "%-14s reachable via %s, cost %d",
                 d, e->to, e->cost);                                   break;
    case FLEV_UNREACHABLE:
        snprintf(buf, buflen, "%-14s unreachable (was via %s)",
                 d, e->from[0] ? e->from : "?");                       break;
    case FLEV_NEXTHOP:
        snprintf(buf, buflen, "%-14s next hop %s -> %s, cost %d",
                 d, e->from[0] ? e->from : "?", e->to, e->cost);       break;
    default:
        snprintf(buf, buflen, "?");                                    break;
    }
}

/* FLOG <call> filter: a destination or neighbour whose callsign starts
   with `f` (so `DB0` or `IW2OHX-14`); a base call matches every SSID. */
static BOOL flex_rlog_match(const struct FLEX_ROUTE_EVENT * e, const char * f)
{
    if (!f || !f[0]) return TRUE;
    size_t n = strlen(f);
    return strncasecmp(e->dest, f, n) == 0 ||
           strncasecmp(e->from, f, n) == 0 ||
           strncasecmp(e->to,   f, n) == 0;
}

static void flex_rlog_link(const char * peer, int type)
{
    struct FLEX_ROUTE_EVENT e;
    memset(&e, 0, sizeof(e));
    e.t = time(NULL);
    e.type = type;
    snprintf(e.from, sizeof(e.from), "%s", peer ? peer : "?");
    flex_rlog_put(&g_rlog, &e);
}

static void flex_rlog_dest(const struct FLEXNET_DEST_ENTRY * d,
                           BOOL was_up, const char * was_via)
{
    BOOL is_up = d->rtt < FLEXNET_RTT_INFINITY;
    int type = flex_rlog_classify(was_up, was_via, is_up, d->via_callsign);
    if (!type) return;
    struct FLEX_ROUTE_EVENT e;
    memset(&e, 0, sizeof(e));
    e.t = time(NULL);
    e.type = type;
    snprintf(e.dest, sizeof(e.dest), "%s", d->callsign);
    e.lo = d->ssid_lo;
    e.hi = d->ssid_hi;
    snprintf(e.from, sizeof(e.from), "%s", was_via ? was_via : "");
    snprintf(e.to, sizeof(e.to), "%s", is_up ? d->via_callsign : "");
    e.cost = is_up ? d->rtt : 0;
    flex_rlog_put(&g_rlog, &e);
}

/* Parser health, shown by FL on every build: frames a peer sent that the
   CE dispatcher could not classify (unknown) or that had a known type
   and failed to parse (malformed). Either one means a peer speaks
   something this node does not understand yet; the debug log's
   CE-UNKNOWN / *-DROP lines hold the bytes, the FL line says to look. */
#define FLEX_PARSE_UNKNOWN   0
#define FLEX_PARSE_MALFORMED 1

struct FLEX_PARSE_STATS
{
    unsigned long unknown;
    unsigned long malformed;
    time_t        last_t;                 /* 0 = nothing seen */
    int           last_kind;              /* FLEX_PARSE_* */
    char          last_peer[12];
    char          last_what[12];          /* frame family, e.g. "CE", "PATH-REP" */
    int           last_byte0;             /* -1 = empty frame */
    int           last_len;
};
static struct FLEX_PARSE_STATS g_parse_stats;

/*
 * Count one frame the parser could not use.
 * @param kind  FLEX_PARSE_UNKNOWN or FLEX_PARSE_MALFORMED
 * @param what  frame family for the FL line ("CE", "PATH-REQ", ...)
 * @param data  payload after the PID byte; may be NULL when len <= 0
 */
static void flex_parse_note(struct FLEX_PARSE_STATS * st, int kind,
                            const char * peer, const char * what,
                            const unsigned char * data, int len, time_t now)
{
    if (!st) return;
    if (kind == FLEX_PARSE_UNKNOWN) st->unknown++;
    else                            st->malformed++;
    st->last_t     = now;
    st->last_kind  = kind;
    st->last_byte0 = (data && len > 0) ? data[0] : -1;
    st->last_len   = len;
    snprintf(st->last_peer, sizeof(st->last_peer), "%s", peer ? peer : "?");
    snprintf(st->last_what, sizeof(st->last_what), "%s", what ? what : "?");
}

/*
 * The FL footer line, CR-terminated, e.g.
 *   "Parser: unknown=1 malformed=0  last: 16 08:13:28 NODEB-2 CE unknown byte0=0x38 len=12\r"
 * @param tm_last  local time of st->last_t (NULL when nothing was seen)
 * @return what snprintf returns: the length it wanted
 */
static int flex_parse_footer(char * buf, size_t buflen,
                             const struct FLEX_PARSE_STATS * st,
                             const struct tm * tm_last)
{
    if (!buf || buflen == 0 || !st) return -1;

    char last[128] = "";
    if (st->last_t && tm_last)
    {
        char when[16] = "?";
        strftime(when, sizeof(when), "%d %H:%M:%S", tm_last);
        char b0[8] = "-";
        if (st->last_byte0 >= 0)
            snprintf(b0, sizeof(b0), "0x%02X", (unsigned)st->last_byte0);
        snprintf(last, sizeof(last), "  last: %s %s %s %s byte0=%s len=%d",
                 when, st->last_peer, st->last_what,
                 st->last_kind == FLEX_PARSE_UNKNOWN ? "unknown" : "malformed",
                 b0, st->last_len);
    }
    return snprintf(buf, buflen, "Parser: unknown=%lu malformed=%lu%s\r",
                    st->unknown, st->malformed, last);
}

static void flex_parse_note_link(int kind, LINKTABLE * LINK, const char * what,
                                 const unsigned char * data, int len)
{
    char peer[20] = {0};
    if (LINK)
    {
        ConvFromAX25(LINK->LINKCALL, (unsigned char *)peer);
        int sl = (int)strlen(peer);
        while (sl > 0 && peer[sl - 1] == ' ') peer[--sl] = '\0';
    }
    flex_parse_note(&g_parse_stats, kind, peer[0] ? peer : "?", what,
                    data, len, time(NULL));
}

/* Cost-0 records (flex_rtt0_rewrite): withdrawn = taken as the sender
   withdrawing a destination we hold; skips = cost 0 for a destination we
   never held, dropped before learned[]. */
static unsigned long g_flexnet_rtt0_skips = 0;
static unsigned long g_flexnet_rtt0_withdrawn = 0;

/* SSID range advertised to FlexNet peers (v1.10.0).
   Configured via the `FLEXNETSSIDRANGE N-M` directive in bpq32.cfg.
   When unset, defaults to (MYCALL_SSID, MYCALL_SSID) — preserving
   pre-v1.10.0 behaviour where only the node SSID is announced.
   The range is purely a FlexNet-layer advertisement: incoming
   connects to MYCALL-N (N in [lo, hi]) are still routed by BPQ's
   existing APPLICATION-call matching — so a SSID in the advertised
   range only accepts connects if there is an APPLICATION line
   binding it. */
static int g_flexnet_ssid_lo = -1;   /* -1 sentinel = not configured */
static int g_flexnet_ssid_hi = -1;

/* v2.3 — local callsigns advertised as FlexNet destinations of their own
   (GitHub issue #1): APPLICATION calls that do NOT share NODECALL's base
   call, which FLEXNETSSIDRANGE cannot express. Sources: explicit
   `FLEXNETLOCAL <CALL>[-SSID]` lines, and `FLEXNETLOCALAPPS YES`, which
   walks APPLCALLTABLE[]. Both are checked against APPLCALLTABLE[] at init
   — an entry nothing answers is kept for FL to show but never advertised,
   because a route to an unbound call is a black hole.

   The receive side needs no FlexNet code for a direct SABM: L2Code.c
   matches every APPLCALLTABLE[] call, gated on PERMITTEDAPPLS. What it
   does need is FlexNet_IsLocalCall() for the one-hop-beyond shape our
   type-7 answer creates; see FlexNet_MarkLocalDigi(). */
#define FLEXNET_MAX_LOCAL_CALLS   16
#define FLEXNET_LOCAL_BASE_MAX     6   /* the record's `%-6.6s` field */
/* One record at rtt=1: 6 call bytes + 2 SSID bytes + "1" + ' '. */
#define FLEXNET_LOCAL_REC_BYTES   10
/* Our own records go out as ONE frame whatever the local set is: PC/Flexnet
   accepts at most two record frames after closing a `3+` (v2.2.2), so the
   number of local calls must not change the number of frames. */
_Static_assert(2 + (FLEXNET_MAX_LOCAL_CALLS + 1) * FLEXNET_LOCAL_REC_BYTES
                   <= FLEXNET_ADVERT_FRAME_BYTES,
               "node record + every local call must fit one compact frame");

#define FLEX_LOCAL_UNCHECKED  0
#define FLEX_LOCAL_BOUND      1   /* an APPLICATION answers it: advertised */
#define FLEX_LOCAL_UNBOUND    2   /* nothing answers it: NOT advertised */
#define FLEX_LOCAL_NODECALL   3   /* NODECALL's base — FLEXNETSSIDRANGE's job */
#define FLEX_LOCAL_NOPORT     4   /* FLEXNETEXTERNAL names no such port */
#define FLEX_LOCAL_NOFWD      5   /* external, but L2 forwarding is off */
#define FLEX_LOCAL_OWNRANGE   6   /* external = the node call itself */
#define FLEX_LOCAL_COVERED    7   /* external in own range: forwarded, no record */

/* v2.6 — FLEXNETEXTERNAL <CALL>[-SSID] <port>: a plain AX.25 station
   (a DX cluster, a BBS) reached directly on `port`, advertised as ours
   like a local call and delivered by L2 forwarding instead of to an
   APPLICATION. The equivalent of a PC/Flexnet static link: the station
   keeps its own callsign and needs no FlexNet. ext_port 0 = local. */
struct FLEXNET_LOCAL_CALL
{
    char base[FLEXNET_LOCAL_BASE_MAX + 1];
    int  ssid;
    BOOL from_apps;                   /* found by FLEXNETLOCALAPPS */
    int  state;                       /* FLEX_LOCAL_* */
    int  ext_port;                    /* FLEXNETEXTERNAL port, 0 = local */
};

static struct FLEXNET_LOCAL_CALL FlexNetLocalCalls[FLEXNET_MAX_LOCAL_CALLS];
static int  FlexNetLocalCount = 0;
static BOOL g_flexnet_local_apps = FALSE;
/* Peer records naming one of our local calls, dropped before learned[] —
   an echo of our own advertisement is never a route to learn. */
static unsigned long g_flexnet_local_echo_skips = 0;

/* CE type-6/7 outstanding-probe table (item #7+#8, v1.4.0). */
struct FLEXNET_PATH_PROBE
{
    BOOL    active;
    int     qso;                                  /* 1..65535, 0 = free */
    int     trace;                                /* 1 if TRACE-kind */
    char    target_call[FLEXNET_MAX_CALLSIGN];
    int     target_ssid;
    int     dest_index;                           /* into FlexNetDests[] */
    time_t  sent_time;
    char    reply_hops[FLEXNET_MAX_PATH_HOPS][FLEXNET_MAX_CALLSIGN];
    int     reply_hop_count;
    BOOL    got_reply;
    int     sysop_ring;   /* FLEXPROBE: 1-based FlexNetSysopProbes[] index;
                             0 = not a sysop probe, so memset clears it */
};

struct FLEXNET_PATH_PROBE FlexNetPathProbes[FLEXNET_MAX_PATH_PROBES];
static uint16_t g_path_qso_counter = 0;

/* Item #10 — background path probing state.
   Round-robin index into FlexNetDests[] + last-probe timestamp. */
static int    g_path_probe_idx  = 0;
static time_t g_last_path_probe = 0;

/* v2.x #1 — on-disk path cache state.
   See flex_path_cache_save / flex_path_cache_load near
   flex_show_dest_detail for implementation. */
static int     g_path_cache_dirty     = 0;
static time_t  g_path_cache_last_save = 0;
static int     g_path_cache_loaded    = 0;
static int     flex_path_cache_load(void);
static int     flex_path_cache_save(void);

/* v2.x #3 — multi-neighbour routing. Single-shot cache populated by
   FlexNet_FindRoute and consumed by the next FlexNet_GetNeighborCall
   so that connect-path routing picks the cost-selected session even
   when multiple FlexNet neighbours share a BPQ port. -1 = no recent
   FindRoute on record. */
static int     g_findroute_last_dest  = -1;
/* FlexNetLocalCalls[] index of an external the last FindRoute chose. */
static int     g_findroute_last_ext   = -1;
static time_t  g_last_proactive_init_scan = 0;

/* v2.1.23 — REVERTED: the v2.1.17→v2.1.22 INIT cooldown machinery
   has been removed. Wire-trace evidence (IR2UFV ↔ IW2OHX-12,
   2026-05-28) showed PC/Flexnet intentionally cycles the L2 link
   itself with `DISC+` / new-`SABM+` after each token-handover round.
   On every fresh L2 session PCF expects a full CE handshake
   (our INIT, then PCF's INIT, then RTT-ping/pong and route
   exchange). Suppressing our INIT made PCF rebuild the peer entry
   with default `max_ssid=15` instead of our configured `0-8`. The
   periodic `600 4095` cost-ring reseed is now accepted as the
   normal side-effect of PCF's protocol — v2.1.13's LT rate-limit
   re-converges the ring to `2/2` within minutes after each
   reseed, so the cost remains correct in steady state. */

/* Helper kept from v2.1.19 — converts an AX.25 LINKCALL to its
   human-readable form (e.g. "IW2OHX-12") for byte-format-agnostic
   comparison. Still used by the v2.1.16 reaper-time LINK-migration
   scan. */
static void flex_normalize_callsign(const unsigned char * ax25_callsign,
                                    char * out, size_t outlen)
{
    char tmp[20] = {0};
    ConvFromAX25((unsigned char *)ax25_callsign, tmp);
    int sl = (int)strlen(tmp);
    while (sl > 0 && tmp[sl-1] == ' ') tmp[--sl] = '\0';
    if (outlen == 0) return;
    strncpy(out, tmp, outlen - 1);
    out[outlen - 1] = '\0';
}

/* ── AXUDP Traffic Logger ───────────────────────────────────────────── */
/*
 * Writes timestamped traffic log to FLEXNET_LOG_FILE (debug builds only).
 * Called from bpqaxip.c and L2Code.c at key decision points.
 *
 * Size-rotated by the node itself (FLEXNETLOGSIZE / FLEXNETLOGKEEP): the
 * Windows build has no logrotate, and a busy debug node grows the trace by
 * megabytes a day. Rotation closes the file before renaming it because
 * Windows refuses to rename an open file. An external copytruncate
 * (logrotate) still works: the stream is O_APPEND, and the byte count is
 * re-synced from ftell() before a rotation, so a truncated file is not
 * rotated early.
 */

#define FLEXNET_LOG_FILE            "/tmp/flexnet_axudp.log"
#define FLEXNET_LOG_SIZE_MB_DEFAULT 20
#define FLEXNET_LOG_SIZE_MB_MAX     1024  /* MB << 20 must fit a 32-bit long */
#define FLEXNET_LOG_KEEP_DEFAULT    2
#define FLEXNET_LOG_KEEP_MAX        9

struct FLEX_LOGFILE
{
    const char * path;
    FILE * fp;
    long written;   /* bytes in the file, as far as we know */
    long limit;     /* rotate at this size; <= 0 = never */
    int keep;       /* rotated generations kept: path.1 .. path.keep */
};

static int flex_replace_file(const char * from, const char * to);

static int g_flexlog_size_mb = FLEXNET_LOG_SIZE_MB_DEFAULT;
static int g_flexlog_keep = FLEXNET_LOG_KEEP_DEFAULT;
static struct FLEX_LOGFILE g_flexlog = { FLEXNET_LOG_FILE, NULL, 0, 0, 0 };

/* "HH:MM:SS " + message + newline; returns bytes written (0 on error). */
static long flex_logfile_vline(FILE * fp, const char * format, va_list args)
{
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    int a = fprintf(fp, "%02d:%02d:%02d ",
                    tm ? tm->tm_hour : 0, tm ? tm->tm_min : 0,
                    tm ? tm->tm_sec : 0);
    int b = vfprintf(fp, format, args);
    int c = fputc('\n', fp) == EOF ? -1 : 1;
    if (a < 0 || b < 0 || c < 0) return 0;
    return (long)a + b + c;
}

static long flex_logfile_line(FILE * fp, const char * format, ...)
{
    va_list args;
    va_start(args, format);
    long n = flex_logfile_vline(fp, format, args);
    va_end(args);
    return n;
}

/*
 * Shift path.(keep-1) -> path.keep, ..., path -> path.1. The oldest
 * generation is overwritten. Missing older generations are normal.
 * @return 0 when path became path.1, else the flex_replace_file() error.
 */
static int flex_logfile_shift(const char * path, int keep)
{
    char from[300], to[300];
    for (int k = keep; k >= 2; k--)
    {
        int nf = snprintf(from, sizeof(from), "%s.%d", path, k - 1);
        int nt = snprintf(to, sizeof(to), "%s.%d", path, k);
        if (nf < 0 || nt < 0 || (size_t)nf >= sizeof(from) ||
            (size_t)nt >= sizeof(to))
            return -ENAMETOOLONG;
        /* Ignored: a generation not yet created fails with ENOENT. */
        (void)flex_replace_file(from, to);
    }
    int n = snprintf(to, sizeof(to), "%s.1", path);
    if (n < 0 || (size_t)n >= sizeof(to)) return -ENAMETOOLONG;
    return flex_replace_file(path, to);
}

/* Open and stamp the first line with the date, which the
   per-line HH:MM:SS stamps lack. `why` says what opened it. Binary mode:
   Windows text mode writes LF as CRLF and the byte count would drift.
   @return 0 on success, -1 if the file cannot be opened. */
static int flex_logfile_open(struct FLEX_LOGFILE * lf, const char * mode,
                             const char * why)
{
    lf->fp = fopen(lf->path, mode);
    if (!lf->fp) return -1;
    setvbuf(lf->fp, NULL, _IOLBF, 0);
    lf->written = 0;
    if (fseek(lf->fp, 0, SEEK_END) == 0)
    {
        long pos = ftell(lf->fp);
        if (pos > 0) lf->written = pos;
    }
    time_t now = time(NULL);
    struct tm * tm = localtime(&now);
    char date[16] = "?";
    if (tm) strftime(date, sizeof(date), "%Y-%m-%d", tm);
    lf->written += flex_logfile_line(lf->fp,
        "LOG-OPEN %s %s rotate=%ldMB keep=%d (%s)", date,
        FLEXNET_VERSION_STR, lf->limit > 0 ? lf->limit >> 20 : 0L,
        lf->keep, why);
    return 0;
}

/* Close, shift the generations, reopen. If the shift fails (on Windows,
   another process holding the file without share-delete) the file is
   truncated instead: a bounded trace is the promise, not its history. */
static void flex_logfile_rotate(struct FLEX_LOGFILE * lf)
{
    fclose(lf->fp);
    lf->fp = NULL;
    int rc = flex_logfile_shift(lf->path, lf->keep);
    if (flex_logfile_open(lf, rc == 0 ? "ab" : "wb",
                          rc == 0 ? "rotated" : "rotate failed, truncated") != 0)
        return;
    if (rc != 0)
        lf->written += flex_logfile_line(lf->fp, "LOG-ROTATE-FAILED error=%d",
                                         -rc);
}

/* After a line of n bytes: rotate when the file reached its limit. */
static void flex_logfile_account(struct FLEX_LOGFILE * lf, long n)
{
    if (n > 0) lf->written += n;
    if (lf->limit <= 0 || lf->written < lf->limit) return;
    long pos = ftell(lf->fp);
    if (pos >= 0 && pos < lf->limit)
    {
        lf->written = pos;  /* truncated behind our back (copytruncate) */
        return;
    }
    flex_logfile_rotate(lf);
}

void FlexNet_Log(const char * format, ...)
{
    if (!FLEXNET_DEBUG) return;
    /* Re-read every line: bpq32.cfg is parsed after the first lines. */
    g_flexlog.limit = (long)g_flexlog_size_mb << 20;
    g_flexlog.keep = g_flexlog_keep;
    if (!g_flexlog.fp && flex_logfile_open(&g_flexlog, "ab", "start") != 0)
        return;

    va_list args;
    va_start(args, format);
    long n = flex_logfile_vline(g_flexlog.fp, format, args);
    va_end(args);
    flex_logfile_account(&g_flexlog, n);
}

/* Decode an AX.25 frame header for logging: from, to, digis, ctl, pid */
void FlexNet_LogFrame(const char * tag, unsigned char * frame, int len)
{
    if (!FLEXNET_DEBUG) return;
    if (len < 15) return;  /* need at least dest(7) + src(7) + ctl(1) */

    char dest[20] = {0}, src[20] = {0};
    ConvFromAX25((char *)&frame[0], dest);
    ConvFromAX25((char *)&frame[7], src);
    { int sl = strlen(dest); while (sl > 0 && dest[sl-1] == ' ') dest[--sl] = '\0'; }
    { int sl = strlen(src);  while (sl > 0 && src[sl-1] == ' ')  src[--sl] = '\0'; }

    /* Count digipeaters */
    int ndigi = 0;
    char digis[128] = {0};
    int pos = 14;
    /* Check if address field extends (bit 0 of byte 6 and 13) */
    if (!(frame[13] & 0x01))
    {
        /* More address bytes — digipeaters */
        while (pos + 7 <= len && ndigi < 8)
        {
            char digi[20] = {0};
            ConvFromAX25((char *)&frame[pos], digi);
            { int sl = strlen(digi); while (sl > 0 && digi[sl-1] == ' ') digi[--sl] = '\0'; }
            int repeated = (frame[pos + 6] & 0x80) ? 1 : 0;
            char tmp[32];
            snprintf(tmp, sizeof(tmp), " %s%s", digi, repeated ? "*" : "");
            strncat(digis, tmp, sizeof(digis) - strlen(digis) - 1);
            ndigi++;
            if (frame[pos + 6] & 0x01) break;  /* last address */
            pos += 7;
        }
        pos += 7;  /* skip last digi */
    }

    /* Control byte */
    int ctl_offset = 14 + ndigi * 7;
    unsigned char ctl = (ctl_offset < len) ? frame[ctl_offset] : 0;

    /* Decode control */
    const char * ctl_name = "???";
    if ((ctl & 0xEF) == 0x2F) ctl_name = "SABM";
    else if ((ctl & 0xEF) == 0x63) ctl_name = "UA";
    else if ((ctl & 0xEF) == 0x0F) ctl_name = "DM";
    else if ((ctl & 0xEF) == 0x43) ctl_name = "DISC";
    else if ((ctl & 0x01) == 0)    ctl_name = "I";
    else if ((ctl & 0x0F) == 0x01) ctl_name = "RR";
    else if ((ctl & 0x0F) == 0x05) ctl_name = "RNR";
    else if ((ctl & 0x0F) == 0x09) ctl_name = "REJ";
    else if ((ctl & 0xEF) == 0x03) ctl_name = "UI";

    /* PID (only for I and UI frames) */
    int pid_offset = ctl_offset + 1;
    char pid_str[8] = "";
    if (pid_offset < len && ((ctl & 0x01) == 0 || (ctl & 0xEF) == 0x03))
        snprintf(pid_str, sizeof(pid_str), " pid=%02X", frame[pid_offset]);

    FlexNet_Log("%s: %s -> %s%s ctl=%s(0x%02X)%s len=%d",
                tag, src, dest,
                digis[0] ? digis : "",
                ctl_name, ctl, pid_str, len);
}

/* ── Tick source — 10 ms-resolution monotonic counter ────────────────── */
/*
 * flex_get_ticks_10ms — returns 10ms ticks of CLOCK_MONOTONIC, modulo 2^32.
 *
 * Used for FlexNet L3RTT counters c1..c4 (protocol uses 10ms granularity).
 * The reference frame is "monotonic time since some unspecified point"
 * (typically boot on Linux). Each peer uses its own reference; the
 * protocol only cares about differences, computed with unsigned 32-bit
 * arithmetic that wraps cleanly every ≈497 days.
 *
 * Earlier versions of this helper used a "first call sets base, return
 * delta-from-base" pattern. That had a cold-start bug: the very first
 * reply emitted c3=0/c4=0, which xnet interprets as link-down per the
 * protocol — wrong signal even though our routes were healthy. Using
 * the raw monotonic value avoids that entirely (boot uptime is well
 * over 0 in any realistic deployment).
 *
 * Returns 0 only if clock_gettime fails (extremely unlikely on Linux).
 */
static uint32_t flex_get_ticks_10ms(void)
{
    struct timespec now;

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return 0;

    /* tv_sec * 100 + tv_nsec / 10_000_000 = total 10ms ticks. */
    uint64_t total_10ms = (uint64_t)now.tv_sec * 100ull
                        + (uint64_t)now.tv_nsec / 10000000ull;
    return (uint32_t)total_10ms;
}

/* ── Binary buffer search for the "L3RTT:" tag ───────────────────────── */
/*
 * flex_find_l3rtt_tag — locate "L3RTT:" anywhere in a binary buffer.
 *
 * xnet wraps L3RTT probes in a NetRom L3 packet. The wire layout is:
 *   [PID=0xCF] [NetRom L3 header: src(7) dst(7) ttl(1) ...] [L3RTT: ASCII]
 * so the "L3RTT:" text is at offset ~15, not at the start of the payload.
 * The CE/CF processor strips the PID before calling us, but the L3 header
 * remains. This helper scans the binary buffer (no NUL-termination assumed)
 * for the "L3RTT:" tag so the gate can match wrapped frames as well as
 * any raw-format frames a future peer might send.
 *
 * Returns a pointer to the first occurrence, or NULL if not found.
 */
static const unsigned char * flex_find_l3rtt_tag(const unsigned char * data, int len)
{
    static const char tag[] = "L3RTT:";
    const int tag_len = (int)(sizeof(tag) - 1);

    if (!data || len < tag_len)
        return NULL;

    for (int i = 0; i <= len - tag_len; i++)
        if (data[i] == (unsigned char)tag[0] &&
            memcmp(data + i, tag, (size_t)tag_len) == 0)
            return data + i;

    return NULL;
}

/* ── L3RTT counter parser ────────────────────────────────────────────── */
/*
 * flex_parse_l3rtt_counters — extract c1..c4 from a received L3RTT frame.
 *
 * Wire format: "L3RTT:%11lu%11lu%11lu%11lu %-6.6s LEVEL3_V2.1 ..." \r
 *
 * Lenient on whitespace between counter fields: real captures show the
 * L3 monitor's 80-char line wrap can split fields across lines. This
 * matches flexnetd's cf_parse_l3rtt() behaviour and the protocol's
 * "be liberal in what you accept" tradition.
 *
 * Counter values >2^32-1 are truncated to uint32_t — the protocol uses
 * 32-bit ticks; any peer emitting larger values is buggy.
 *
 * Returns 0 on success (all four counters written), -1 on any parse
 * failure (missing prefix, non-numeric field, fewer than four fields,
 * null pointers, or truncated input).
 */
static int flex_parse_l3rtt_counters(const unsigned char * data, int len,
                                     uint32_t * c1, uint32_t * c2,
                                     uint32_t * c3, uint32_t * c4)
{
    if (!data || !c1 || !c2 || !c3 || !c4 || len < 7)
        return -1;

    /* Copy to a NUL-terminated buffer. We replace internal NUL/CR/LF bytes
     * with spaces so a single strstr scan finds "L3RTT:" even when the
     * frame is preceded by binary headers (NetRom L3+L4) that contain
     * 0x00 bytes — strstr would otherwise stop at the first inner NUL.
     * The terminator at text[copy_len] is left untouched. */
    char text[1024];
    int copy_len = (len < (int)sizeof(text) - 1) ? len : (int)sizeof(text) - 1;
    memcpy(text, data, (size_t)copy_len);
    text[copy_len] = '\0';
    for (int i = 0; i < copy_len; i++)
        if (text[i] == '\n' || text[i] == '\r' || text[i] == '\0')
            text[i] = ' ';

    const char * p = strstr(text, "L3RTT:");
    if (!p) return -1;
    p += 6;

    /* Four whitespace-separated decimal counters. */
    uint32_t out[4];
    for (int i = 0; i < 4; i++)
    {
        while (*p == ' ') p++;
        if (!isdigit((unsigned char)*p)) return -1;
        char * end = NULL;
        unsigned long v = strtoul(p, &end, 10);
        if (end == p) return -1;
        out[i] = (uint32_t)v;
        p = end;
    }

    *c1 = out[0]; *c2 = out[1]; *c3 = out[2]; *c4 = out[3];
    return 0;
}

/* ── L3RTT counter builder ───────────────────────────────────────────── */
/*
 * flex_build_l3rtt — build a fresh L3RTT frame payload.
 *
 * Wire format (mirrors flexnetd's cf_build_l3rtt):
 *   "L3RTT:%11lu%11lu%11lu%11lu %-6.6s LEVEL3_V2.1 linbpq-1.3 $M%u $N\r"
 *
 * "LEVEL3_V2.1" is the FlexNet L3RTT protocol marker (matches flexnetd
 * and xnet). The version slot is "linbpq-1.3" — our distinct identity,
 * so peers that log L3RTT replies can tell us apart from flexnetd / xnet.
 *
 * The alias parameter may be exactly 6 chars without NUL termination
 * (e.g. BPQ's MYALIASTEXT[6]); the "%-6.6s" precision caps the read at
 * 6 bytes, so this is safe.
 *
 * Returns the byte count written on success, or -1 if buf is too small.
 */
static int flex_build_l3rtt(unsigned char * buf, int buflen,
                            uint32_t c1, uint32_t c2,
                            uint32_t c3, uint32_t c4,
                            const char * alias, uint32_t max_dest)
{
    if (!buf || buflen <= 0)
        return -1;

    char payload[256];
    int len = snprintf(payload, sizeof(payload),
        "L3RTT:%11lu%11lu%11lu%11lu %-6.6s LEVEL3_V2.1 " FLEXNET_VERSION_PROTO " $M%u $N\r",
        (unsigned long)c1, (unsigned long)c2,
        (unsigned long)c3, (unsigned long)c4,
        alias ? alias : "NONE  ",
        (unsigned int)max_dest);

    if (len < 0 || len >= (int)sizeof(payload))
        return -1;
    if (len >= buflen)
        return -1;

    memcpy(buf, payload, (size_t)len);
    return len;
}

/* ── Reachable-route counter ─────────────────────────────────────────── */
/*
 * flex_count_reachable — return the number of dest entries currently
 * considered reachable.
 *
 * Mirrors flexnetd's dtable_count_reachable(): an entry counts if its
 * RTT is strictly less than FLEXNET_RTT_INFINITY (the "withdrawn route"
 * sentinel, 60000). The is_infinity flag is derived from the same check
 * (set at line 1492), so rtt < INFINITY is the canonical predicate.
 *
 * Used by step 5 to set the L3RTT link-down guard: when we have zero
 * reachable routes, our reply carries c3=0/c4=0 and peers know to remove
 * routes that go through us.
 */
static int flex_count_reachable(void)
{
    int n = 0;
    for (int i = 0; i < FlexNetDestCount; i++)
        if (FlexNetDests[i].rtt < FLEXNET_RTT_INFINITY)
            n++;
    return n;
}

/* ── Forward declarations ────────────────────────────────────────────── */

static int  flex_parse_ce_frame(unsigned char * data, int len);
static int  flex_parse_compact_records(unsigned char * data, int len,
                struct FLEXNET_DEST_ENTRY * out, int max_entries);
static int  flex_build_keepalive(unsigned char * buf, int buflen,
                                 const struct FLEXNET_SESSION * sess);
static int  flex_build_link_time(unsigned char * buf, int buflen, int value);
static int  flex_send_link_time(LINKTABLE * LINK,
                struct FLEXNET_SESSION * sess);
static void flex_link_time_sample(struct FLEXNET_SESSION * sess);
static int  flex_build_init(unsigned char * buf, int buflen, int max_ssid);
static int  flex_dtable_merge(struct FLEXNET_DEST_ENTRY * incoming,
                              struct FLEXNET_SESSION * sess);
/* v2.2 — record a destination learned from this session in our
   per-session learned[] table. Idempotent: find-or-update by
   (callsign, ssid_lo, ssid_hi). Called from flex_dtable_merge for
   every record we accept. Sets the source session's dirty flag so
   the next periodic timer picks the change up for re-advertisement. */
/* Adopt a returning peer's learned routes into its new session slot.
 *
 * A peer that DISCs and comes back seconds later still knows everything
 * it knew before, and so do we — but the slot it lands in is whichever
 * one happened to be free, and we used to memset that slot's learned
 * table. The console showed the cost plainly: `total learned=141` …
 * `total learned=1`, followed by ~198 routes re-learned and
 * re-advertised to every other peer.
 *
 * Returns TRUE if a table was adopted. Matching is by callsign, bounded
 * by FLEXNET_LEARNED_ADOPT_MAX_AGE so a peer absent for a long time
 * starts clean rather than resurrecting a stale view.
 *
 * Deliberately does NOT adopt advertised[]: what a returning peer still
 * remembers of OUR routes is its business, not ours, and under-
 * advertising to a peer that dropped its table is the worse failure.
 */
static BOOL flex_learned_adopt(int fresh_idx, const char * peer_call)
{
    if (!peer_call || !peer_call[0]) return FALSE;

    time_t now = time(NULL);
    int    near_miss_age = -1;

    for (int si = 0; si < g_flex_max_sessions; si++)
    {
        /* fresh_idx is deliberately NOT skipped. A peer usually lands
           back in the slot it just vacated, because InitSession takes
           the first free slot and that is the one it freed. Skipping
           that case meant the common reconnect adopted nothing and the
           caller then memset the very table we could have kept —
           IW2OHX-12 reconnected at 08:19 on 2026-09-18 with
           LEARNED-ADOPT still at 0, which is what exposed it. */
        if (si != fresh_idx && FlexNetSessions[si].active)
            continue;                               /* still someone's */

        struct FLEXNET_LEARNED_STATE * old = &FlexNetLearned[si];
        if (old->count <= 0) continue;
        if (strcasecmp(old->peer_call, peer_call) != 0) continue;
        if (old->died_at &&
            (now - old->died_at) > FLEXNET_LEARNED_ADOPT_MAX_AGE)
        {
            /* Right peer, too long gone. Worth logging: silence here is
               indistinguishable from "no table found at all". */
            near_miss_age = (int)(now - old->died_at);
            continue;
        }

        if (si == fresh_idx)
        {
            /* Already in the right slot — keep it in place. The caller
               must not memset, which is what the TRUE return prevents. */
            long gone = old->died_at ? (long)(now - old->died_at) : 0L;
            FlexNet_Info("FlexNet: LEARNED-ADOPT %s slot %d in place, kept "
                         "%d routes (gone %lds) — no re-advertisement storm",
                         peer_call, si, old->count, gone);
            old->died_at = 0;
            return TRUE;
        }

        int  adopted = old->count;
        long gone    = old->died_at ? (long)(now - old->died_at) : 0L;

        /* Swap rather than copy: each slot owns its own route block. */
        struct FLEXNET_LEARNED_STATE tmp = FlexNetLearned[fresh_idx];
        FlexNetLearned[fresh_idx] = *old;
        *old = tmp;
        FlexNetLearned[fresh_idx].died_at = 0;
        /* The old slot must not keep a second copy: two slots claiming
           the same routes would double-count in flex_expected_rtt. */
        flex_learned_clear(si);

        FlexNet_Info("FlexNet: LEARNED-ADOPT %s slot %d -> %d, kept %d "
                     "routes (gone %lds) — no re-advertisement storm",
                     peer_call, si, fresh_idx, adopted, gone);
        return TRUE;
    }

    if (near_miss_age >= 0)
    {
        FlexNet_Info("FlexNet: LEARNED-ADOPT declined for %s — table was "
                     "%ds old, limit %ds; starting clean",
                     peer_call, near_miss_age, FLEXNET_LEARNED_ADOPT_MAX_AGE);
        return FALSE;
    }

    /* Nothing matched, and three rounds of inferring why from the
       outside got it wrong each time. Dump what the scan actually saw so
       the next reconnect answers the question instead of prompting
       another guess. */
    FlexNet_Info("FlexNet: LEARNED-ADOPT found nothing for %s (fresh slot "
                 "%d) — slot states follow", peer_call, fresh_idx);
    for (int si = 0; si < g_flex_max_sessions; si++)
    {
        struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[si];
        if (!st->count && !st->peer_call[0] && !FlexNetSessions[si].active)
            continue;                       /* never used — say nothing */
        FlexNet_Info("FlexNet:   slot %d active=%d count=%d peer_call='%s' "
                     "died_at=%s", si, FlexNetSessions[si].active ? 1 : 0,
                     st->count, st->peer_call,
                     st->died_at ? "set" : "0");
    }
    return FALSE;
}

static void flex_learned_add(int sess_idx,
                             const struct FLEXNET_DEST_ENTRY * route);
/* v2.2 rc4 event-driven re-advertisement (RFC §5). flex_advertise_check
   is the single decision point: it recomputes what we'd tell `peer_idx`
   about one destination and queues a record only when that differs from
   what we last told it. Everything else — inbound RTT change, link-RTT
   drift, session loss, the direct-neighbour timer, a `3+` request —
   funnels through it, so there is exactly one place where emission
   policy lives. `force` bypasses only the jitter floor (the §5.5
   keepalive path), never the split-horizon or poison guards. */
static int  flex_expected_rtt(int peer_idx, const char * dest_call,
                              int ssid_lo, int ssid_hi, int * src_idx_out,
                              BOOL * src_is_direct_out, int * src_penalty_out);
static void flex_dest_reelect(int idx);
static void flex_dest_reelect_via(int si);
static void flex_dest_reelect_all(void);
static BOOL flex_advertise_direct_only(void);
static int  flex_parse_l2transit_line(const char * line);
static int  flex_session_for_call(const char * call);
static int  flex_parse_bool_line(const char * line, const char * key,
                                 BOOL * out);
static int  flex_parse_lt3byte_line(const char * line);
static int  flex_find_dest_for_target(const char * target);
static int  flex_find_best_dest(const char * base, int ssid);
static int  flex_offer_cost(int rtt, int si, const char * call,
                            int ssid_lo, int ssid_hi);
static int  flex_sess_link_qt(int si);
static int  flex_fl_qt_avg(int own, int peer, int floor_one);
static BOOL flex_chain_has_call(const char chain[][FLEXNET_MAX_CALLSIGN],
                                int n, const char * call);
/* Callsign decoders. ConvFromAX25 writes more than 10 chars, so both
   buffers must be >= 20 — a FLEXNET_MAX_CALLSIGN-sized one overflows. */
static void flex_own_base_call(char * buf, int buflen, int * ssid_out);
static void flex_own_ssid_range(int my_ssid, int * lo, int * hi);
struct FLEX_LOCAL_APP;
static int  flex_local_apps(struct FLEX_LOCAL_APP * out, int max);
static void flex_local_own(char * mybase, int baselen, int * my_ssid,
                           int * lo, int * hi);
static const char * flex_local_reach(const char * call, int local_state,
                                     const char * mybase, int my_ssid,
                                     int own_lo, int own_hi);
static int  flex_local_range_apps(char out[][FLEXNET_MAX_CALLSIGN],
                                  char cmd[][14], int max);
static void flex_sess_peer_call(const struct FLEXNET_SESSION * sess,
                                char * buf, int buflen);
static BOOL flex_peer_is_pcf(const struct FLEXNET_SESSION * sess);
static const char * flex_peer_family(const struct FLEXNET_SESSION * sess);
static int  flex_records_allowed(int peer_idx);
static BOOL flex_l2_same_call(const UCHAR * a, const UCHAR * b);
static BOOL flex_dest_is_session_peer(int si, const char * dest_call,
                                      int ssid_lo, int ssid_hi);
static void flex_advertise_check(int peer_idx, const char * dest_call,
                                 int ssid_lo, int ssid_hi, BOOL force);
static void flex_advertise_drain(int peer_idx);
static void flex_advertise_walk_for_peer(int peer_idx, BOOL direct_only,
                                         BOOL force, int * walked,
                                         int * queued);
static int  flex_find_dest(const char * call, int ssid_lo, int ssid_hi);
static struct FLEXNET_ADVERTISED_ROUTE *
flex_adv_find(int peer_idx, const char * dest_call,
              int ssid_lo, int ssid_hi, BOOL create);
static struct FLEXNET_SESSION * flex_find_session(LINKTABLE * LINK);
static void flex_send_frame(LINKTABLE * LINK, unsigned char pid,
                unsigned char * data, int len);
static int  flex_send_init(LINKTABLE * LINK, struct FLEXNET_SESSION * sess);
/* Emit our OWN route record to one peer. `defer_eob` suppresses the
   trailing '3-' so a `3+` response can send exactly one end-of-batch
   token after the transit records it queued have drained. */
static void flex_send_own_routes(LINKTABLE * LINK, BOOL defer_eob);
static void flex_advertise_neighbours(int peer_idx);
static void flex_advertise_seed_peer(int peer_idx);
static void flex_advertise_poison_session(int dead_idx,
                                          const char * dead_call);
static void flex_get_neighbor_call(int port, char * buf, int buflen);
static int  flex_send_l3rtt_probe(int dest_idx,
                const char * target_call, int target_ssid);
static int  flex_check_probe_reply(unsigned char * data, int len,
                LINKTABLE * LINK);
/* CE type-6/7 (item #7+#8, v1.4.0) */
static int  flex_parse_path_frame(const unsigned char * data, int len,
                int * out_is_reply,
                int * out_qso, int * out_trace, int * out_hop_count,
                char * out_origin,
                char  out_hops[][FLEXNET_MAX_CALLSIGN],
                int * out_n_hops);
static int  flex_build_path_req(unsigned char * buf, int buflen,
                int qso, int trace,
                const char * origin, const char * next_hop,
                const char * target);
static int  flex_build_path_rep(unsigned char * buf, int buflen,
                int qso, int trace,
                const char * const * hops, int n_hops);
static void flex_handle_path_req(LINKTABLE * LINK,
                struct FLEXNET_SESSION * sess,
                unsigned char * data, int len);
static void flex_handle_path_rep(LINKTABLE * LINK,
                struct FLEXNET_SESSION * sess,
                unsigned char * data, int len);
static int  flex_send_path_req(int dest_idx,
                const char * target_call, int target_ssid);
static int  flex_send_path_req_ex(int dest_idx,
                const char * target_call, int target_ssid,
                int * slot_out, char * via_out, size_t via_len);
static void flex_sysop_probe_close(int ring, int qso, int state,
                const char (*hops)[FLEXNET_MAX_CALLSIGN], int n_hops,
                time_t now);
static void flex_show_dest_detail(TRANSPORTENTRY * Session,
                char ** Bufferptr_p, int dest_idx,
                const char * query_call, int query_ssid);
static void flex_format_uptime(time_t elapsed, char * buf, int buflen);
static uint32_t flex_get_ticks_10ms(void);
static const unsigned char * flex_find_l3rtt_tag(const unsigned char * data, int len);
static int flex_parse_l3rtt_counters(const unsigned char * data, int len,
                uint32_t * c1, uint32_t * c2,
                uint32_t * c3, uint32_t * c4);
static int flex_build_l3rtt(unsigned char * buf, int buflen,
                uint32_t c1, uint32_t c2, uint32_t c3, uint32_t c4,
                const char * alias, uint32_t max_dest);
static int flex_count_reachable(void);

/* ── CE frame type constants ─────────────────────────────────────────── */

#define CE_FRAME_KEEPALIVE    1
#define CE_FRAME_STATUS_POS   2
#define CE_FRAME_STATUS_NEG   3
#define CE_FRAME_STATUS_10    4
#define CE_FRAME_COMPACT      5
#define CE_FRAME_LINK_TIME    6
#define CE_FRAME_TOKEN        7
#define CE_FRAME_PATH_REQ     8   /* wire byte '6' (0x36) — was DEST_BCAST */
#define CE_FRAME_INIT         9
#define CE_FRAME_PATH_REP    10   /* wire byte '7' (0x37) — type-7 PATH_REPLY */
#define CE_FRAME_STATUS_1N   11   /* "1n\r" status family (n=1..9; n=0 is STATUS_10) */

/* ── Initialization ──────────────────────────────────────────────────── */

/* Parse one configuration line for a `FLEXNETSSIDRANGE N-M` directive.
   Case-insensitive on the keyword. Returns 1 if matched (whether or not
   the values were valid), 0 if the line is unrelated. */
static int flex_parse_ssidrange_line(const char * line)
{
    /* Skip leading whitespace */
    while (*line == ' ' || *line == '\t') line++;
    /* Ignore comments and blank lines */
    if (*line == '\0' || *line == ';' || *line == '#' || *line == '\r' ||
        *line == '\n')
        return 0;

    static const char key[] = "FLEXNETSSIDRANGE";
    int klen = (int)sizeof(key) - 1;
    for (int i = 0; i < klen; i++)
    {
        char a = line[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (a != key[i]) return 0;
    }
    /* After keyword, expect whitespace or '=' */
    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 1;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    int lo = -1, hi = -1;
    /* Accept "N-M" or "N M" or just "N" (single SSID) */
    if (*p < '0' || *p > '9') return 1;
    lo = 0;
    while (*p >= '0' && *p <= '9') { lo = lo * 10 + (*p - '0'); p++; }
    while (*p == ' ' || *p == '\t' || *p == '-') p++;
    if (*p >= '0' && *p <= '9')
    {
        hi = 0;
        while (*p >= '0' && *p <= '9') { hi = hi * 10 + (*p - '0'); p++; }
    }
    else
    {
        hi = lo;
    }

    if (lo < 0 || lo > 15 || hi < 0 || hi > 15 || lo > hi)
    {
        FlexNet_Info("FlexNet: ignoring invalid FLEXNETSSIDRANGE %d-%d "
                      "(must be 0..15, lo<=hi)", lo, hi);
        return 1;
    }
    g_flexnet_ssid_lo = lo;
    g_flexnet_ssid_hi = hi;
    return 1;
}

/* Split "SR4BBX-3" (or "SR4BBX") into an upper-cased base and SSID.
   Returns 0, or -1 if it is not a callsign a compact record can carry:
   base 1..6 alphanumerics, SSID 0..15. */
static int flex_split_call(const char * s, char * base, size_t baselen,
                           int * ssid)
{
    size_t n = 0;
    while (s[n] && s[n] != '-') n++;
    if (n == 0 || n > FLEXNET_LOCAL_BASE_MAX || n >= baselen) return -1;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i])) return -1;

    int v = 0;
    if (s[n] == '-')
    {
        const char * p = s + n + 1;
        if (!*p) return -1;
        for (; *p; p++)
        {
            if (!isdigit((unsigned char)*p)) return -1;
            v = v * 10 + (*p - '0');
            if (v > 15) return -1;
        }
    }
    for (size_t i = 0; i < n; i++)
        base[i] = (char)toupper((unsigned char)s[i]);
    base[n] = '\0';
    *ssid = v;
    return 0;
}

/* TRUE when `call` ("CALL" = "CALL-0", or "CALL-n") is `base` with an
   SSID in lo..hi. Several live nodes share one base call with different
   SSIDs, so a base-only comparison names the wrong station. */
static BOOL flex_call_in_range(const char * call, const char * base,
                               int lo, int hi)
{
    char cb[20] = {0};
    int  cs = 0;
    if (!call || !base || !base[0]) return FALSE;
    if (flex_split_call(call, cb, sizeof(cb), &cs) != 0) return FALSE;
    if (strcasecmp(cb, base) != 0) return FALSE;
    return cs >= lo && cs <= hi;
}

/* TRUE when `a` and `b` name the same station: same base, same SSID
   ("CALL" = "CALL-0"). Destination rows keep the base call and an SSID
   range while neighbours are stored as "CALL-n", so a plain string
   compare of the two never matches. */
static BOOL flex_same_station(const char * a, const char * b)
{
    char ab[20] = {0}, bb[20] = {0};
    int  as = 0, bs = 0;
    if (!a || !b) return FALSE;
    if (flex_split_call(a, ab, sizeof(ab), &as) != 0) return FALSE;
    if (flex_split_call(b, bb, sizeof(bb), &bs) != 0) return FALSE;
    return strcmp(ab, bb) == 0 && as == bs;
}

/* The station a synthesized D route ends at (display only).
   An explicit query SSID wins; otherwise a neighbour inside the row's
   range IS the station; otherwise a single-SSID row names it; else the
   bare base call. Writes at most outlen-1 chars. */
static void flex_detail_target(const struct FLEXNET_DEST_ENTRY * e,
                               int query_ssid, char * out, size_t outlen)
{
    if (query_ssid >= 0)
        snprintf(out, outlen, "%s-%d", e->callsign, query_ssid);
    else if (e->via_callsign[0] &&
             flex_call_in_range(e->via_callsign, e->callsign,
                                e->ssid_lo, e->ssid_hi))
        snprintf(out, outlen, "%s", e->via_callsign);
    else if (e->ssid_lo == e->ssid_hi && e->ssid_lo > 0)
        snprintf(out, outlen, "%s-%d", e->callsign, e->ssid_lo);
    else
        snprintf(out, outlen, "%s", e->callsign);
}

/* A path chain is only an answer for the destination it ends at. */
static BOOL flex_chain_ends_at(const char chain[][FLEXNET_MAX_CALLSIGN],
                               int n, const char * base, int lo, int hi)
{
    if (!chain || n < 1) return FALSE;
    return flex_call_in_range(chain[n - 1], base, lo, hi);
}

/* Returns 0 if added, 1 if already listed, -1 if the table is full. */
static int flex_local_add(const char * base, int ssid, BOOL from_apps)
{
    for (int i = 0; i < FlexNetLocalCount; i++)
        if (strcmp(FlexNetLocalCalls[i].base, base) == 0 &&
            FlexNetLocalCalls[i].ssid == ssid)
            return 1;
    if (FlexNetLocalCount >= FLEXNET_MAX_LOCAL_CALLS) return -1;

    struct FLEXNET_LOCAL_CALL * e = &FlexNetLocalCalls[FlexNetLocalCount++];
    memset(e, 0, sizeof(*e));
    strncpy(e->base, base, sizeof(e->base) - 1);
    e->ssid      = ssid;
    e->from_apps = from_apps;
    e->state     = FLEX_LOCAL_UNCHECKED;
    return 0;
}

/* Parse one `FLEXNETLOCAL <CALL>[-SSID] ...` line. Several calls per line
   are accepted, separated by spaces or commas. Returns 1 if the keyword
   matched (whatever the values), 0 if the line is unrelated — including
   FLEXNETLOCALAPPS, which shares the prefix and is not ours. */
static int flex_parse_local_line(const char * line)
{
    while (*line == ' ' || *line == '\t') line++;
    static const char key[] = "FLEXNETLOCAL";
    int klen = (int)sizeof(key) - 1;
    for (int i = 0; i < klen; i++)
        if (toupper((unsigned char)line[i]) != key[i]) return 0;

    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 0;

    while (*p)
    {
        while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':' ||
               *p == ',')
            p++;
        if (!*p || *p == ';' || *p == '#' || *p == '\r' || *p == '\n')
            break;

        char tok[16] = {0};
        int  ti = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != ',' && *p != ';' &&
               *p != '\r' && *p != '\n')
        {
            if (ti < (int)sizeof(tok) - 1) tok[ti] = *p;
            ti++;
            p++;
        }

        char base[FLEXNET_LOCAL_BASE_MAX + 1];
        int  ssid = 0;
        if (ti >= (int)sizeof(tok) ||
            flex_split_call(tok, base, sizeof(base), &ssid) < 0)
        {
            FlexNet_Info("FlexNet: ignoring invalid FLEXNETLOCAL call '%s' "
                         "(base 1-6 alphanumerics, SSID 0-15)", tok);
            continue;
        }
        if (flex_local_add(base, ssid, FALSE) < 0)
            FlexNet_Info("FlexNet: FLEXNETLOCAL table full (%d) — '%s' "
                         "ignored", FLEXNET_MAX_LOCAL_CALLS, tok);
    }
    return 1;
}

/* Parse one `FLEXNETEXTERNAL <CALL>[-SSID] <port>` line: one station per
   line, because each carries its own port. Returns 1 if the keyword
   matched (whatever the values), 0 if the line is unrelated. */
static int flex_parse_external_line(const char * line)
{
    while (*line == ' ' || *line == '\t') line++;
    static const char key[] = "FLEXNETEXTERNAL";
    int klen = (int)sizeof(key) - 1;
    for (int i = 0; i < klen; i++)
        if (toupper((unsigned char)line[i]) != key[i]) return 0;

    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 0;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    char tok[16] = {0};
    char extra[2] = {0};
    int  port = 0;
    int  n = sscanf(p, "%15s %d %1s", tok, &port, extra);

    char base[FLEXNET_LOCAL_BASE_MAX + 1];
    int  ssid = 0;
    if (n < 2 || port < 1 || port > 64 ||
        (n == 3 && extra[0] != ';' && extra[0] != '#') ||
        flex_split_call(tok, base, sizeof(base), &ssid) < 0)
    {
        FlexNet_Info("FlexNet: ignoring invalid FLEXNETEXTERNAL line "
                     "(want: FLEXNETEXTERNAL CALL[-SSID] PORT)");
        return 1;
    }

    int r = flex_local_add(base, ssid, FALSE);
    if (r < 0)
    {
        FlexNet_Info("FlexNet: FLEXNETLOCAL table full (%d) — external "
                     "%s ignored", FLEXNET_MAX_LOCAL_CALLS, tok);
        return 1;
    }
    for (int i = 0; i < FlexNetLocalCount; i++)
    {
        struct FLEXNET_LOCAL_CALL * e = &FlexNetLocalCalls[i];
        if (e->ssid != ssid || strcmp(e->base, base) != 0) continue;
        /* Listed twice: the external wins. A call cannot be both
           answered here and forwarded elsewhere. */
        e->ext_port  = port;
        e->from_apps = FALSE;
        break;
    }
    return 1;
}

/* Index of the ADVERTISED local entry `call` ("SR4BBX", "SR4BBX-3")
   names, or -1. Only bound entries count: anything we do not advertise
   must not be answered for or delivered as ours either. A COVERED
   external is advertised too, by the range record of our own call. */
static int flex_local_find(const char * call)
{
    char base[FLEXNET_LOCAL_BASE_MAX + 1];
    int  ssid = 0;
    if (!call || flex_split_call(call, base, sizeof(base), &ssid) < 0)
        return -1;
    for (int i = 0; i < FlexNetLocalCount; i++)
        if ((FlexNetLocalCalls[i].state == FLEX_LOCAL_BOUND ||
             FlexNetLocalCalls[i].state == FLEX_LOCAL_COVERED) &&
            FlexNetLocalCalls[i].ssid == ssid &&
            strcmp(FlexNetLocalCalls[i].base, base) == 0)
            return i;
    return -1;
}

/* Port of the advertised FLEXNETEXTERNAL station `call`, or 0 when it
   is not one (a local APPLICATION call, or not ours at all). */
static int flex_external_port(const char * call)
{
    int i = flex_local_find(call);
    return (i < 0) ? 0 : FlexNetLocalCalls[i].ext_port;
}

/* Does a received record (base call + SSID range) name one of our
   advertised local calls? */
static BOOL flex_local_covers(const char * base, int ssid_lo, int ssid_hi)
{
    for (int i = 0; i < FlexNetLocalCount; i++)
    {
        const struct FLEXNET_LOCAL_CALL * e = &FlexNetLocalCalls[i];
        if ((e->state == FLEX_LOCAL_BOUND || e->state == FLEX_LOCAL_COVERED) &&
            e->ssid >= ssid_lo && e->ssid <= ssid_hi &&
            strcasecmp(e->base, base) == 0)
            return TRUE;
    }
    return FALSE;
}

/* FLEXNETLOCALAPPS: every bound application call outside NODECALL's base.
   Calls on NODECALL's base are FLEXNETSSIDRANGE's to advertise, so the
   walk skips them rather than reporting them as rejected. `appls` are
   normalised callsigns ("SR4BBX", "SR4DXC-2"). */
static void flex_local_collect_apps(const char * mybase,
                                    const char appls[][FLEXNET_MAX_CALLSIGN],
                                    int n_appls)
{
    for (int i = 0; i < n_appls; i++)
    {
        char base[FLEXNET_LOCAL_BASE_MAX + 1];
        int  ssid = 0;
        if (flex_split_call(appls[i], base, sizeof(base), &ssid) < 0)
            continue;
        if (strcasecmp(base, mybase) == 0) continue;
        if (flex_local_add(base, ssid, TRUE) < 0)
            FlexNet_Info("FlexNet: FLEXNETLOCAL table full (%d) — "
                         "application call %s not advertised",
                         FLEXNET_MAX_LOCAL_CALLS, appls[i]);
    }
}

/* Settle every entry's state against the application calls this node
   actually answers. Nothing is advertised until this has run.
   `own_lo`..`own_hi` is the SSID range our own record carries
   (flex_own_ssid_range), which always includes the node SSID.

   v2.8 — an EXTERNAL on NODECALL's base is accepted when its SSID is
   outside that range: a station that shares our base call but is not
   us (a URONode on IW2OHX-3 next to IW2OHX-13). The range is one
   contiguous lo-hi, so widening it to reach such an SSID would claim
   every SSID in between, other nodes' included. The wire carries
   disjoint records of one base call (`IW2OHX 13-13`, `IW2OHX 3-3`).
   A local call on our base stays FLEXNETSSIDRANGE's job: its SSID is
   answered by an APPLICATION here, which is what the range is for.

   v2.10 — an EXTERNAL inside the range is COVERED: the range record
   already carries it, so no record of its own goes out, but it is
   forwarded like any external. The range aggregates; the node dispatches
   each SSID to whatever answers it. Only the node call itself is refused. */
static void flex_local_resolve(const char * mybase, int own_lo, int own_hi,
                               const char appls[][FLEXNET_MAX_CALLSIGN],
                               int n_appls)
{
    int my_ssid = (MYCALL[6] >> 1) & 0x0F;
    for (int i = 0; i < FlexNetLocalCount; i++)
    {
        struct FLEXNET_LOCAL_CALL * e = &FlexNetLocalCalls[i];
        if (strcasecmp(e->base, mybase) == 0)
        {
            if (!e->ext_port)
            {
                e->state = FLEX_LOCAL_NODECALL;
                continue;
            }
            if (e->ssid == my_ssid)
            {
                e->state = FLEX_LOCAL_OWNRANGE;
                continue;
            }
            if (e->ssid >= own_lo && e->ssid <= own_hi)
            {
                e->state = FLEX_LOCAL_COVERED;
                continue;
            }
        }
        /* An external is answered by the station itself; whether its
           port exists is checked against the live port table at init. */
        if (e->ext_port)
        {
            e->state = FLEX_LOCAL_BOUND;
            continue;
        }
        e->state = FLEX_LOCAL_UNBOUND;
        for (int a = 0; a < n_appls; a++)
        {
            char base[FLEXNET_LOCAL_BASE_MAX + 1];
            int  ssid = 0;
            if (flex_split_call(appls[a], base, sizeof(base), &ssid) < 0)
                continue;
            if (ssid == e->ssid && strcmp(base, e->base) == 0)
            {
                e->state = FLEX_LOCAL_BOUND;
                break;
            }
        }
    }
}

static const char * flex_local_state_name(int state)
{
    switch (state)
    {
    case FLEX_LOCAL_BOUND:    return "advertised";
    case FLEX_LOCAL_UNBOUND:  return "NOT advertised - no APPLICATION";
    case FLEX_LOCAL_NODECALL: return "NOT advertised - NODECALL base, "
                                     "use FLEXNETSSIDRANGE";
    case FLEX_LOCAL_NOPORT:   return "NOT advertised - FLEXNETEXTERNAL "
                                     "port does not exist";
    case FLEX_LOCAL_NOFWD:    return "NOT advertised - FLEXNETEXTERNAL "
                                     "needs FLEXNETTRANSIT and "
                                     "FLEXNETL2TRANSIT YES";
    case FLEX_LOCAL_OWNRANGE: return "NOT advertised - FLEXNETEXTERNAL "
                                     "names the node call";
    case FLEX_LOCAL_COVERED:  return "covered by own SSID range";
    default:                  return "unchecked";
    }
}

/* Render entry `i` as "SR4BBX" / "SR4BBX-3". */
static void flex_local_format(int i, char * out, size_t outlen)
{
    const struct FLEXNET_LOCAL_CALL * e = &FlexNetLocalCalls[i];
    if (e->ssid)
        snprintf(out, outlen, "%s-%d", e->base, e->ssid);
    else
        snprintf(out, outlen, "%s", e->base);
}

/* v2.2 — parse `FLEXNETTRANSIT YES|NO|ON|OFF|1|0` directive.
   Per RFC §15 Q2 the default is YES. Setting NO returns the node to
   pure v2.1 behaviour. Returns 1 if matched, 0 otherwise. */
static int flex_parse_transit_line(const char * line)
{
    while (*line == ' ' || *line == '\t') line++;
    if (*line == '\0' || *line == ';' || *line == '#' || *line == '\r' ||
        *line == '\n')
        return 0;

    static const char key[] = "FLEXNETTRANSIT";
    int klen = (int)sizeof(key) - 1;
    for (int i = 0; i < klen; i++)
    {
        char a = line[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (a != key[i]) return 0;
    }
    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 1;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    /* Accept YES/NO/ON/OFF/1/0 case-insensitive. */
    char buf[8] = {0};
    int bi = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
           bi < (int)sizeof(buf) - 1)
    {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        buf[bi++] = c;
        p++;
    }
    buf[bi] = '\0';

    if (strcmp(buf, "YES") == 0 || strcmp(buf, "ON") == 0 ||
        strcmp(buf, "1") == 0   || strcmp(buf, "TRUE") == 0)
    {
        g_flexnet_transit_enabled = TRUE;
    }
    else if (strcmp(buf, "NO")  == 0 || strcmp(buf, "OFF") == 0 ||
             strcmp(buf, "0")   == 0 || strcmp(buf, "FALSE") == 0)
    {
        g_flexnet_transit_enabled = FALSE;
    }
    else
    {
        FlexNet_Info("FlexNet: ignoring invalid FLEXNETTRANSIT value '%s' "
                      "(expected YES|NO|ON|OFF|1|0)", buf);
    }
    return 1;
}

/* v2.13 — operator-visible console line, kept on a silent build. One
   "FlexNet: " literal for every v2.13 warning (the silent-build gate
   counts them). */
static void flex_cfg_warn(const char * fmt, ...)
{
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    Consoleprintf("FlexNet: %s", buf);
}

/* v2.13 — the value of a table-size directive, clamped to [lo, hi].
 *
 * @param val  text after the keyword and its separator
 * @param out  receives the size; untouched when val is not a number
 * @return 0 = taken as written, 1 = clamped, -1 = not a number
 */
static int flex_size_value(const char * val, int lo, int hi, int * out)
{
    char * end = NULL;
    long v = strtol(val, &end, 10);
    if (end == val) return -1;
    if (*end && *end != ' ' && *end != '\t' && *end != '\r' &&
        *end != '\n' && *end != ';' && *end != '#')
        return -1;
    int rc = 0;
    if (v < lo) { v = lo; rc = 1; }
    if (v > hi) { v = hi; rc = 1; }
    *out = (int)v;
    return rc;
}

/* `KEY n` table-size directive (FLEXNETMAXLINKS, …). Returns 1 if the
   line is KEY, 0 otherwise. Reported on the console even on a silent
   build: a node that silently runs with a table other than the one its
   sysop wrote is the failure this guards against. */
static int flex_parse_size_line(const char * line, const char * key,
                                int lo, int hi, int * out)
{
    while (*line == ' ' || *line == '\t') line++;
    int klen = (int)strlen(key);
    for (int i = 0; i < klen; i++)
        if (toupper((unsigned char)line[i]) != key[i]) return 0;
    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 0;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    int rc = flex_size_value(p, lo, hi, out);
    if (rc < 0)
        flex_cfg_warn("%s: not a number - default kept", key);
    else if (rc > 0)
        flex_cfg_warn("%s: out of range %d-%d - %d used", key, lo, hi, *out);
    return 1;
}

/* Generic `KEY YES|NO|ON|OFF|1|0|TRUE|FALSE` parser. Returns 1 if the
   line matched KEY (whether or not the value was valid), 0 otherwise.
   New directives should use this rather than copying the block below —
   there are already two near-identical copies and a third would be the
   point at which they start drifting apart. */
static int flex_parse_bool_line(const char * line, const char * key,
                                BOOL * out)
{
    while (*line == ' ' || *line == '\t') line++;
    if (*line == '\0' || *line == ';' || *line == '#' || *line == '\r' ||
        *line == '\n')
        return 0;

    int klen = (int)strlen(key);
    for (int i = 0; i < klen; i++)
    {
        char a = line[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (a != key[i]) return 0;
    }

    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 1;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    char buf[8] = {0};
    int bi = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
           bi < (int)sizeof(buf) - 1)
    {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        buf[bi++] = c;
        p++;
    }
    buf[bi] = '\0';

    if (strcmp(buf, "YES") == 0 || strcmp(buf, "ON") == 0 ||
        strcmp(buf, "1") == 0   || strcmp(buf, "TRUE") == 0)
        *out = TRUE;
    else if (strcmp(buf, "NO")  == 0 || strcmp(buf, "OFF") == 0 ||
             strcmp(buf, "0")   == 0 || strcmp(buf, "FALSE") == 0)
        *out = FALSE;
    else
        FlexNet_Info("FlexNet: ignoring invalid %s value '%s' "
                      "(expected YES|NO|ON|OFF|1|0)", key, buf);
    return 1;
}

/* v2.3 — parse `FLEXNETL2TRANSIT YES|NO|ON|OFF|1|0`.
   Deliberately a separate directive from FLEXNETTRANSIT, and separately
   defaulted off: advertising routes is comparatively harmless, whereas
   rewriting other stations' frames is not something a node should begin
   doing because it inherited a setting. Returns 1 if matched. */
static int flex_parse_l2transit_line(const char * line)
{
    while (*line == ' ' || *line == '\t') line++;
    if (*line == '\0' || *line == ';' || *line == '#' || *line == '\r' ||
        *line == '\n')
        return 0;

    static const char key[] = "FLEXNETL2TRANSIT";
    int klen = (int)sizeof(key) - 1;
    for (int i = 0; i < klen; i++)
    {
        char a = line[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (a != key[i]) return 0;
    }
    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 1;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    char buf[8] = {0};
    int bi = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
           bi < (int)sizeof(buf) - 1)
    {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        buf[bi++] = c;
        p++;
    }
    buf[bi] = '\0';

    if (strcmp(buf, "YES") == 0 || strcmp(buf, "ON") == 0 ||
        strcmp(buf, "1") == 0   || strcmp(buf, "TRUE") == 0)
        g_flexnet_l2_transit_enabled = TRUE;
    else if (strcmp(buf, "NO")  == 0 || strcmp(buf, "OFF") == 0 ||
             strcmp(buf, "0")   == 0 || strcmp(buf, "FALSE") == 0)
        g_flexnet_l2_transit_enabled = FALSE;
    else
        FlexNet_Info("FlexNet: ignoring invalid FLEXNETL2TRANSIT value "
                      "'%s' (expected YES|NO|ON|OFF|1|0)", buf);
    return 1;
}

/* Parse `FLEXNETLT3BYTE YES|NO|ON|OFF|1|0`. Returns 1 if matched. */
static int flex_parse_lt3byte_line(const char * line)
{
    while (*line == ' ' || *line == '\t') line++;
    if (*line == '\0' || *line == ';' || *line == '#' || *line == '\r' ||
        *line == '\n')
        return 0;

    static const char key[] = "FLEXNETLT3BYTE";
    int klen = (int)sizeof(key) - 1;
    for (int i = 0; i < klen; i++)
    {
        char a = line[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (a != key[i]) return 0;
    }
    const char * p = line + klen;
    if (*p != ' ' && *p != '\t' && *p != '=' && *p != ':') return 1;
    while (*p == ' ' || *p == '\t' || *p == '=' || *p == ':') p++;

    char buf[8] = {0};
    int bi = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
           bi < (int)sizeof(buf) - 1)
    {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        buf[bi++] = c;
        p++;
    }
    buf[bi] = '\0';

    if (strcmp(buf, "YES") == 0 || strcmp(buf, "ON") == 0 ||
        strcmp(buf, "1") == 0   || strcmp(buf, "TRUE") == 0)
        g_flexnet_lt3byte_enabled = TRUE;
    else if (strcmp(buf, "NO")  == 0 || strcmp(buf, "OFF") == 0 ||
             strcmp(buf, "0")   == 0 || strcmp(buf, "FALSE") == 0)
        g_flexnet_lt3byte_enabled = FALSE;
    else
        FlexNet_Info("FlexNet: ignoring invalid FLEXNETLT3BYTE value "
                      "'%s' (expected YES|NO|ON|OFF|1|0)", buf);
    return 1;
}

/* v2.5 — FLEXNET OVER KISS PORTS.
 *
 * An AXUDP neighbour is declared by the F flag of its MAP entry; a KISS
 * port has no MAP, so the declaration lives in the port's own block:
 *
 *   PORT
 *    PORTNUM=5
 *    TYPE=ASYNC
 *    PROTOCOL=KISS
 *    ...
 *    FLEXNET=YES                 FlexNet on this port
 *    FLEXNETLINK=NODEB-2         a FlexNet neighbour on it (repeatable)
 *    FLEXNETLINK=NODEC F+        ...with the v2.4 link options
 *   ENDPORT
 *
 * Stock config.c ignores both keywords with its "not recognised" notice;
 * flex_load_config() reads them back from the PORT blocks.
 *
 * The other difference from AXUDP is who opens the L2 link. Every AXUDP
 * peer seen so far ((X)Net, PC/Flexnet) SABMs us, so no code here ever
 * connected out. Two LinBPQ nodes on one KISS channel would each wait for
 * the other, so a declared link is kept up from this side: SABM when no
 * LINK exists, back off when the neighbour does not answer, and start the
 * CE handshake as soon as the link reaches state 5.
 *
 * v2.6 — the same keeper on AXUDP, for LinBPQ neighbours: two LinBPQ
 * nodes on AXUDP also wait for each other (seen when IW2OHX-12 moved from
 * PC/Flexnet to LinBPQ: its link to IR2UFV came back after a restart only
 * once a NODES exchange made BPQ open L2). `FLEXNETLINK=CALL` in an AXIP
 * port block (before CONFIG) opts one neighbour in; it must also have an
 * F-flagged MAP entry, which carries its address and its link options.
 * Opt-in per neighbour because (X)Net and PC/Flexnet always open the link
 * themselves and nothing has shown them needing us to. */
/* KISS links + AXUDP keepers, from bpq32.cfg and FLINK ADD together. */
#define FLEXNET_MAX_PORT_LINKS      64
#define FLEXNET_MAX_FLEX_PORTS      16
#define FLEXNET_PORTLINK_SCAN        1   /* s between keeper passes */
#define FLEXNET_PORTLINK_FIRST       5   /* s after start-up, plus jitter */
#define FLEXNET_PORTLINK_REOPEN     10   /* s after a live link went away */
#define FLEXNET_PORTLINK_RETRY      60   /* s after an unanswered SABM run */
#define FLEXNET_PORTLINK_RETRY_MAX 900

/* Hardware types the link keeper may open on, as config.c numbers them:
   ASYNC (serial or TCP KISS) and I2C KISS. */
#define FLEX_HW_ASYNC   0
#define FLEX_HW_I2C    22

struct FLEXNET_PORT_LINK
{
    int     port;
    UCHAR   axcall[7];
    char    call[20];
    int     opts;
    BOOL    usable;      /* KISS with FLEXNET=YES, or AXIP with MAP ... F */
    BOOL    was_up;
    int     backoff;     /* s; 0 until a SABM run goes unanswered */
    time_t  next_try;
    unsigned long opens;
    BOOL    runtime;     /* v2.13 added by FLINK ADD */
};

static struct FLEXNET_PORT_LINK g_port_links[FLEXNET_MAX_PORT_LINKS];
static int    g_port_link_count = 0;
static int    g_flex_ports[FLEXNET_MAX_FLEX_PORTS];
static int    g_flex_port_count = 0;
static time_t g_port_link_scanned = 0;

extern BOOL FindLink(UCHAR * LinkCall, UCHAR * OurCall, int Port,
                     struct _LINKTABLE ** REQLINK);
extern VOID SENDSABM(struct _LINKTABLE * LINK);
extern VOID L2SENDCOMMAND(struct _LINKTABLE * LINK, int CMD);
extern VOID CLEAROUTLINK(struct _LINKTABLE * LINK);
/* AX.25 v2.2 §4.3.3.3 DISC and the P/F bit, as L2Code.c's DISC / PFBIT
   (local to that file). */
#define FLEX_AX25_DISC  0x43
#define FLEX_AX25_PF    0x10

/* Operator-visible config problems. One format string, so a silent build
   gains a single `FlexNet: ` literal for the whole feature. */
#define flex_port_warn(port, ...) do {                                   \
        char _w[160];                                                    \
        snprintf(_w, sizeof(_w), __VA_ARGS__);                           \
        Consoleprintf("FlexNet: port %d: %s", (port), _w);               \
    } while (0)

/* `KEY=value` with KEY matched exactly and case-insensitively, so that
 * FLEXNET does not swallow FLEXNETLINK or the global FLEXNETTRANSIT.
 *
 * @return the value (leading blanks skipped), or NULL when `line` is
 *         not this keyword
 */
static const char * flex_port_key(const char * line, const char * key)
{
    while (*line == ' ' || *line == '\t') line++;
    size_t klen = strlen(key);
    for (size_t i = 0; i < klen; i++)
    {
        if (toupper((unsigned char)line[i]) != key[i]) return NULL;
    }
    const char * p = line + klen;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '=') return NULL;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static BOOL flex_port_is_flexnet(int port)
{
    for (int i = 0; i < g_flex_port_count; i++)
        if (g_flex_ports[i] == port) return TRUE;
    return FALSE;
}

/* Append one declared link (not yet checked against the port: see
 * flex_port_links_resolve() for bpq32.cfg, FlexNet_CmdLink for FLINK).
 *
 * @param rc  -1 table full, -2 not a callsign
 * @return the new entry, or NULL
 */
static struct FLEXNET_PORT_LINK * flex_port_link_append(int port,
        const char * call, int opts, BOOL runtime, int * rc)
{
    if (g_port_link_count >= FLEXNET_MAX_PORT_LINKS) { *rc = -1; return NULL; }
    struct FLEXNET_PORT_LINK * pl = &g_port_links[g_port_link_count];
    memset(pl, 0, sizeof(*pl));
    if (!ConvToAX25((unsigned char *)call, pl->axcall))
    {
        *rc = -2;
        return NULL;
    }
    pl->port = port;
    pl->opts = opts;
    pl->runtime = runtime;
    snprintf(pl->call, sizeof(pl->call), "%s", call);
    g_port_link_count++;
    return pl;
}

/* `FLEXNETLINK=CALL[-SSID] [F<opts>]` inside the block of `port`. */
static void flex_parse_port_link(int port, const char * val)
{
    char call[20] = {0}, optok[12] = {0};
    if (sscanf(val, "%19s %11s", call, optok) < 1 || call[0] == ';')
    {
        flex_port_warn(port, "FLEXNETLINK without a callsign - ignored");
        return;
    }
    for (char * c = call; *c; c++) *c = (char)toupper((unsigned char)*c);

    int opts = 0;
    if (optok[0] && optok[0] != ';' && optok[0] != '#')
    {
        const char * s = optok;
        if (*s == 'F' || *s == 'f') s++;
        if (FlexNet_ParseLinkOpts(s, &opts) != 0)
        {
            flex_port_warn(port, "FLEXNETLINK %s: unknown link option '%s'"
                           " - link uses default policy", call, optok);
            opts = 0;
        }
    }

    int rc = 0;
    if (!flex_port_link_append(port, call, opts, FALSE, &rc))
    {
        if (rc == -1)
            flex_port_warn(port, "FLEXNETLINK %s: table full (%d) - ignored",
                           call, FLEXNET_MAX_PORT_LINKS);
        else
            flex_port_warn(port, "FLEXNETLINK '%s' is not a callsign - "
                           "ignored", call);
    }
}

/* Called for every line of bpq32.cfg. Tracks PORT ... ENDPORT and the
 * port number the way config.c assigns it: PORTNUM= when given, else the
 * block's ordinal. A driver's CONFIG section (AXIP MAP lines and the
 * like) is the driver's, not ours, and is skipped.
 */
static void flex_parse_port_block_line(const char * line)
{
    static BOOL in_port = FALSE, in_driver_cfg = FALSE;
    static int  ordinal = 0, portnum = 0;
    static BOOL want_flexnet = FALSE;
    static int  first_link = 0;

    const char * p = line;
    while (*p == ' ' || *p == '\t') p++;
    char word[16] = {0};
    sscanf(p, "%15[A-Za-z]", word);
    for (char * c = word; *c; c++) *c = (char)toupper((unsigned char)*c);

    if (!in_port)
    {
        if (strcmp(word, "PORT") == 0 && (p[4] == '\0' || isspace((unsigned char)p[4])))
        {
            in_port = TRUE;
            in_driver_cfg = FALSE;
            want_flexnet = FALSE;
            portnum = ++ordinal;
            first_link = g_port_link_count;
        }
        return;
    }

    if (strcmp(word, "ENDPORT") == 0)
    {
        /* PORTNUM= may follow FLEXNETLINK= in the block. */
        for (int i = first_link; i < g_port_link_count; i++)
            g_port_links[i].port = portnum;
        if (want_flexnet && !flex_port_is_flexnet(portnum) &&
            g_flex_port_count < FLEXNET_MAX_FLEX_PORTS)
            g_flex_ports[g_flex_port_count++] = portnum;
        in_port = FALSE;
        return;
    }
    if (in_driver_cfg) return;
    if (strcmp(word, "CONFIG") == 0) { in_driver_cfg = TRUE; return; }

    const char * v;
    if ((v = flex_port_key(p, "PORTNUM")) != NULL)
    {
        int n = atoi(v);
        if (n > 0) portnum = n;
    }
    else if ((v = flex_port_key(p, "FLEXNET")) != NULL)
    {
        char b[8] = {0};
        sscanf(v, "%7s", b);
        for (char * c = b; *c; c++) *c = (char)toupper((unsigned char)*c);
        if (!strcmp(b, "YES") || !strcmp(b, "ON") || !strcmp(b, "1") ||
            !strcmp(b, "TRUE"))
            want_flexnet = TRUE;
        else if (!strcmp(b, "NO") || !strcmp(b, "OFF") || !strcmp(b, "0") ||
                 !strcmp(b, "FALSE"))
            want_flexnet = FALSE;
        else
            flex_port_warn(portnum, "invalid FLEXNET value '%s' "
                           "(expected YES|NO|ON|OFF|1|0)", b);
    }
    else if ((v = flex_port_key(p, "FLEXNETLINK")) != NULL)
        flex_parse_port_link(portnum, v);
}

/* Check every declared link against the ports LinBPQ actually built.
   Runs once, after flex_load_config(). */
static void flex_port_links_resolve(void)
{
    for (int i = 0; i < g_port_link_count; i++)
    {
        struct FLEXNET_PORT_LINK * pl = &g_port_links[i];
        struct PORTCONTROL * PORT = GetPortTableEntryFromPortNum(pl->port);

        int axip = PORT ? FlexNet_AXIPMapState(pl->axcall, pl->port) : -1;

        if (!PORT)
            flex_port_warn(pl->port, "FLEXNETLINK %s: no such port", pl->call);
        else if (axip == 0)
            flex_port_warn(pl->port, "FLEXNETLINK %s: AXUDP port has no "
                           "MAP %s ... F - link ignored", pl->call, pl->call);
        else if (axip < 0 &&
                 PORT->PORTTYPE != FLEX_HW_ASYNC &&
                 PORT->PORTTYPE != FLEX_HW_I2C)
            flex_port_warn(pl->port, "FLEXNETLINK %s: not a KISS or AXUDP "
                           "port", pl->call);
        else if (axip < 0 && !flex_port_is_flexnet(pl->port))
            flex_port_warn(pl->port, "FLEXNETLINK %s: port has no FLEXNET=YES"
                           " - link ignored", pl->call);
        else
        {
            /* On AXUDP the MAP entry's F options govern the link; options
               written on FLEXNETLINK= as well would be a second, silently
               ignored copy. */
            if (axip > 0 && pl->opts)
            {
                flex_port_warn(pl->port, "FLEXNETLINK %s: options belong on "
                               "the MAP entry on AXUDP - ignored here",
                               pl->call);
                pl->opts = 0;
            }
            pl->usable = TRUE;
            /* Desynchronise two nodes that start together, so their first
               SABMs do not collide on a half-duplex channel. */
            unsigned h = 0;
            for (const char * c = pl->call; *c; c++)
                h = h * 31u + (unsigned char)*c;
            pl->next_try = time(NULL) + FLEXNET_PORTLINK_FIRST +
                           (time_t)(h % 10u);
            FlexNet_Info("FlexNet: port %d: FlexNet link to %s%s",
                          pl->port, pl->call, pl->opts ? " (with options)" : "");
        }
    }
}

/* The declared link for this peer on this port, matched as the AXIP MAP
 * lookup does (6 call bytes + SSID bits).
 */
static struct FLEXNET_PORT_LINK * flex_port_link_find(const UCHAR * axcall,
                                                      int port)
{
    for (int i = 0; i < g_port_link_count; i++)
    {
        struct FLEXNET_PORT_LINK * pl = &g_port_links[i];
        if (!pl->usable || pl->port != port) continue;
        if (memcmp(pl->axcall, axcall, 6) == 0 &&
            (pl->axcall[6] & 0x1E) == (axcall[6] & 0x1E))
            return pl;
    }
    return NULL;
}

/* Link options of a FLEXNETLINK-declared neighbour.
 *
 * @param peer_axcall  7-byte AX.25 callsign
 * @param bpq_port     BPQ port number
 * @return FLEX_LOPT_* bits, or -1 when no usable FLEXNETLINK names it
 * @note FlexNet_IsPeerFlexNetMapped() and FlexNet_PeerLinkOpts()
 *       (bpqaxip.c) fall back to this, so every FlexNet gate treats a
 *       declared KISS neighbour exactly like an F-flagged MAP entry.
 */
int FlexNet_PortLinkOpts(unsigned char * peer_axcall, int bpq_port)
{
    if (!peer_axcall) return -1;
    struct FLEXNET_PORT_LINK * pl = flex_port_link_find(peer_axcall, bpq_port);
    return pl ? pl->opts : -1;
}

/* Open an L2 link from the node call to a declared neighbour. The LINK is
   a downlink with no circuit attached: every connect/fail/close path in
   L2Code.c returns early on a NULL CIRCUITPOINTER, so nothing is reported
   to a user, and the CE session is started by the keeper on UA. */
static BOOL flex_port_link_open(struct FLEXNET_PORT_LINK * pl,
                                struct _LINKTABLE * LINK)
{
    struct PORTCONTROL * PORT = GetPortTableEntryFromPortNum(pl->port);
    if (!PORT || !LINK) return FALSE;

    LINK->LINKPORT   = PORT;
    LINK->L2TIME     = PORT->PORTT1;
    LINK->LINKWINDOW = PORT->PORTWINDOW;
    LINK->L2STATE    = 2;               /* SABM sent, no XID */
    LINK->LINKTYPE   = 2;
    memcpy(LINK->LINKCALL, pl->axcall, 7);
    memcpy(LINK->OURCALL, MYCALL, 7);
    pl->opens++;
    FlexNet_Info("FlexNet: port %d: opening link to %s", pl->port, pl->call);
    SENDSABM(LINK);
    return TRUE;
}

/* Keep every declared link up (KISS, and AXUDP since v2.6). */
static void flex_port_links_keep(time_t now)
{
    if (g_port_link_count == 0) return;
    if (now - g_port_link_scanned < FLEXNET_PORTLINK_SCAN) return;
    g_port_link_scanned = now;

    for (int i = 0; i < g_port_link_count; i++)
    {
        struct FLEXNET_PORT_LINK * pl = &g_port_links[i];
        if (!pl->usable) continue;

        struct _LINKTABLE * LINK = NULL;
        if (FindLink(pl->axcall, (UCHAR *)MYCALL, pl->port, &LINK))
        {
            if (!flex_l2_connected(LINK)) continue;   /* connecting or closing */
            pl->was_up  = TRUE;
            pl->backoff = 0;
            /* The neighbour's SABM is handled by the accept hook in
               L2Code.c; a link we opened ourselves gets its session here,
               without waiting for the 30 s proactive scan. */
            if (!LINK->FlexNetLink && LINK->DIGIS[0] == 0)
                FlexNet_InitSession(LINK, pl->port);
            continue;
        }

        if (pl->was_up)
        {
            pl->was_up   = FALSE;
            pl->next_try = now + FLEXNET_PORTLINK_REOPEN;
            continue;
        }
        if (now < pl->next_try) continue;

        if (!LINK)                      /* no free LINKTABLE slot */
        {
            pl->next_try = now + FLEXNET_PORTLINK_RETRY;
            continue;
        }
        if (!flex_port_link_open(pl, LINK)) continue;

        /* The next pass that finds no LINK means this SABM run retried
           out (FRACK x RETRIES): wait, doubling up to the cap. */
        pl->backoff = pl->backoff ? pl->backoff * 2 : FLEXNET_PORTLINK_RETRY;
        if (pl->backoff > FLEXNET_PORTLINK_RETRY_MAX)
            pl->backoff = FLEXNET_PORTLINK_RETRY_MAX;
        pl->next_try = now + pl->backoff;
    }
}

/* Read bpq32.cfg from the cwd and look for our directives. LinBPQ has
   already parsed its own keys before our Init runs; we only consume the
   ones it ignores. Soft-failure: if the file can't be opened, just keep
   defaults. */
static void flex_load_config(void)
{
    FILE * fp = fopen("bpq32.cfg", "r");
    if (!fp)
    {
        FlexNet_Info("FlexNet: bpq32.cfg not readable — keeping defaults");
        return;
    }
    char line[512];
    while (fgets(line, sizeof(line), fp))
    {
        flex_parse_port_block_line(line);
        if (flex_parse_ssidrange_line(line)) continue;
        /* Before FLEXNETLOCAL, whose keyword is its prefix. */
        if (flex_parse_bool_line(line, "FLEXNETLOCALAPPS",
                                 &g_flexnet_local_apps)) continue;
        if (flex_parse_local_line(line))     continue;
        if (flex_parse_external_line(line))  continue;
        if (flex_parse_transit_line(line))   continue;
        if (flex_parse_l2transit_line(line)) continue;
        if (flex_parse_bool_line(line, "FLEXNETCROSSPORT",
                                 &g_flexnet_crossport_enabled)) continue;
        if (flex_parse_bool_line(line, "FLEXNETPATHFORWARD",
                                 &g_flexnet_path_forward_enabled)) continue;
        if (flex_parse_lt3byte_line(line))   continue;
        if (flex_parse_bool_line(line, "FLEXNETPCFQUIESCE",
                                 &g_flexnet_pcf_quiesce)) continue;
        if (flex_parse_bool_line(line, "FLEXNETCFALLBACK",
                                 &g_flexnet_cfallback_enabled)) continue;
        if (flex_parse_bool_line(line, "FLEXNETCBYCOST",
                                 &g_flexnet_cbycost_enabled)) continue;
        if (flex_parse_size_line(line, "FLEXNETCHOPCOST", 0,
                                 FLEXNET_CHOPCOST_MAX, &g_flexnet_chopcost))
            continue;
        if (flex_parse_size_line(line, "FLEXNETL2FRAMELEN", 0,
                                 FLEXNET_L2_FRAMELEN_MAX,
                                 &g_flexnet_l2_framelen))
        {
            if (g_flexnet_l2_framelen > 0 &&
                g_flexnet_l2_framelen < FLEXNET_L2_FRAMELEN_MIN)
            {
                flex_cfg_warn("FLEXNETL2FRAMELEN: below %d - %d used",
                              FLEXNET_L2_FRAMELEN_MIN, FLEXNET_L2_FRAMELEN_MIN);
                g_flexnet_l2_framelen = FLEXNET_L2_FRAMELEN_MIN;
            }
            continue;
        }
        /* Before FLEXNETREGISTER, whose keyword is their prefix. */
        {
            char host[FLEX_REG_HOST_MAX + 1];
            if (flex_parse_text_line(line, "FLEXNETREGISTERHOST", host,
                                     sizeof(host)))
            {
                if (flex_registry_host_ok(host))
                    snprintf(g_flexnet_register_host,
                             sizeof(g_flexnet_register_host), "%s", host);
                else
                    flex_cfg_warn("FLEXNETREGISTERHOST: not a host name - %s kept",
                                  g_flexnet_register_host);
                continue;
            }
        }
        if (flex_parse_text_line(line, "FLEXNETREGISTERINFO",
                                 g_flexnet_register_info,
                                 sizeof(g_flexnet_register_info)))
            continue;
        if (flex_parse_bool_line(line, "FLEXNETREGISTER",
                                 &g_flexnet_register)) continue;
        if (flex_parse_size_line(line, "FLEXNETMAXLINKS", FLEXNET_MIN_SESSIONS,
                                 FLEXNET_CAP_SESSIONS, &g_cfg_max_sessions))
            continue;
        if (flex_parse_size_line(line, "FLEXNETMAXDESTS", FLEXNET_MIN_DESTS,
                                 FLEXNET_CAP_DESTS, &g_cfg_max_dests))
            continue;
        if (flex_parse_size_line(line, "FLEXNETMAXROUTES", FLEXNET_MIN_ROUTES,
                                 FLEXNET_CAP_DESTS, &g_cfg_max_routes))
            continue;
        if (flex_parse_size_line(line, "FLEXNETLOGSIZE", 0,
                                 FLEXNET_LOG_SIZE_MB_MAX, &g_flexlog_size_mb))
            continue;
        if (flex_parse_size_line(line, "FLEXNETLOGKEEP", 1,
                                 FLEXNET_LOG_KEEP_MAX, &g_flexlog_keep))
            continue;
        if (flex_parse_size_line(line, "FLEXNETMAXCIRCUITS",
                                 FLEXNET_MIN_CIRCUITS, FLEXNET_CAP_CIRCUITS,
                                 &g_cfg_max_circuits))
            continue;
    }
    fclose(fp);
}

/* Resolve the FLEXNETLOCAL / FLEXNETLOCALAPPS set against the
   application calls this node answers. Runs from the lazy FlexNet_Init,
   i.e. after LinBPQ has parsed its APPLICATION lines. */
static void flex_local_init(void)
{
    if (FlexNetLocalCount == 0 && !g_flexnet_local_apps) return;

    char mybase[20] = {0};
    flex_normalize_callsign((unsigned char *)MYCALL, mybase, sizeof(mybase));
    char * dash = strchr(mybase, '-');
    if (dash) *dash = '\0';

    static char appls[NumberofAppls][FLEXNET_MAX_CALLSIGN];
    int n_appls = 0;
    for (int i = 0; i < NumberofAppls; i++)
    {
        /* L2Code.c's own test for "this APPLICATION has a call". */
        if (APPLCALLTABLE[i].APPLCALL[0] <= 0x40) continue;
        flex_normalize_callsign(APPLCALLTABLE[i].APPLCALL, appls[n_appls],
                                sizeof(appls[n_appls]));
        if (appls[n_appls][0]) n_appls++;
    }

    if (g_flexnet_local_apps)
        flex_local_collect_apps(mybase, (const char (*)[FLEXNET_MAX_CALLSIGN])appls,
                                n_appls);
    int my_ssid = (MYCALL[6] >> 1) & 0x0F;
    int own_lo = my_ssid, own_hi = my_ssid;
    flex_own_ssid_range(my_ssid, &own_lo, &own_hi);
    flex_local_resolve(mybase, own_lo, own_hi,
                       (const char (*)[FLEXNET_MAX_CALLSIGN])appls, n_appls);

    /* An external is delivered by L2 forwarding. Advertising one that
       cannot be forwarded, or whose port does not exist, is a black hole. */
    for (int i = 0; i < FlexNetLocalCount; i++)
    {
        struct FLEXNET_LOCAL_CALL * e = &FlexNetLocalCalls[i];
        if (!e->ext_port) continue;
        if (e->state != FLEX_LOCAL_BOUND && e->state != FLEX_LOCAL_COVERED)
            continue;
        if (!GetPortTableEntryFromPortNum(e->ext_port))
            e->state = FLEX_LOCAL_NOPORT;
        else if (!g_flexnet_transit_enabled || !g_flexnet_l2_transit_enabled)
            e->state = FLEX_LOCAL_NOFWD;
    }

    int bound = 0;
    for (int i = 0; i < FlexNetLocalCount; i++)
    {
        char call[16];
        flex_local_format(i, call, sizeof(call));
        if (FlexNetLocalCalls[i].state == FLEX_LOCAL_BOUND &&
            FlexNetLocalCalls[i].ext_port)
            FlexNet_Info("FlexNet: external station %s advertised, "
                         "forwarded on port %d", call,
                         FlexNetLocalCalls[i].ext_port);
        else if (FlexNetLocalCalls[i].state == FLEX_LOCAL_COVERED)
            FlexNet_Info("FlexNet: external station %s covered by own SSID "
                         "range, forwarded on port %d", call,
                         FlexNetLocalCalls[i].ext_port);
        else if (FlexNetLocalCalls[i].state == FLEX_LOCAL_BOUND)
        {
            bound++;
            FlexNet_Info("FlexNet: local call %s advertised%s", call,
                         FlexNetLocalCalls[i].from_apps
                             ? " (FLEXNETLOCALAPPS)" : "");
        }
        else
            /* Bare Consoleprintf, like the advertised[]-full warning: an
               operator must see this on a silent production build too. */
            Consoleprintf("FlexNet: WARNING local call %s %s", call,
                          flex_local_state_name(FlexNetLocalCalls[i].state));
    }
    /* L2Code.c skips every APPLICATION call when BBS=0, so nothing we
       advertise would be answered. */
    if (bound > 0 && BBS == 0)
        Consoleprintf("FlexNet: WARNING BBS=0 - application calls are not "
                      "answered, %d advertised local call(s) will refuse "
                      "connects", bound);
}

static int g_flexnet_init_done = 0;

/* The table sizes in force: what the directives asked for, defaults
   where they are absent. A neighbour cannot offer more destinations
   than the node can hold, so the per-neighbour tables never exceed the
   destination table. */
static void flex_tables_sizes(int * ns, int * nd, int * nr, int * nc)
{
    *ns = g_cfg_max_sessions > 0 ? g_cfg_max_sessions : FLEXNET_DEF_SESSIONS;
    *nd = g_cfg_max_dests    > 0 ? g_cfg_max_dests    : FLEXNET_DEF_DESTS;
    *nr = g_cfg_max_routes   > 0 ? g_cfg_max_routes   : FLEXNET_DEF_ROUTES;
    *nc = g_cfg_max_circuits > 0 ? g_cfg_max_circuits : FLEXNET_DEF_CIRCUITS;
    if (*nr > *nd) *nr = *nd;
}

/* Allocate every size-dependent table once.
 *
 * Ownership: the blocks belong to this module for the life of the
 * process and are never freed; a slot's learned/advertised routes point
 * into one shared block per table, so swapping two slots' state structs
 * (flex_learned_adopt) swaps their storage with them.
 *
 * @return 0 on success, -1 when memory is short (limits stay 0: FlexNet
 *         is then inert rather than writing through NULL)
 */
static int flex_tables_alloc(int ns, int nd, int nr, int nc)
{
    size_t s = (size_t)ns, r = (size_t)nr;
    struct FLEXNET_DEST_ENTRY      * dests = calloc((size_t)nd, sizeof(*dests));
    int                            * order = calloc((size_t)nd, sizeof(*order));
    struct FLEXNET_SESSION         * sess  = calloc(s, sizeof(*sess));
    struct FLEXNET_LEARNED_STATE   * lrn   = calloc(s, sizeof(*lrn));
    struct FLEXNET_ADVERTISED_STATE * adv  = calloc(s, sizeof(*adv));
    struct FLEXNET_LEARNED_ROUTE   * lr    = calloc(s * r, sizeof(*lr));
    struct FLEXNET_ADVERTISED_ROUTE * ar   = calloc(s * r, sizeof(*ar));
    struct FLEXNET_L2_TRANSIT      * circ  = flex_circuits_calloc((size_t)nc);
    int    * lopts = calloc(s, sizeof(int));
    time_t * kae   = calloc(s, sizeof(time_t));
    time_t * reap  = calloc(s, sizeof(time_t));
    BOOL   * nbr   = calloc(s, sizeof(BOOL));
    time_t * rst   = calloc(s, sizeof(time_t));

    if (!dests || !order || !sess || !lrn || !adv || !lr || !ar || !circ ||
        !lopts || !kae || !reap || !nbr || !rst)
    {
        free(dests); free(order); free(sess); free(lrn); free(adv);
        free(lr); free(ar); free(circ); free(lopts); free(kae);
        free(reap); free(nbr); free(rst);
        return -1;
    }
    for (size_t i = 0; i < s; i++)
    {
        lrn[i].routes = &lr[i * r];
        adv[i].advs   = &ar[i * r];
    }
    FlexNetDests = dests;           g_dest_order = order;
    FlexNetSessions = sess;         FlexNetLearned = lrn;
    FlexNetAdvertised = adv;        FlexNetL2Transit = circ;
    g_link_opts = lopts;            g_ka_echo_at = kae;
    g_reap_bad_since = reap;        g_nbr_entered = nbr;
    g_reset_tx = rst;
    g_flex_max_sessions = ns;       g_flex_max_dests = nd;
    g_flex_max_routes = nr;         g_flex_max_circuits = nc;
    return 0;
}

void FlexNet_Init(void)
{
    if (g_flexnet_init_done) return;
    g_flexnet_init_done = 1;

    FlexNetDestCount = 0;
    FlexNetSessionCount = 0;
    memset(FlexNetProbes, 0, sizeof(FlexNetProbes));
    memset(FlexNetTransitSessions, 0, sizeof(FlexNetTransitSessions));
    flex_load_config();
    {
        int ns, nd, nr, nc;
        flex_tables_sizes(&ns, &nd, &nr, &nc);
        if (flex_tables_alloc(ns, nd, nr, nc) != 0)
        {
            flex_cfg_warn("tables: out of memory - default sizes used");
            if (flex_tables_alloc(FLEXNET_DEF_SESSIONS, FLEXNET_DEF_DESTS,
                                  FLEXNET_DEF_ROUTES,
                                  FLEXNET_DEF_CIRCUITS) != 0)
                flex_cfg_warn("tables: out of memory - FlexNet off");
        }
    }
    flex_port_links_resolve();
    flex_local_init();
    FlexNet_Info("FlexNet: initialized (max %d links, %d dests, %d routes "
                 "per link, %d circuits, transit-role %s)",
                g_flex_max_sessions, g_flex_max_dests, g_flex_max_routes,
                g_flex_max_circuits,
                g_flexnet_transit_enabled ? "ENABLED (v2.2)" : "disabled");
    if (g_flexnet_transit_enabled)
        FlexNet_Info("FlexNet: L2 forwarding %s — advertising %s",
                      g_flexnet_l2_transit_enabled ? "ENABLED (digi-chain "
                          "rewriting)" : "disabled",
                      g_flexnet_l2_transit_enabled
                          ? "ALL learned destinations (we can carry them)"
                          : "direct neighbours only (all we can carry)");
    if (g_flexnet_crossport_enabled)
        FlexNet_Info("FlexNet: cross-port routing %s",
                     flex_crossport_active()
                         ? "ENABLED (FLEXNETCROSSPORT)"
                         : "NOT active - FLEXNETCROSSPORT needs FLEXNETTRANSIT "
                           "and FLEXNETL2TRANSIT YES");
    if (g_flexnet_lt3byte_enabled)
        FlexNet_Info("FlexNet: 3-byte LINK_TIME accepted (FLEXNETLT3BYTE) "
                      "— single-digit link times now fold into "
                      "our_link_time");
    if (g_flexnet_ssid_lo >= 0)
        FlexNet_Info("FlexNet: advertising SSID range %d-%d "
                      "(from FLEXNETSSIDRANGE)",
                      g_flexnet_ssid_lo, g_flexnet_ssid_hi);
}

/* ── Session management ──────────────────────────────────────────────── */

static struct FLEXNET_SESSION * flex_find_session(LINKTABLE * LINK)
{
    for (int i = 0; i < FlexNetSessionCount; i++)
        if (FlexNetSessions[i].LINK == LINK && FlexNetSessions[i].active)
            return &FlexNetSessions[i];
    return NULL;
}

/* v2.1.39 — a session is "established" for FL-status / route-advert /
   re-init-guard purposes if EITHER we saw the peer's INIT (got_peer_init)
   OR we inferred establishment from sustained peer traffic. */
static BOOL flex_is_established(const struct FLEXNET_SESSION * sess)
{
    return sess->got_peer_init || sess->flex_est_inferred;
}

/* v2.6.2 — an INIT on an already-established session means the peer
   restarted its FlexNet layer under a live L2 link: it re-SABMed a link
   BPQ kept, so no new session (and no INIT of ours) follows. Captures
   (2026-10-12) show (X)Net then repeats its INIT every ~190 s and sends
   no keepalives and no route records until it gets ours — indefinitely.
   The guard stops two LinBPQ peers answering each other's answer: the
   restarting side sent its own INIT moments before ours arrives. */
#define FLEXNET_REINIT_GUARD 60   /* s */

static BOOL flex_reinit_answer(BOOL established, time_t last_init_tx, time_t now)
{
    if (!established)
        return FALSE;
    /* now < last_init_tx: wall clock stepped back; answer, never wedge. */
    return last_init_tx == 0 || now < last_init_tx ||
           now - last_init_tx >= FLEXNET_REINIT_GUARD;
}

/* v2.1.39 — infer FlexNet-layer establishment from sustained peer traffic
   when the one-shot type-0 INIT was missed.

   The peer emits its type-0 INIT exactly once, right after the AX.25 L2
   session comes up (skill §1.3). Whenever BPQ recycles our LINKTABLE slot
   mid-session (reaper / auto-recreate at flex_find_session, or the
   new-LINK-same-callsign path) while the peer's L2 link stays continuously
   up, our session object is reborn long after that INIT — so got_peer_init
   can never flip and FL pins the link at PENDING, even though KA, link-time
   and compact-route frames all flow normally and the peer's own L-table
   shows us fully converged (observed 2026-07-09: -14/-4 report our nodes at
   Q=4 RTT=2/5, rr+% ~0.1%, while IW2OHX-13/IR2UFV showed PENDING).

   A link exchanging valid CE frames over a healthy L2 *is* up — the
   symmetric truth to the v2.1.11 "INIT receipt is sufficient evidence the
   FlexNet layer is up" note. Promote so FL, the KA route-advert gate and
   the re-init guard reflect reality. Idempotent; a real later INIT still
   sets got_peer_init independently. */
/* B-3 — enter the neighbour as a direct destination (cost 1), the way
 * (X)Net does: under its link SSID up to the highest SSID its INIT
 * declares (§5.3.2). Captured 2026-10-11, IW2OHX-14's table holds
 * IR2UFV 0-8 (link SSID 0, INIT max 8) and IW2OHX 13-13 (link 13, INIT
 * max 13). (X)Net never advertises its own call to its neighbour - IR2UFV
 * received IW2OHX 13-13 and 3-3 from IW2OHX-14 but never 14-14 - so
 * this entry is the only way the neighbour reaches our other peers.
 *
 * It used to be entered at FlexNet_InitSession, before the INIT
 * arrived, as <link SSID>-<link SSID>. A neighbour that hosts more SSIDs
 * then existed twice: IR2UFV went out as 0-0 beside its own 0-8, and on
 * 2026-10-11 IW2OHX-4 held only IR2UFV (0-0) while IW2OHX-14 held 0-8
 * (research/qa_v2.6.0_2026-10-11/, B-3).
 *
 * Called once per session, when the INIT arrives or establishment is
 * inferred without it (§1.3 one-shot INIT). In the latter case the range
 * comes from an adopted entry if the previous session left one. */
static void flex_add_neighbour_entry(struct FLEXNET_SESSION * sess)
{
    int si = (int)(sess - FlexNetSessions);
    if (si < 0 || si >= g_flex_max_sessions || !sess->LINK) return;
    if (g_nbr_entered[si]) return;
    g_nbr_entered[si] = TRUE;

    char snbr[20] = {0};
    ConvFromAX25(sess->LINK->LINKCALL, (unsigned char *)snbr);
    { int sl = (int)strlen(snbr);
      while (sl > 0 && snbr[sl-1] == ' ') snbr[--sl] = '\0'; }

    char nbr_base[FLEXNET_MAX_CALLSIGN] = {0};
    int nbr_ssid = 0;
    strncpy(nbr_base, snbr, FLEXNET_MAX_CALLSIGN - 1);
    char * dash = strchr(nbr_base, '-');
    if (dash)
    {
        nbr_ssid = atoi(dash + 1);
        *dash = '\0';
    }

    int lo = nbr_ssid, hi = nbr_ssid;
    struct FLEXNET_LEARNED_STATE * nst = &FlexNetLearned[si];
    if (sess->got_peer_init)
    {
        if (sess->peer_max_ssid > nbr_ssid) hi = sess->peer_max_ssid;
    }
    else
    {
        for (int ri = 0; ri < nst->count; ri++)
        {
            const struct FLEXNET_LEARNED_ROUTE * r = &nst->routes[ri];
            if (r->is_direct_neighbour && r->ssid_lo == nbr_ssid &&
                r->ssid_hi >= nbr_ssid &&
                strncmp(r->dest_call, nbr_base, FLEXNET_MAX_CALLSIGN) == 0)
            {
                hi = r->ssid_hi;
                break;
            }
        }
    }

    struct FLEXNET_DEST_ENTRY nbr_entry;
    memset(&nbr_entry, 0, sizeof(nbr_entry));
    strncpy(nbr_entry.callsign, nbr_base, FLEXNET_MAX_CALLSIGN - 1);
    nbr_entry.ssid_lo = lo;
    nbr_entry.ssid_hi = hi;
    nbr_entry.rtt = 1;
    strncpy(nbr_entry.via_callsign, snbr, FLEXNET_MAX_CALLSIGN - 1);
    nbr_entry.port = sess->port;

    flex_dtable_merge(&nbr_entry, sess);

    /* §5.5 — flag the neighbour's own entry as a direct neighbour: the
       flag is what the 120 s keepalive walk selects on, and nothing
       ever clears it. */
    if (g_flexnet_transit_enabled)
    {
        for (int ri = 0; ri < nst->count; ri++)
        {
            if (nst->routes[ri].ssid_lo == lo &&
                nst->routes[ri].ssid_hi == hi &&
                strncmp(nst->routes[ri].dest_call, nbr_base,
                        FLEXNET_MAX_CALLSIGN) == 0)
            {
                nst->routes[ri].is_direct_neighbour = TRUE;
                break;
            }
        }
    }

    FlexNet_Info("FlexNet: added neighbor %s (%d-%d) RTT=1 "
                 "as direct destination", nbr_base, lo, hi);
}

static void flex_note_peer_established(struct FLEXNET_SESSION * sess)
{
    if (sess->got_peer_init || sess->flex_est_inferred)
        return;
    if (!flex_l2_connected(sess->LINK))
        return;
    sess->flex_est_inferred = TRUE;
    flex_add_neighbour_entry(sess);
    FlexNet_Info("FlexNet: session established via sustained peer traffic "
                 "(one-shot INIT missed — BPQ recycled the LINK mid-session); "
                 "promoting out of PENDING");
}

/* v2.2.2 — a SABM arrived for a peer BPQ has no active LINK for, i.e. the
 * peer has restarted its L2 session. PC/Flexnet does this to AXIP peers on
 * its own ~90 min cycle (RE'd 2026-05, no fix available from our side), and
 * its FlexNet state is fresh afterwards — its session-seed keepalive
 * (LT=600) follows within a second.
 *
 * Our session usually SURVIVES that cycle: BPQ keeps the same LINK pointer,
 * so FlexNet_InitSession never runs and nothing clears pcf_quiesced.
 * Observed 2026-09-22 09:28Z on IR2UFV — the peer rebuilt its table and we
 * then sent it nothing at all for the rest of the cycle, because the gate
 * was still armed from the previous '3+'. Left alone that is worse than the
 * push the gate replaced: `FL` claims 210 advertised while the peer holds
 * none.
 *
 * Releasing here is safe. The teardown only ever followed a '3+' ANSWER; a
 * post-SABM seed dump never has. In the 20.9 h baseline every session opened
 * with 1601-3259 records and not one of those openings drew a teardown.
 *
 * Clearing sent_routes re-arms the existing keepalive-gated re-seed (see
 * CE_FRAME_KEEPALIVE), which fires on the peer's next KA ~29 s later and
 * calls flex_advertise_seed_peer(). Zeroing advertised[] is what makes that
 * walk re-send the whole table instead of diffing against a view the peer
 * no longer has.
 *
 * @param peer_axcall  sender callsign, AX.25-shifted (7 bytes)
 * @param bpq_port     BPQ port the SABM arrived on
 * @note Safe to call for any SABM; does nothing unless a quiesced FlexNet
 *       session matches the callsign and port.
 */
void FlexNet_NotePeerL2Restart(unsigned char * peer_axcall, int bpq_port)
{
    if (!peer_axcall) return;

    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active || sess->port != bpq_port) continue;
        /* NOT memcmp over 7 bytes: the SSID byte carries the C/H and
           end-of-address bits, and they differ between LINKCALL (how
           peer_callsign was stored) and a frame's ORIGIN. Comparing them
           never matches -- which is exactly how the first cut of this
           hook silently did nothing at the 2026-09-22 11:08Z cycle.
           flex_l2_same_call() masks them. */
        if (!flex_l2_same_call(sess->peer_callsign, peer_axcall)) continue;
        if (!sess->pcf_quiesced) return;      /* matched, nothing to do */

        /* Decode the ORIGIN we just matched, NOT sess->LINK->LINKCALL:
           BPQ has already cleared LINKCALL by the time the SABM reaches
           us, so flex_sess_peer_call() returns an empty string here —
           observed as "released —  restarted" at the 12:41:59Z cycle. */
        char peer[20] = {0};
        ConvFromAX25((unsigned char *)peer_axcall, (unsigned char *)peer);
        { int pl = (int)strlen(peer);
          while (pl > 0 && peer[pl - 1] == ' ') peer[--pl] = '\0'; }
        sess->pcf_quiesced   = FALSE;
        sess->quiesced_since = 0;
        sess->sent_routes    = FALSE;
        flex_adv_clear(i);
        FlexNet_Log("PCF-QUIESCE: released — %s restarted its L2 session; "
                    "re-seeding on its next keepalive", peer);
        return;
    }
}

/* v2.12 — SABM collision. Stock L2 answers a SABM on a link in state 2
 * (our SABM out, no UA yet) with UA and stays in state 2: the neighbour
 * is then connected while we discard its frames until one side times out
 * (83 s after a neighbour restart, QA v2.6.0). Only a FlexNet link with
 * no circuit qualifies, i.e. one the link keeper opened: a user's own
 * downlink connect keeps stock behaviour.
 *
 * @param l2state      LINK->L2STATE when the SABM arrived
 * @param has_circuit  LINK->CIRCUITPOINTER != 0
 * @param flexnet_peer the sender is a declared FlexNet neighbour on the port
 * @return TRUE to process the SABM as a new connection (L2SABM)
 */
BOOL FlexNet_AcceptSabmCollision(int l2state, BOOL has_circuit,
                                 BOOL flexnet_peer)
{
    return l2state == 2 && !has_circuit && flexnet_peer;
}

void FlexNet_InitSession(LINKTABLE * LINK, int Port)
{
    /* Lazy first-time init. FlexNet_Init has no external caller in
       stock LinBPQ startup; we self-bootstrap on the first session
       event. By then MYCALL is set and bpq32.cfg is in our cwd, so
       flex_load_config() can find our directives. The init_done flag
       inside makes subsequent calls cheap. */
    FlexNet_Init();

    struct FLEXNET_SESSION * sess = NULL;

    /* Identity rule for multi-neighbour:
        1. Match by LINK pointer first (same neighbour, same LINK):
           refresh in place.
        2. Otherwise, match by neighbour callsign on this port. If
           found, the old L2 link dropped and reconnected with a
           fresh LINK pointer — update the slot's LINK in place so
           we don't leave an orphan session pointing at the stale
           LINK (which would show up in FL as a ghost row and skew
           cost-based attribution).
        3. Otherwise, allocate a new slot. */
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        if (FlexNetSessions[i].active && FlexNetSessions[i].LINK == LINK)
        {
            /* v2.1.15 — guard against spurious re-init when the only thing
               that changed is LINK->FlexNetLink going FALSE. Some BPQ-internal
               L2 maintenance paths clear LINKTABLE state without sending any
               U-frame on the wire, which our proactive scan would otherwise
               interpret as a need to re-handshake — re-sending INIT to the
               peer reseeds its link-cost ring (the `600 4095 …` outliers we
               observed on PC/Flexnet's L *) even though the L2 link is fine.
               If our session for this LINK is already established (i.e. we
               have received the peer's INIT), just re-promote the LINK flag
               and return. */
            LINK->FlexNetLink = TRUE;
            /* v2.1.16 — refresh stashed callsign in case BPQ remapped the
               LINKCALL underneath us (rare but harmless to refresh). */
            memcpy(FlexNetSessions[i].peer_callsign, LINK->LINKCALL, 7);

            if (flex_is_established(&FlexNetSessions[i]))
            {
                if (FLEXNET_DEBUG)
                    FlexNet_Info("FlexNet: re-promoted LINK on port %d "
                                  "(session slot %d already established, no re-init)",
                                  Port, i);
                return;
            }

            /* Session was never established (still mid-handshake) — full
               original reset-and-retransmit flow. */
            FlexNetSessions[i].sent_routes = FALSE;  /* re-advertise */
            FlexNetSessions[i].got_peer_init = FALSE;
            FlexNetSessions[i].flex_est_inferred = FALSE;
            FlexNetSessions[i].keepalive_count = 0;
            FlexNetSessions[i].session_start = time(NULL);
            FlexNetSessions[i].last_keepalive = time(NULL);

            flex_send_init(LINK, &FlexNetSessions[i]);

            unsigned char ka[FLEXNET_KEEPALIVE_LEN];
            int klen = flex_build_keepalive(ka, sizeof(ka), &FlexNetSessions[i]);
            if (klen > 0)
                flex_send_frame(LINK, FLEXNET_PID_CE, ka, klen);

            FlexNet_Info("FlexNet: session re-handshake on port %d "
                          "(same LINK, slot %d was not yet established)", Port, i);
            return;
        }
    }
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        if (FlexNetSessions[i].active && FlexNetSessions[i].port == Port &&
            FlexNetSessions[i].LINK && FlexNetSessions[i].LINK != LINK &&
            memcmp(FlexNetSessions[i].LINK->LINKCALL,
                   LINK->LINKCALL, 7) == 0)
        {
            FlexNetSessions[i].LINK->FlexNetLink = FALSE; /* old LINK demoted */
            FlexNetSessions[i].LINK = LINK;
            LINK->FlexNetLink = TRUE;
            memcpy(FlexNetSessions[i].peer_callsign, LINK->LINKCALL, 7);

            /* v2.2.0-rc7 — same guard the same-LINK path has carried
               since v2.1.15, which this path never got.

               A genuine L2 reconnect cannot arrive here: losing the link
               runs FlexNet_CloseSession (or the ghost reaper) first, so
               the slot is no longer active and we allocate a fresh one
               below. Reaching this point with an ESTABLISHED session
               therefore means only the LINKTABLE pointer moved —
               BPQ recycled the peer into a different LINKS[] slot while
               the L2 session stayed up. The proactive init scan then
               sees L2STATE==5 with FlexNetLink cleared and calls us.

               Resetting the session here is actively harmful: it
               re-sends INIT on a healthy link, which reseeds the peer's
               link-cost ring with a `600` outlier (PC/Flexnet's `L *`
               showed `600 4095 1` for us against `1 1 1 …` for its (X)Net
               peers), and it restarts session_start so the link looks
               like it flapped. Measured on IW2OHX-14, 2026-09-19: two
               unsolicited INITs on a link with no DISC, DM or SABM
               anywhere in the capture, resetting a 40-minute session.

               Migrate the pointer and keep the session. */
            if (flex_is_established(&FlexNetSessions[i]))
            {
                unsigned char mcall[20] = {0};
                ConvFromAX25(LINK->LINKCALL, mcall);
                { int sl = (int)strlen((char *)mcall);
                  while (sl > 0 && mcall[sl-1] == ' ') mcall[--sl] = '\0'; }
                FlexNet_Info("FlexNet: LINK migrated for %s on port %d "
                             "(slot %d still established — no re-init)",
                             (char *)mcall, Port, i);
                return;
            }

            FlexNetSessions[i].sent_routes = FALSE;
            FlexNetSessions[i].got_peer_init = FALSE;
            FlexNetSessions[i].flex_est_inferred = FALSE;
            FlexNetSessions[i].keepalive_count = 0;
            FlexNetSessions[i].session_start = time(NULL);
            FlexNetSessions[i].last_keepalive = time(NULL);

            flex_send_init(LINK, &FlexNetSessions[i]);

            unsigned char ka[FLEXNET_KEEPALIVE_LEN];
            int klen = flex_build_keepalive(ka, sizeof(ka), &FlexNetSessions[i]);
            if (klen > 0)
                flex_send_frame(LINK, FLEXNET_PID_CE, ka, klen);

            FlexNet_Info("FlexNet: session reconnected on port %d "
                          "(new LINK for same callsign, slot %d updated)",
                          Port, i);
            return;
        }
    }

    /* Find a free slot */
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        if (!FlexNetSessions[i].active)
        {
            sess = &FlexNetSessions[i];
            break;
        }
    }
    if (!sess)
    {
        FlexNet_Info("FlexNet: no free session slot for port %d", Port);
        return;
    }

    memset(sess, 0, sizeof(*sess));
    g_ka_echo_at[sess - FlexNetSessions] = 0;
    /* Clear the parallel v2.2 tables for this slot too. The session
       reaper can free a slot without going through
       FlexNet_CloseSession, and a new peer inheriting the previous
       occupant's advertised[] would be told nothing — we'd believe it
       already knew routes it has never heard. */
    {
        int fresh_idx = (int)(sess - FlexNetSessions);
        char new_call[20] = {0};
        ConvFromAX25((unsigned char *)LINK->LINKCALL,
                     (unsigned char *)new_call);
        { int sl = (int)strlen(new_call);
          while (sl > 0 && new_call[sl-1] == ' ') new_call[--sl] = '\0'; }

        /* advertised[] is always cleared — see flex_learned_adopt() for
           why that asymmetry is deliberate. */
        flex_adv_clear(fresh_idx);

        if (!flex_learned_adopt(fresh_idx, new_call))
            flex_learned_clear(fresh_idx);

        strncpy(FlexNetLearned[fresh_idx].peer_call, new_call,
                sizeof(FlexNetLearned[0].peer_call) - 1);
        FlexNetLearned[fresh_idx].peer_call[
            sizeof(FlexNetLearned[0].peer_call) - 1] = '\0';
        FlexNetLearned[fresh_idx].died_at = 0;
    }
    sess->LINK = LINK;
    sess->port = Port;
    sess->active = TRUE;
    sess->our_link_time = 2;  /* 200ms — typical AXUDP */
    {
        /* v2.4 — before the neighbour's own entry is merged below, so
           a '+' link's neighbour is penalised from its first sighting. */
        int lopts = FlexNet_PeerLinkOpts(LINK->LINKCALL, Port);
        g_link_opts[sess - FlexNetSessions] = (lopts < 0) ? 0 : lopts;
    }
    sess->session_start = time(NULL);
    g_reap_bad_since[sess - FlexNetSessions] = 0;
    g_sess_started++;
    {
        char spe[20] = {0};
        ConvFromAX25(LINK->LINKCALL, (unsigned char *)spe);
        int sl = (int)strlen(spe);
        while (sl > 0 && spe[sl - 1] == ' ') spe[--sl] = '\0';
        flex_sess_event(spe, "session started");
        if (flex_stat_link_event(g_stat_nbrs, FLEX_STAT_NBRS, spe, TRUE,
                                 time(NULL)))
            flex_rlog_link(spe, FLEV_LINK_UP);
    }
    memcpy(sess->peer_callsign, LINK->LINKCALL, 7);

    if (FlexNetSessionCount < g_flex_max_sessions)
        FlexNetSessionCount++;

    LINK->FlexNetLink = TRUE;

    int init_max = flex_send_init(LINK, sess);

    /* Send keepalive to kick-start the exchange. sess is fresh — no
       peer KA observed yet, so flex_build_keepalive falls back to the
       (X)Net 241-B default. The first KA we get back from the peer
       reshapes us. */
    unsigned char ka[FLEXNET_KEEPALIVE_LEN];
    int klen = flex_build_keepalive(ka, sizeof(ka), sess);
    if (klen > 0)
        flex_send_frame(LINK, FLEXNET_PID_CE, ka, klen);

    sess->last_keepalive = time(NULL);

    /* Decode neighbor callsign + SSID */
    char snbr[20] = {0};
    ConvFromAX25(LINK->LINKCALL, snbr);
    { int sl = strlen(snbr); while (sl > 0 && snbr[sl-1] == ' ') snbr[--sl] = '\0'; }

    /* The neighbour's own D-table entry waits for the session to be
       established - its INIT carries the SSID range it hosts. See
       flex_add_neighbour_entry() (B-3). */
    g_nbr_entered[sess - FlexNetSessions] = FALSE;
    g_reset_tx[sess - FlexNetSessions]    = 0;

    FlexNet_Info("FlexNet: session started on port %d with %s "
                  "(sent init max_ssid=%d + keepalive)", Port, snbr, init_max);
}

void FlexNet_CloseSession(LINKTABLE * LINK)
{
    struct FLEXNET_SESSION * sess = flex_find_session(LINK);
    if (!sess) return;

    int dead_idx = (int)(sess - FlexNetSessions);
    g_sess_closed++;
    {
        char cpe[20] = {0};
        ConvFromAX25(LINK->LINKCALL, (unsigned char *)cpe);
        int sl = (int)strlen(cpe);
        while (sl > 0 && cpe[sl - 1] == ' ') cpe[--sl] = '\0';
        flex_sess_event(cpe, "closed by L2");
        if (flex_stat_link_event(g_stat_nbrs, FLEX_STAT_NBRS, cpe, FALSE,
                                 time(NULL)))
            flex_rlog_link(cpe, FLEV_LINK_DOWN);
    }

    /* Invalidate only what we reached THROUGH THIS SESSION.
     *
     * This used to match on `port`, and every FlexNet peer of this node
     * lives on the same AXIP port — so one peer's DISC marked every
     * destination from every peer unreachable. With 3 peers and ~198
     * destinations, a single -12 link cycle withdrew -14's entire table
     * and then re-advertised it on recovery. 63 inbound DISC frames
     * landed in the 12 hours of 2026-09-17/18, against 16897
     * advertisements fired and a PCF queue that was non-empty in 4165
     * of 4165 bucket ticks. See
     * research/path_query_2026-09-18/LINK_INSTABILITY.md.
     *
     * via_session_idx is the right key and the ghost reaper already
     * used it; only this path did not. */
    int removed = 0;
    for (int i = 0; i < FlexNetDestCount; i++)
        if (FlexNetDests[i].via_session_idx == dead_idx)
            removed++;

    /* Stamp the learned table so a quick reconnect can adopt it and a
       long absence cannot. */
    FlexNetLearned[dead_idx].died_at = time(NULL);

    /* Deactivate BEFORE the poison walk: flex_expected_rtt only counts
       active sessions as sources, so this is what makes the walk below
       see the network as it is now rather than as it was. */
    sess->active = FALSE;
    sess->LINK = NULL;
    LINK->FlexNetLink = FALSE;

    /* B-2 — fail over to another neighbour where one offers the route,
       infinity where none does. After the deactivation above, so the
       dead session is not a candidate. */
    flex_dest_reelect_via(dead_idx);

    /* §5.7 poison-reverse — see flex_advertise_poison_session(). */
    {
        char dead_call[20] = {0};
        ConvFromAX25((unsigned char *)LINK->LINKCALL,
                     (unsigned char *)dead_call);
        { int dl = (int)strlen(dead_call);
          while (dl > 0 && dead_call[dl-1] == ' ') dead_call[--dl] = '\0'; }
        flex_advertise_poison_session(dead_idx, dead_call);
    }

    char cnbr[20] = {0};
    ConvFromAX25(LINK->LINKCALL, cnbr);
    { int sl = strlen(cnbr); while (sl > 0 && cnbr[sl-1] == ' ') cnbr[--sl] = '\0'; }
    FlexNet_Info("FlexNet: session with %s closed, "
                "%d routes re-chosen", cnbr, removed);
}

/* ── CE Frame Processing ─────────────────────────────────────────────── */

void FlexNet_ProcessCE(LINKTABLE * LINK, struct DATAMESSAGE * Buffer)
{
    unsigned char * data = &Buffer->PID;  /* PID byte + payload */
    int len = Buffer->LENGTH - MSGHDDRLEN;

    if (len < 2) return;

    /* Skip PID byte — we already know it's CE */
    data++;
    len--;

    /* Decode neighbor callsign for logging */
    char nbr[20] = {0};
    ConvFromAX25(LINK->LINKCALL, nbr);
    { int sl = strlen(nbr); while (sl > 0 && nbr[sl-1] == ' ') nbr[--sl] = '\0'; }

    struct FLEXNET_SESSION * sess = flex_find_session(LINK);
    if (!sess)
    {
        /* Incoming FlexNet frame on a non-session link — auto-create */
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet CE: new session auto-created for %s", nbr);
        FlexNet_InitSession(LINK, LINK->LINKPORT->PORTNUMBER);
        sess = flex_find_session(LINK);
        if (!sess) return;
    }

    int frame_type = flex_parse_ce_frame(data, len);

    /* Log every CE frame with type name */
    static const char * ce_names[] = {
        "???", "KEEPALIVE", "STATUS+", "STATUS-", "STATUS_10",
        "COMPACT", "LINK_TIME", "TOKEN", "PATH_REQ", "INIT",
        "PATH_REP", "STATUS_1x"
    };
    const char * tname = (frame_type >= 1 && frame_type <= 11)
                         ? ce_names[frame_type] : "UNKNOWN";
    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet CE: %s from %s (len=%d)", tname, nbr, len);

    switch (frame_type)
    {
    case CE_FRAME_INIT:
    {
        /* Init handshake: byte 1 = 0x30 + max_ssid */
        int upper_ssid = (len >= 2) ? (int)(data[1]) - FLEXNET_SSID_BASE : 15;
        if (upper_ssid < 0)  upper_ssid = 0;
        if (upper_ssid > 15) upper_ssid = 15;
        /* Before got_peer_init flips: "established" must mean before THIS INIT. */
        BOOL reinit = flex_reinit_answer(flex_is_established(sess),
                                         sess->last_init_tx, time(NULL));
        /* v2.12 — a LinBPQ neighbour answers our FLRESET with its own
           init (§5.3.7). Never answer that back: the 60 s guard covers a
           fast link, not an RF one slower than that. */
        int sidx = (int)(sess - FlexNetSessions);
        if (flex_reset_state(g_reset_tx[sidx], time(NULL)) ==
            FLEX_RESET_WAITING)
        {
            reinit = FALSE;
            g_reset_tx[sidx] = 0;
            flex_sess_event(nbr, "routing reset answered");
            FlexNet_Log("FLRESET: %s answered the routing reset", nbr);
        }
        sess->got_peer_init = TRUE;
        sess->peer_max_ssid = upper_ssid;
        flex_add_neighbour_entry(sess);
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: init from %s max_ssid=%d, "
                    "replying max_ssid=15", nbr, upper_ssid);

        /* v2.1.11: infer peer KA flavor from INIT length and re-send a
           shape-correct KA when the inferred flavor is PC/Flexnet.
           Background: flex_session_start fires our INIT + KA together,
           before any peer-originated frame arrives — at that moment
           peer_ka_term is 0 so flex_build_keepalive falls back to the
           (X)Net shape (241 B no CR). PCF silently discards that, can
           never derive a valid link-time sample, and its smoothed cost
           stays saturated at 4095 (observed on the IR2UFV ↔ IW2OHX-12
           link, 2026-05-27 wire study).
           PCF's INIT is 6 bytes (`0<ssid>  !\r`); ours and (X)Net's are
           5 bytes (`0<ssid>%!\r`). Use that to seed peer_ka_len /
           peer_ka_term now; once the real KA arrives, line ~1112's
           store wins. The corrective KA below covers the gap. */
        if (sess->peer_ka_len == 0)
        {
            if (len >= 6)
            {
                sess->peer_ka_len  = 201;
                sess->peer_ka_term = '\r';

                /* PCF flavour — re-send KA in PCF shape now that we
                   know the peer can't accept the (X)Net-shape one our
                   flex_session_start emitted. */
                unsigned char ka[FLEXNET_KEEPALIVE_LEN];
                int klen = flex_build_keepalive(ka, sizeof(ka), sess);
                if (klen > 0)
                    flex_send_frame(LINK, FLEXNET_PID_CE, ka, klen);
            }
            else
            {
                sess->peer_ka_len  = FLEXNET_KEEPALIVE_LEN;  /* 241 */
                sess->peer_ka_term = ' ';
            }
        }

        /* v2.1.11: emit our routes once peer has INIT'd, not only on
           first peer KA. PC/Flexnet peers don't reliably send their own
           KAs after the SABM/UA handshake — observed on IW2OHX-12 where
           the KA-gated trigger at case CE_FRAME_KEEPALIVE never fired,
           leaving IR2UFV's routes silent and PCF reaching us only via
           transit (link cost saturated to 4095 on the direct port).
           INIT receipt is sufficient evidence the FlexNet layer is up;
           the records-per-emit cap above keeps the burst safe. */
        if (reinit)
        {
            int idx = (int)(sess - FlexNetSessions);
            flex_send_init(LINK, sess);
            unsigned char ka[FLEXNET_KEEPALIVE_LEN];
            int klen = flex_build_keepalive(ka, sizeof(ka), sess);
            if (klen > 0)
                flex_send_frame(LINK, FLEXNET_PID_CE, ka, klen);
            sess->last_keepalive = time(NULL);
            /* The peer's view of our table restarted with it. Zeroing
               advertised[] makes the seed below re-send the whole table
               instead of diffing against what the peer no longer has. */
            sess->sent_routes    = FALSE;
            sess->pcf_quiesced   = FALSE;
            sess->quiesced_since = 0;
            flex_adv_clear(idx);
            flex_sess_event(nbr, "peer re-INIT answered");
            FlexNet_Log("REINIT: %s re-INIT on an established session — "
                        "answered INIT + KA, re-seeding routes", nbr);
        }
        if (!sess->sent_routes)
        {
            flex_send_own_routes(LINK, FALSE);
            sess->sent_routes = TRUE;
            flex_advertise_seed_peer((int)(sess - FlexNetSessions));
        }
        break;
    }

    case CE_FRAME_KEEPALIVE:
    {
        sess->keepalive_count++;
        flex_note_peer_established(sess);  /* v2.1.39 */
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: keepalive #%d from %s, "
                    "echoing + sending LT=%d",
                    sess->keepalive_count, nbr, sess->our_link_time);

        /* Capture peer's KA shape so the echo below mirrors it. PC/Flexnet
           sends 201 B with a CR terminator; (X)Net sends 241 B with a
           trailing space. */
        if (len >= 2 && len <= FLEXNET_KEEPALIVE_LEN)
        {
            sess->peer_ka_len  = len;
            sess->peer_ka_term = data[len - 1];
        }

        /* v2.10.1 — decided before the echo and the type-1 below, so a
           slow poller's poll is answered by this keepalive's own reply. */
        {
            time_t ka_now = time(NULL);
            sess->peer_polls_slow = flex_ka_gap_is_slow(sess->peer_ka_term,
                                                        sess->peer_ka_rx_at,
                                                        ka_now);
            sess->peer_ka_rx_at = ka_now;
        }

        /* v2.1.13 — echo KA + send LT for ALL peer flavors. flexnetd's
           own poll_cycle.c:744-782 (the source-of-truth flexnetd that
           runs on IW2OHX-4 and gets correctly probed by PCF) does
           exactly this: echo `send_ce_keepalive(fd)` unconditionally,
           then conditionally send a rate-limited LT. v2.1.12's
           "PCF → `10\r` only" branch was based on misreading -14
           (xnet) which uses a different reply style; flexnetd's
           KA-echo pattern is what PCF's state machine actually
           classifies as "probable". The LT rate-limit gate now lives
           inside flex_send_link_time itself (see that function's
           v2.1.13 comment block for the PCF link.ts math). */
        /* v2.5 — PC/Flexnet is exempt: its cost probe is timed against
           our echo (v2.1.28), and it never echoes one back. */
        if (flex_ka_should_echo((int)(sess - FlexNetSessions),
                                flex_peer_is_pcf(sess), time(NULL)))
        {
            unsigned char ka[FLEXNET_KEEPALIVE_LEN];
            int klen = flex_build_keepalive(ka, sizeof(ka), sess);
            if (klen > 0)
                flex_send_frame(LINK, FLEXNET_PID_CE, ka, klen);
        }
        else if (FLEXNET_DEBUG)
            FlexNet_Info("FlexNet: keepalive from %s within %d s of our "
                         "last echo - not echoed", nbr, FLEXNET_KA_ECHO_GAP);

        /* Send link time on every keepalive cycle (rate-limited
           inside flex_send_link_time per peer flavor). */
        flex_send_link_time(LINK, sess);

        /* Advertise our routes after first keepalive + init */
        if (!sess->sent_routes && flex_is_established(sess))
        {
            if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: first keepalive after init — "
                        "sending our routes");
            flex_send_own_routes(LINK, FALSE);
            sess->sent_routes = TRUE;
            flex_advertise_seed_peer((int)(sess - FlexNetSessions));
        }

        sess->last_keepalive = time(NULL);
        break;
    }

    case CE_FRAME_LINK_TIME:
    {
        flex_note_peer_established(sess);  /* v2.1.39 */

        /* Fold this LT (peer's reply to our previous LT) into the IIR
           before doing anything else — the reply we send below re-arms
           the pending stamp. */
        flex_link_time_sample(sess);

        /* Parse link time value: skip '1' prefix */
        char tbuf[16] = {0};
        int ti = 0;
        for (int i = 1; i < len && i < 15; i++)
        {
            if (isdigit(data[i]))
                tbuf[ti++] = (char)data[i];
            else
                break;
        }
        if (ti > 0)
        {
            sess->peer_link_time = atol(tbuf);
            sess->peer_lt_count++;
            if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: link time from %s: %ldms "
                        "(ours: %dms)", nbr,
                        sess->peer_link_time, sess->our_link_time);
        }

        /* Reply with our link time (stamps lt_tx_tick). */
        flex_send_link_time(LINK, sess);
        break;
    }

    case CE_FRAME_TOKEN:
    {
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: token exchange with %s", nbr);
        /* Echo token back */
        flex_send_frame(LINK, FLEXNET_PID_CE, data, len);
        break;
    }

    case CE_FRAME_STATUS_POS:
    {
        /* '3+' = REQUEST token from peer: "give me your current view"
           (skill §1.6). Our own record goes out at once, then §5.6
           walks everything learned from the OTHER sessions through the
           decision rule and the token bucket meters it onto the wire.
           This is deliberately NOT a force-send-everything: jitter
           suppression still applies, so a peer whose view is already
           current gets just the trailing '3-'. That token is deferred
           until the queue drains, which is why the '3-' is not emitted
           inline here. */
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: route request (3+) from %s", nbr);
        flex_rlog_link(nbr, FLEV_TABLE_REQ);
        flex_note_peer_established(sess);  /* v2.1.39 */
        {
            int req_idx = (int)(sess - FlexNetSessions);
            BOOL walk = (g_flexnet_transit_enabled &&
                         req_idx >= 0 && req_idx < g_flex_max_sessions);
            /* v2.2.2 — the request re-opens the window this peer closed
               when we answered its previous '3+'. Everything below is
               solicited, so it must not be gated. */
            if (sess->pcf_quiesced)
            {
                sess->pcf_quiesced   = FALSE;
                sess->quiesced_since = 0;
                FlexNet_Log("PCF-QUIESCE: released by 3+ from %s", nbr);
            }
            flex_send_own_routes(LINK, walk);
            if (walk)
            {
                int walked = 0, queued = 0;
                /* force=TRUE: a '3+' is an explicit request for the
                   WHOLE table, so the change-detection threshold must
                   not filter it. That threshold exists to keep
                   UNSOLICITED advertisements off the wire; applying it
                   here answered "send me everything" with only the
                   destinations whose cost happened to have moved.
                   Measured 2026-09-20 on IR2UFV -> IW2OHX-12: 8 of 8
                   '3+' requests were answered with 3-72 records out of
                   204, each followed by a '3-' end-of-batch, and PC/
                   Flexnet tore the link down 7-77 s later — all 8
                   independent teardowns in 8.6 h, and no teardown
                   without a preceding '3+'. force does not bypass the
                   poison hold-down or split-horizon, only the
                   threshold. */
                flex_advertise_walk_for_peer(req_idx, FALSE, TRUE,
                                             &walked, &queued);
                if (FLEXNET_DEBUG)
                    FlexNet_Trace("FlexNet: 3PLUS-WALK from=%s entries=%d "
                                 "queued=%d", nbr, walked, queued);
                FlexNetAdvertised[req_idx].eob_pending = TRUE;
                flex_advertise_drain(req_idx);
            }
        }
        sess->sent_routes = TRUE;
        break;
    }

    case CE_FRAME_STATUS_NEG:
        /* '3-' = release token — end of batch */
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: route release (3-) from %s", nbr);
        break;

    case CE_FRAME_STATUS_10:
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: status 10 from %s", nbr);
        break;

    case CE_FRAME_STATUS_1N:
        /* "1n\r" status sibling (n=1..9). Semantic undocumented;
           treated as benign. Log the digit so we can inventory which
           variants peers actually send without filling the log with
           the verbose CE-UNKNOWN hex+ASCII dump. */
        FlexNet_Log("CE-STATUS-1n: from=%s digit=%c", nbr, data[1]);
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: status 1%c from %s",
                    data[1], nbr);
        break;

    case CE_FRAME_COMPACT:
    {
        flex_note_peer_established(sess);  /* v2.1.39 */

        /* Multi-entry compact routing records */
        struct FLEXNET_DEST_ENTRY entries[64];
        int n = flex_parse_compact_records(data, len, entries, 64);
        int new_cnt = 0, upd_cnt = 0, skip_cnt = 0;
        for (int i = 0; i < n; i++)
        {
            int rc = flex_dtable_merge(&entries[i], sess);
            int is_zero = (entries[i].rtt == 0 && !entries[i].is_infinity);
            if (rc == 1)            new_cnt++;
            else if (rc == 2)       upd_cnt++;
            else if (is_zero)       skip_cnt++;

            /* Log each route entry */
            const char * tag;
            if (is_zero)
                tag = rc ? "lost (cost 0)" : "skip (cost 0, unknown)";
            else if (entries[i].rtt >= FLEXNET_RTT_INFINITY)
                tag = "withdrawn";
            else if (rc == 1)
                tag = "new";
            else if (rc == 2)
                tag = "updated";
            else
                tag = "skip (other)";
            if (FLEXNET_DEBUG) FlexNet_Info("FlexNet:   route: %s (%d-%d) RTT=%d [%s]",
                        entries[i].callsign,
                        entries[i].ssid_lo, entries[i].ssid_hi,
                        entries[i].rtt, tag);
        }
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: compact batch — %d entries "
                    "(%d new, %d updated, %d skipped), total=%d",
                    n, new_cnt, upd_cnt, skip_cnt, FlexNetDestCount);
        FlexNet_Log("CE-COMPACT-BATCH: from=%s entries=%d new=%d updated=%d "
                    "skipped=%d total=%d", nbr, n, new_cnt, upd_cnt,
                    skip_cnt, FlexNetDestCount);
        break;
    }

    case CE_FRAME_PATH_REQ:
        flex_handle_path_req(LINK, sess, data, len);
        break;

    case CE_FRAME_PATH_REP:
        flex_handle_path_rep(LINK, sess, data, len);
        break;

    default:
    {
        /* v1.9.5+ investigation: dump unknown CE frames into the log
         * file (not just console) so we can identify what peers send
         * that our parser doesn't classify. Print up to 32 bytes of
         * hex + ASCII preview of the payload (after the PID byte). */
        char hex[3*32 + 1]   = {0};
        char ascii[32 + 1]   = {0};
        int dump_n = len > 32 ? 32 : len;
        for (int i = 0; i < dump_n; i++)
        {
            snprintf(&hex[i*3], 4, "%02X ", data[i]);
            ascii[i] = (data[i] >= 0x20 && data[i] < 0x7F)
                       ? (char)data[i] : '.';
        }
        FlexNet_Log("CE-UNKNOWN: from=%s byte0=0x%02X len=%d  hex=[%s] ascii=[%s]",
                    nbr, data[0], len, hex, ascii);
        flex_parse_note(&g_parse_stats, FLEX_PARSE_UNKNOWN, nbr, "CE",
                        data, len, time(NULL));
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet CE: unknown frame type from %s "
                    "(byte0=0x%02X, len=%d)", nbr, data[0], len);
        break;
    }
    }

    ReleaseBuffer(Buffer);
}

/* ── CF Frame Processing (L3RTT) ─────────────────────────────────────── */
/*
 * Returns 1 if the frame was an L3RTT probe/reply that we handled (caller
 * must NOT re-process it), 0 if the frame is NOT L3RTT and the caller
 * should fall through to the normal NetROM L3/L4 dispatch. v1.9.5: this
 * is the fix for "C <flexnet-neighbour> returns 0 bytes" — NetROM L4 also
 * uses pid=CF, so unconditionally swallowing every CF frame on a FlexNet
 * link drops CACK/INFO during a user-originated connect.
 */
int FlexNet_ProcessCF(LINKTABLE * LINK, struct DATAMESSAGE * Buffer)
{
    {
        char entry_call[20] = {0};
        ConvFromAX25((char *)LINK->LINKCALL, entry_call);
        FlexNet_Log("CF-ENTRY: from=%s LINK=%p Buffer->LENGTH=%d",
                    entry_call, (void *)LINK, Buffer->LENGTH);
    }

    unsigned char * data = &Buffer->PID;
    int len = Buffer->LENGTH - MSGHDDRLEN;

    /* Too short to be anything useful — drop. */
    if (len < 2) { ReleaseBuffer(Buffer); return 1; }

    /* Skip PID byte */
    data++;
    len--;

    /* Decode neighbor for logging */
    char nbr[20] = {0};
    ConvFromAX25(LINK->LINKCALL, nbr);
    { int sl = strlen(nbr); while (sl > 0 && nbr[sl-1] == ' ') nbr[--sl] = '\0'; }

    /* Show first bytes of CF payload */
    char preview[48] = {0};
    int plen = len > 40 ? 40 : len;
    for (int i = 0; i < plen; i++)
        preview[i] = (data[i] >= 0x20 && data[i] < 0x7F) ? data[i] : '.';
    preview[plen] = '\0';
    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet CF: from %s len=%d [%s]", nbr, len, preview);

    /* Check for the L3RTT tag anywhere in the payload. xnet wraps L3RTT
     * probes in a NetRom L3 packet (~15-byte header before the "L3RTT:"
     * text), so a strict offset-0 memcmp would miss every wrapped frame.
     * The downstream parser already uses search-style scanning, so passing
     * the full buffer (header + payload) is harmless for parse correctness. */
    if (flex_find_l3rtt_tag(data, len) != NULL)
    {
        /* Check if this is a reply to one of our pending probes */
        int handled = flex_check_probe_reply(data, len, LINK);

        if (handled)
        {
            if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: L3RTT reply matched our probe");
            FlexNet_Log("L3RTT-RX: %s reply matched our pending probe", nbr);
        }
        else
        {
            /* v1.3: incoming probe — build a real reply with our own
             * c3/c4 ticks instead of echoing the peer's bytes. Sets
             * c3=0/c4=0 when we have zero reachable routes so peers
             * detect our link-down state and stop routing through us.
             *
             * Option B (post-capture 2026-05-10): xnet binds replies to
             * its pending-probe table via the NetRom L3 envelope's IN/ID
             * fields. A bare L3RTT payload is parsed but never bound, so
             * the F-row rtt freezes and the Q-row queue grows. When the
             * incoming probe arrives wrapped in an L3 INFO frame, mirror
             * the envelope on TX with IN/ID echoed; otherwise fall back
             * to the bare payload (preserves behaviour with non-xnet
             * peers that send raw L3RTT). */
            uint32_t peer_c1, peer_c2, peer_c3, peer_c4;
            if (flex_parse_l3rtt_counters(data, len,
                                          &peer_c1, &peer_c2,
                                          &peer_c3, &peer_c4) == 0)
            {
                uint32_t recv_tick = flex_get_ticks_10ms();
                int reachable      = flex_count_reachable();
                uint32_t reply_c3  = (reachable > 0) ? recv_tick : 0;
                uint32_t reply_c4  = (reachable > 0) ? flex_get_ticks_10ms() : 0;

                unsigned char l3rtt[256];
                int plen = flex_build_l3rtt(l3rtt, sizeof(l3rtt),
                                            peer_c1, peer_c2,
                                            reply_c3, reply_c4,
                                            MYALIASTEXT,
                                            (uint32_t)FlexNetDestCount);

                /* Detect whether the incoming probe arrived L3-wrapped.
                 * flexl3_is_connection_frame is misleadingly named — it
                 * really tests "does the buffer start with a valid AX.25
                 * callsign byte and have ≥ FLEXL3_MIN_LEN bytes", which
                 * is exactly the guard we need before flexl3_parse runs.
                 * Without this guard, a raw L3RTT frame can yield a false
                 * positive opcode if its byte[19] happens to land on
                 * ASCII '1'..'6' (≈10% chance per probe). */
                int have_l3 = 0;
                struct FLEXL3_HEADER in_hdr;
                if (flexl3_is_connection_frame((unsigned char *)data, len)
                    && flexl3_parse((unsigned char *)data, len, &in_hdr) == 0
                    && in_hdr.opcode == FLEXL3_INFO)
                {
                    have_l3 = 1;
                }

                unsigned char frame[FLEXL3_MAX_FRAME];
                int flen = -1;
                if (plen > 0)
                {
                    if (have_l3)
                    {
                        /* L3 envelope for the reply:
                         *
                         *   dest  ← peer's call (unicast back to the originator)
                         *   src   ← MYCALL (our node identity)
                         *   ttl   ← echo incoming TTL — the low TTL (~2) is
                         *           xnet's L3RTT class marker. Mirroring is
                         *           the only way the reply gets routed to
                         *           xnet's L3RTT handler instead of being
                         *           treated as a generic INFO frame.
                         *   IN/ID ← echo — xnet's pending-probe table is
                         *           keyed on these (load-bearing).
                         *
                         * NEVER set dest to the incoming "L3RTT" pseudo-
                         * callsign: that pseudo is a multicast group, and
                         * xnet's L3 forwarder re-broadcasts it to every
                         * L3RTT subscriber including the originator,
                         * producing a forwarding loop that only ends when
                         * TTL hits 0. Confirmed on iw2ohx-gw 2026-05-10
                         * with v1.3.2 (now reverted).
                         */
                        flen = flexl3_build_info(frame, sizeof(frame),
                            in_hdr.source,                   /* dest = peer call (unicast) */
                            (unsigned char *)MYCALL,         /* source = our node call */
                            in_hdr.ttl,                      /* TTL echo — L3RTT class marker */
                            in_hdr.circuit_index,            /* IN echo — load-bearing */
                            in_hdr.circuit_id,               /* ID echo — load-bearing */
                            0, 0,                            /* connectionless — no S/R */
                            l3rtt, plen);
                    }
                    else
                    {
                        if ((size_t)plen <= sizeof(frame))
                        {
                            memcpy(frame, l3rtt, (size_t)plen);
                            flen = plen;
                        }
                    }
                }

                if (flen > 0)
                {
                    if (FLEXNET_DEBUG)
                        FlexNet_Info("FlexNet: L3RTT reply -> %s "
                                      "c1=%u c2=%u c3=%u c4=%u reachable=%d wrap=%s",
                                      nbr,
                                      (unsigned int)peer_c1, (unsigned int)peer_c2,
                                      (unsigned int)reply_c3, (unsigned int)reply_c4,
                                      reachable, have_l3 ? "L3-INFO" : "bare");
                    FlexNet_Log("L3RTT-TX: -> %s peer_c1=%u peer_c2=%u "
                                "our_c3=%u our_c4=%u reachable=%d alias=%-6.6s "
                                "version=%s wrap=%s IN=%d ID=%d",
                                nbr,
                                (unsigned int)peer_c1, (unsigned int)peer_c2,
                                (unsigned int)reply_c3, (unsigned int)reply_c4,
                                reachable,
                                MYALIASTEXT,
                                FLEXNET_VERSION_PROTO,
                                have_l3 ? "L3-INFO" : "bare",
                                have_l3 ? in_hdr.circuit_index : -1,
                                have_l3 ? in_hdr.circuit_id    : -1);
                    flex_send_frame(LINK, FLEXNET_PID_CF, frame, flen);
                }
                else
                {
                    if (FLEXNET_DEBUG)
                        FlexNet_Info("FlexNet: L3RTT build failed — dropping");
                    FlexNet_Log("L3RTT-DROP: build failed (plen=%d flen=%d wrap=%s) -> %s",
                                plen, flen, have_l3 ? "L3-INFO" : "bare", nbr);
                }
            }
            else
            {
                if (FLEXNET_DEBUG)
                    FlexNet_Info("FlexNet: L3RTT parse failed from %s (len=%d) — dropping",
                                  nbr, len);
                FlexNet_Log("L3RTT-DROP: parse failed from %s (len=%d)", nbr, len);
                flex_parse_note(&g_parse_stats, FLEX_PARSE_MALFORMED, nbr,
                                "L3RTT", data, len, time(NULL));
            }
        }
        /* L3RTT path consumed the frame either way. */
        ReleaseBuffer(Buffer);
        return 1;
    }

    /* v2.2 RFC §6 — TRANSIT FORWARDING.
       The frame is NOT L3RTT but might be a NetROM L4 envelope
       (CREQ/CACK/IACK/INFO/DREQ/DACK) addressed to a callsign we
       know via a FlexNet downstream neighbour. If so, forward at L2
       to that neighbour with TTL-1, rewriting only the L2 src/dst
       (the L4 envelope stays verbatim per skill §3 and Phase 3
       observations). If the destination is local (MYCALL) or we
       don't know a transit route, return 0 — the existing NetROM
       L3/L4 dispatcher handles local delivery and same-stack
       routing as before. */
    if (g_flexnet_transit_enabled && len >= 20)
    {
        const unsigned char * l3_dst = &data[7];   /* skill §2.3 */

        /* Local-callsign check: compare base 6 bytes of L3DST with
           MYCALL base. If equal, this frame is FOR US — let normal
           NetROM L3/L4 dispatch handle it. (We don't iterate the
           APPLICATION call table here — those are LOCAL bound and
           would also pass through the existing dispatcher; the
           transit hook only fires when the destination is provably
           not us.) */
        int dst_is_local = (memcmp(l3_dst, MYCALL, 6) == 0);

        if (!dst_is_local)
        {
            /* Decode l3_dst to an ASCII call so we can look it up in
               our FlexNet D-table (which is keyed on ASCII strings). */
            char dst_str[20] = {0};
            ConvFromAX25((char *)l3_dst, dst_str);
            { int sl = (int)strlen(dst_str);
              while (sl > 0 && dst_str[sl-1] == ' ')
                  dst_str[--sl] = '\0'; }

            /* Identify the arrival session so split-horizon excludes
               sending the frame back the way it came. */
            int arrival_sess_idx = -1;
            for (int si = 0; si < g_flex_max_sessions; si++)
            {
                if (FlexNetSessions[si].active &&
                    FlexNetSessions[si].LINK == LINK)
                {
                    arrival_sess_idx = si;
                    break;
                }
            }

            /* Search FlexNetDests for a matching callsign whose
               via_session_idx is a DIFFERENT session from where the
               frame arrived. Match on base callsign + SSID-in-range. */
            int via_sess_idx = -1;
            for (int di = 0; di < FlexNetDestCount; di++)
            {
                struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[di];
                if (d->rtt >= FLEXNET_RTT_INFINITY) continue;
                if (d->via_session_idx < 0) continue;
                if (d->via_session_idx == arrival_sess_idx) continue;
                if (strcasecmp(d->callsign, dst_str) != 0)
                {
                    /* Try matching against base callsign (no SSID
                       in dst_str if it came in plain). */
                    char base[20]; strncpy(base, dst_str, sizeof(base)-1);
                    char * dash = strchr(base, '-');
                    int dst_ssid = -1;
                    if (dash) { dst_ssid = atoi(dash+1); *dash = '\0'; }
                    if (strcasecmp(d->callsign, base) != 0) continue;
                    if (dst_ssid >= 0 &&
                        (dst_ssid < d->ssid_lo || dst_ssid > d->ssid_hi))
                        continue;
                }
                via_sess_idx = d->via_session_idx;
                break;
            }

            if (via_sess_idx >= 0 &&
                FlexNetSessions[via_sess_idx].active &&
                FlexNetSessions[via_sess_idx].LINK)
            {
                /* TTL decrement before forward. If TTL was already 0
                   or 1, drop the frame (loop-prevention). */
                unsigned char * ttl = (unsigned char *)&data[14];
                if (*ttl <= 1)
                {
                    FlexNet_Log("CF-TRANSIT-TTL-EXPIRED: from=%s "
                                "dst=%s ttl=%d — dropping",
                                nbr, dst_str, *ttl);
                    ReleaseBuffer(Buffer);
                    return 1;
                }
                (*ttl)--;

                LINKTABLE * out_link = FlexNetSessions[via_sess_idx].LINK;
                char out_nbr[20] = {0};
                ConvFromAX25((char *)out_link->LINKCALL, out_nbr);
                { int sl = (int)strlen(out_nbr);
                  while (sl > 0 && out_nbr[sl-1] == ' ')
                      out_nbr[--sl] = '\0'; }
                if (FLEXNET_DEBUG)
                    FlexNet_Info("FlexNet: transit-forwarding L3 dst=%s "
                              "from %s -> %s ttl=%d",
                              dst_str, nbr, out_nbr, *ttl);
                FlexNet_Log("CF-TRANSIT-FWD: l3_dst=%s in=%s out=%s "
                            "ttl=%d opcode=0x%02X len=%d",
                            dst_str, nbr, out_nbr, *ttl,
                            len >= 20 ? data[19] : 0, len);
                flex_send_frame(out_link, FLEXNET_PID_CF, data, len);
                ReleaseBuffer(Buffer);
                return 1;
            }
        }
    }

    /* Not L3RTT, not transit — most likely a NetROM L4 frame (CACK,
     * INFO with banner data, IACK, DREQ, DACK) for a session that
     * ends locally. Return 0 without releasing the buffer; the caller
     * (L2 dispatcher) falls through to the normal CF processing path
     * which delivers the frame to the NetROM L4 layer. */
    FlexNet_Log("CF-NOT-L3RTT: from=%s len=%d — falling through to "
                "NetROM L3/L4", nbr, len);
    return 0;
}

/* ── Timer — called periodically from LinBPQ main loop ───────────────── */

/* v2.4 — a live session's MAP options changed (the AXIP port re-read
 * its config). Re-run the decision rule for everything the change can
 * move, so that narrowing a link WITHDRAWS what it had advertised
 * instead of leaving peers to age it out, and widening it re-offers.
 * Both directions ride the ordinary queue and token bucket.
 */
static void flex_link_opts_changed(int si, int old_opts, int new_opts)
{
    char peer[20] = {0};
    char was[8], now_s[8];

    g_link_opts[si] = new_opts;
    flex_sess_peer_call(&FlexNetSessions[si], peer, sizeof(peer));
    flex_link_opts_format(old_opts, was, sizeof(was));
    flex_link_opts_format(new_opts, now_s, sizeof(now_s));
    FlexNet_Info("FlexNet: link %s options %s -> %s", peer, was, now_s);
    FlexNet_Log("LINK-OPTS: %s %s -> %s", peer, was, now_s);

    /* '+' moved: shift what the D table already holds via this link,
       so our own route choice reflects it without waiting for every
       destination to be re-announced. */
    int dpen = ((new_opts & FLEX_LOPT_PENALTY) ? FLEXNET_LINK_PENALTY : 0)
             - ((old_opts & FLEX_LOPT_PENALTY) ? FLEXNET_LINK_PENALTY : 0);
    if (dpen != 0)
    {
        for (int d = 0; d < FlexNetDestCount; d++)
        {
            struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[d];
            if (e->via_session_idx != si) continue;
            if (e->is_infinity || e->rtt <= 0 ||
                e->rtt >= FLEXNET_RTT_INFINITY) continue;
            int r = e->rtt + dpen;
            if (r < 1) r = 1;
            if (r >= FLEXNET_RTT_INFINITY) r = FLEXNET_RTT_INFINITY - 1;
            e->rtt = r;
        }
    }

    if (!g_flexnet_transit_enabled) return;

    /* What every OTHER peer hears about routes learned over this link. */
    struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[si];
    for (int pi = 0; pi < g_flex_max_sessions; pi++)
    {
        if (pi == si || !FlexNetSessions[pi].active) continue;
        for (int ri = 0; ri < st->count; ri++)
        {
            struct FLEXNET_LEARNED_ROUTE * lr = &st->routes[ri];
            if (!lr->dest_call[0]) continue;
            flex_advertise_check(pi, lr->dest_call,
                                 lr->ssid_lo, lr->ssid_hi, FALSE);
        }
        flex_advertise_drain(pi);
    }

    /* What THIS peer hears, when '=' came or went. */
    if ((old_opts ^ new_opts) & FLEX_LOPT_OWN_ONLY)
    {
        int walked = 0, queued = 0;
        flex_advertise_walk_for_peer(si, FALSE, FALSE, &walked, &queued);
        flex_advertise_drain(si);
    }
}

static void flex_link_opts_poll(time_t now)
{
    if (now - g_link_opts_polled < FLEXNET_LINK_OPTS_POLL) return;
    g_link_opts_polled = now;

    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active || !sess->LINK) continue;
        if (sess->LINK->LINKCALL[0] == 0) continue;
        int o = FlexNet_PeerLinkOpts(sess->LINK->LINKCALL, sess->port);
        if (o < 0) o = 0;
        if (o != g_link_opts[i]) flex_link_opts_changed(i, g_link_opts[i], o);
    }
}

static void flex_flink_purge_poll(time_t now);

void FlexNet_Timer(void)
{
    time_t now = time(NULL);

    /* v2.5 — no longer lazy until the first session: a node whose only
       FlexNet neighbours are FLEXNETLINK ones has to read them to open
       the link that would otherwise be that first session. */
    FlexNet_Init();
    flex_port_links_keep(now);
    flex_link_opts_poll(now);
    if (now - g_reelect_polled >= FLEXNET_REELECT_POLL)
    {
        g_reelect_polled = now;
        flex_dest_reelect_all();
    }
    flex_flink_purge_poll(now);
    flex_stat_sample(now);
    flex_registry_poll(now);

    /* v2.x #1 — on-disk path cache: one-shot load on first tick,
       then periodic save when at least one cache row has changed
       since the last save. The load creates placeholder dest rows
       with rtt=INFINITY; the next CE-COMPACT-BATCH from a peer
       promotes them while leaving path_hops[] intact, so the user
       sees fully-cached D output immediately after a restart. */
    if (!g_path_cache_loaded)
    {
        flex_path_cache_load();
        g_path_cache_loaded   = 1;
        g_path_cache_last_save = now;
    }
    if (g_path_cache_dirty &&
        (now - g_path_cache_last_save) >= FLEXNET_PATH_CACHE_SAVE_INTERVAL)
    {
        if (flex_path_cache_save() >= 0)
        {
            g_path_cache_dirty     = 0;
            g_path_cache_last_save = now;
        }
    }

    /* Session reaper — drop FlexNetSessions slots whose underlying
       L2 LINK is gone, in CLOSED state, or has lost its LINKCALL.
       Without this, a neighbour reconnecting with a new LINK slot
       can leave an orphan FlexNetSessions entry pointing at a
       stale LINK that BPQ later recycled (visible in FL as a
       ghost row with empty callsign).

       v2.1.14 — REAP HYSTERESIS. A single observation of L2STATE!=5
       used to fire the reap on the spot; field evidence on the
       IR2UFV ↔ IW2OHX-12 link (2026-05-28) showed this triggers
       false-positively during routine AX.25 internal state
       transitions (N(S) wrap, mod-128 negotiation, retry windows)
       — the wire shows continuous I-frame exchange but our internal
       session slot still gets reaped, then auto-recreated on the
       next inbound CE frame, which re-INITs the peer and reseeds
       PCFlexnet's link-cost ring with `600 2998 …` outliers every
       ~90 min. v2.1.14 required 3 consecutive observations - but this
       runs every 100 ms, so that was 300 ms. v2.6.1 (B-5) found the
       "transition": L2STATE 6, REJ outstanding, which BPQ itself counts
       as connected. flex_reap_decide() now treats >= 5 as up and allows
       FLEXNET_REAP_GRACE seconds for anything else. LINK==NULL still
       fires immediately — that's not a transient. */
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active) continue;
        int verdict = flex_reap_decide(sess->LINK, &g_reap_bad_since[i], now);
        if (verdict == FLEX_REAP_KEEP)
            continue;
        int bad_state = sess->LINK ? sess->LINK->L2STATE : -1;

        /* v2.1.16 — LINK-migration second chance. If the only thing wrong
           is that BPQ has zeroed our LINKTABLE slot under us (CLEAROUTLINK
           on idle-timer, etc.) but the peer is still up and BPQ has
           allocated a NEW LINKTABLE slot for the same callsign on the
           same port, migrate sess->LINK to that new pointer instead of
           reaping. This keeps the session established (got_peer_init
           stays TRUE, sent_routes stays TRUE) and the peer never sees a
           re-INIT — so its link-cost ring isn't reseeded with `600 …`
           outliers. We need the stashed peer_callsign because sess->LINK
           may already be pointing at a memset'd slot whose LINKCALL[0]
           is zero. */
        if (sess->peer_callsign[0] != 0)
        {
            for (int li = 0; li < MAXLINKS; li++)
            {
                LINKTABLE * NL = &LINKS[li];
                if (NL == sess->LINK) continue;
                if (!flex_l2_connected(NL)) continue;
                if (NL->LINKCALL[0] == 0) continue;
                if (!NL->LINKPORT) continue;
                if (NL->LINKPORT->PORTNUMBER != sess->port) continue;
                /* Match by full 7-byte AX.25 LINKCALL (incl. SSID). */
                /* Compare via normalized human form to bypass AX.25
                   byte-layout differences between BPQ code paths. */
                {
                    char a[12], b[12];
                    flex_normalize_callsign(NL->LINKCALL, a, sizeof(a));
                    flex_normalize_callsign(sess->peer_callsign, b, sizeof(b));
                    if (a[0] == 0 || strcmp(a, b) != 0) continue;
                }
                /* Migrate. */
                if (sess->LINK) sess->LINK->FlexNetLink = FALSE;
                sess->LINK = NL;
                NL->FlexNetLink = TRUE;
                g_reap_bad_since[i] = 0;
                g_sess_migrated++;
                {
                    char mpeer[20] = {0};
                    flex_normalize_callsign(sess->peer_callsign,
                                            mpeer, sizeof(mpeer));
                    flex_sess_event(mpeer, "LINK slot moved");
                }
                if (FLEXNET_DEBUG)
                {
                    char mnbr[20] = {0};
                    ConvFromAX25(NL->LINKCALL, mnbr);
                    { int sl = strlen(mnbr);
                      while (sl > 0 && mnbr[sl-1] == ' ') mnbr[--sl] = '\0'; }
                    FlexNet_Info("FlexNet: migrated session slot %d to "
                                  "new LINK for %s (BPQ recycled the old "
                                  "LINKTABLE slot)", i, mnbr);
                }
                goto next_session;
            }
        }

        if (verdict == FLEX_REAP_WAIT)
            continue;
        if (FLEXNET_DEBUG)
            FlexNet_Info("FlexNet: reaping session slot %d (LINK=%p "
                          "L2STATE=%d, bad for %lds)", i, (void *)sess->LINK,
                          bad_state, g_reap_bad_since[i] ?
                          (long)(now - g_reap_bad_since[i]) : 0L);
        g_reap_bad_since[i] = 0;
        if (sess->LINK) sess->LINK->FlexNetLink = FALSE;

        /* Stamp the learned table: the reaper is the path peers usually
           die on, so without this a reaped peer could never be adopted
           back and every ghost reap would rebuild its table. */
        FlexNetLearned[i].died_at = time(NULL);

        /* §5.7 — withdraw what we learned here. This is the path a
           peer actually dies on: FlexNet_CloseSession needs an
           explicit DISC and is rarely reached, so without this hook
           poison-reverse never fires at all. Deactivate first, so
           flex_expected_rtt stops counting this session as a source
           and the alternate-path check is honest; the stashed
           peer_callsign is used for the log because sess->LINK may
           already point at a slot BPQ has zeroed. */
        {
            char reap_call[20] = {0};
            if (sess->peer_callsign[0])
                flex_normalize_callsign(sess->peer_callsign,
                                        reap_call, sizeof(reap_call));
            sess->active = FALSE;
            g_sess_reaped++;
            {
                char why[28];
                if (bad_state < 0)
                    snprintf(why, sizeof(why), "reaped: no LINK");
                else
                    snprintf(why, sizeof(why), "reaped: L2STATE=%d",
                             bad_state);
                flex_sess_event(reap_call, why);
                if (flex_stat_link_event(g_stat_nbrs, FLEX_STAT_NBRS,
                                         reap_call, FALSE, now))
                    flex_rlog_link(reap_call, FLEV_LINK_DOWN);
            }
            /* B-2 — re-choose what was routed through this slot. This
               used to leave those rows finite with via_session_idx = -1
               until the peer happened to re-send each one. */
            flex_dest_reelect_via(i);
            flex_advertise_poison_session(i, reap_call);
        }

        memset(sess, 0, sizeof(*sess));
        next_session: ;
    }

    /* v2.x #3 — proactive CE init. Scan connected L2 links for any
       FlexNet-mapped peer that doesn't have a FlexNet session yet
       and bootstrap one. Without this, two FlexNet peers can both
       wait for the other to send the first CE frame and never
       converge. Throttle to once per FLEXNET_PROACTIVE_INIT_INTERVAL
       to bound the scan cost.

       v2.1.7 — only auto-init the dedicated peer-to-peer AXIP-tunnel
       LINK, not user pass-through sessions that happen to terminate
       at the FlexNet peer call. A user session "IW7CFD → IW2OHX-12"
       (e.g. a telnet user issuing C IW2OHX-12) reaches L2STATE=5
       with LINKCALL=IW2OHX-12 — the same condition the original
       scan matched on — but its OURCALL is the user's call, not our
       node call. Auto-initing it pushed CE INIT+KA into the user
       session, which PC/Flexnet then refused to deliver replies on.
       Two filters express the "real peer session" shape:
         (a) OURCALL base (6 bytes, SSID ignored) == node MYCALL base;
         (b) no L2 digi chain (DIGIS[0] == 0).
       Both hold for direct FlexNet AXIP peer sessions and neither
       holds for user pass-through sessions. */
    if ((now - g_last_proactive_init_scan) >= FLEXNET_PROACTIVE_INIT_INTERVAL)
    {
        g_last_proactive_init_scan = now;
        for (int li = 0; li < MAXLINKS; li++)
        {
            LINKTABLE * L = &LINKS[li];
            if (L->LINKCALL[0] == 0) continue;
            if (!flex_l2_connected(L)) continue;
            if (L->FlexNetLink) continue;
            if (!L->LINKPORT) continue;
            /* Only consider links whose local-side call is our node
               call — peer-to-peer FlexNet, not user pass-through. */
            if (memcmp(L->OURCALL, MYCALL, 6) != 0) continue;
            /* And only direct (no L2 digi) sessions — the AXIP
               peer tunnel is always digi-less. */
            if (L->DIGIS[0] != 0) continue;
            if (FlexNet_IsPeerFlexNetMapped(L->LINKCALL,
                                            L->LINKPORT->PORTNUMBER))
            {
                char pcall[20] = {0};
                ConvFromAX25(L->LINKCALL, pcall);
                { int sl = (int)strlen(pcall);
                  while (sl > 0 && pcall[sl-1] == ' ') pcall[--sl] = '\0'; }
                FlexNet_Info("FlexNet: proactive CE init to %s on port %d",
                              pcall, L->LINKPORT->PORTNUMBER);
                FlexNet_InitSession(L, L->LINKPORT->PORTNUMBER);
            }
        }
    }

    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active || !sess->LINK) continue;

        /* v2.1.24 — per-peer-type proactive keepalive cadence.

           Wire-trace evidence on iw2ohx-bpq (PCF host), 2026-05-29:
           captured all UDP traffic to/from PC/Flexnet (PID 9840 =
           flexkrnl.exe) and observed PCF maintains very different
           per-peer cadence. IW2OHX-4 on UDP port 95 exchanges
           227-byte CE KAs with PCF every 16-32 s and sends compact
           route bursts every ~21 s — heavy continuous activity.
           IR2UFV on UDP port 10075 had ~5 min CE KA cadence and
           pure RR-only stretches up to 80 s. PCF cycles IR2UFV's
           L2 link every ~2-2.5 h while keeping IW2OHX-4 connected
           for 16+ h.

           Hypothesis: PCF tracks per-link activity and AXIP-cycles
           peers that go too quiet. Sending KAs at the same cadence
           as xnet peers (~20-30 s vs flexnetd-default 300 s) should
           keep PCF satisfied without affecting xnet links (xnet's
           189 s native KA still preempts our proactive timer on
           xnet sessions because they're more frequent than the
           threshold for that peer flavour).

           Per-peer threshold:
             PCF  (peer_ka_term == '\r') → 30 s
             xnet (peer_ka_term == ' ')  → 300 s
             unknown (peer_ka_term == 0) → 300 s (safe default until
                                            first peer KA shapes us) */
        /* v2.1.28 — PCF threshold 30 → 29 s to land the KA tx ~1 tick
           past PCF's link.ts boundary (= (FLEXNET_WIRE_LT + 4) * 32
           ticks = 288 ticks = 28.8 s for LT=5), which produces
           sample = ~2 ticks in PCF's L * row instead of the
           ~12 ticks we'd get with cadence=30. (X)Net stays at 300. */
        int ka_threshold = 300;
        if (sess->peer_ka_term == '\r' && !sess->peer_polls_slow)
            ka_threshold = 29;
        if (now - sess->last_keepalive >= ka_threshold)
        {
            char tnbr[20] = {0};
            ConvFromAX25(sess->LINK->LINKCALL, tnbr);
            { int sl = strlen(tnbr); while (sl > 0 && tnbr[sl-1] == ' ') tnbr[--sl] = '\0'; }
            if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: sending keepalive + LT=%d to %s",
                        sess->our_link_time, tnbr);

            unsigned char ka[FLEXNET_KEEPALIVE_LEN];
            int klen = flex_build_keepalive(ka, sizeof(ka), sess);
            if (klen > 0)
                flex_send_frame(sess->LINK, FLEXNET_PID_CE, ka, klen);

            /* Proactive LT (stamps lt_tx_tick). */
            flex_send_link_time(sess->LINK, sess);

            sess->last_keepalive = now;
        }

        /* §5.5 — the 120 s tick is no longer a table sweep. It
           re-emits our own record (the peer's route to US, which xnet
           ages out like any other) and force-refreshes the direct-
           neighbour set. Learned destinations beyond that set are not
           touched here: they go out as change events, which is the
           whole point of rc4.

           The gate on g_flexnet_transit_enabled is load-bearing and
           predates rc4. v2.1.32 (2026-06-01) measured that on the
           IR2UFV ↔ IW2OHX-12 link, even a transit-OFF node emitting
           just its own record + `3-` every 120 s made PC/Flexnet
           cycle the L2 session every 1-10 minutes; the flexnetd
           M6.9.4 wire study had already recorded that PCF DMs the
           link within 10-15 ms of processing a compact record on an
           otherwise quiet link. So a non-forwarding node stays silent after its
           initial advertisement and sits at the stable v2.1.28
           baseline, and only a node that has opted into transit pays
           PCF's periodic L2 cycle. Do not widen this gate. */
        if (g_flexnet_transit_enabled &&
            sess->sent_routes &&
            /* v2.2.2 — our own record is a compact record like any
               other: it killed the link 11 times in the 2026-09-21
               capture. The 120 s tick stays off until the peer asks. */
            flex_records_allowed(i) &&
            /* v2.2.2 — and it must not fire while a '3+' answer is
               still draining: flex_send_own_routes(.., FALSE) emits a
               '3-' inline, which would close the batch early and make
               the REST OF OUR OWN ANSWER look like records after the
               close — the very thing that ends the session. The answer
               takes 55-65 s at 16 records per 5 s, so a 120 s tick
               lands inside it about half the time. */
            !FlexNetAdvertised[i].eob_pending &&
            (now - FlexNetLearned[i].last_advert) >= FLEXNET_ADVERT_INTERVAL)
        {
            FlexNetLearned[i].last_advert = now;
            flex_send_own_routes(sess->LINK, FALSE);
            flex_advertise_neighbours(i);
        }

        /* v2.2.2 — re-seed a peer that is established but has not been
           sent our table. Both older triggers hang off a particular
           inbound CE type (INIT, or KEEPALIVE), and PC/Flexnet sends
           type-2 only about once every 6 minutes — 214 frames in 20.9 h
           against 2653 type-1 link-times. After FlexNet_NotePeerL2Restart
           cleared sent_routes at the 12:41:59Z cycle the peer therefore
           sat in INIT with 7 of ~210 records for minutes. Driving it from
           the timer makes the re-seed independent of which frame the peer
           happens to send next. flex_is_established() still gates it, so
           nothing goes out before the peer is really there. */
        /* v2.12 — (X)Net and WAMPES do not answer a routing reset with
           an init; stop waiting for one. */
        if (flex_reset_state(g_reset_tx[i], now) == FLEX_RESET_EXPIRED)
            g_reset_tx[i] = 0;

        if (g_flexnet_transit_enabled &&
            !sess->sent_routes && flex_is_established(sess))
        {
            char rcall[20] = {0};
            flex_sess_peer_call(sess, rcall, sizeof(rcall));
            FlexNet_Log("RESEED: %s established and unseeded — sending our table",
                        rcall);
            flex_send_own_routes(sess->LINK, FALSE);
            sess->sent_routes = TRUE;
            flex_advertise_seed_peer(i);
        }

        /* §5.4 — meter whatever the change triggers queued onto the
           wire at this peer's family rate. Per-second resolution is
           enough: the buckets refill in whole seconds. */
        flex_advertise_drain(i);
    }

    /* Expire timed-out L3RTT probes */
    for (int p = 0; p < FLEXNET_MAX_PROBES; p++)
    {
        if (FlexNetProbes[p].active &&
            (now - FlexNetProbes[p].sent_time) > FLEXNET_PROBE_TIMEOUT)
        {
            if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: L3RTT probe to %s timed out",
                        FlexNetProbes[p].target_call);
            FlexNetProbes[p].active = 0;
        }
    }

    /* Expire timed-out CE type-6 path probes (item #7+#8, v1.4.0) */
    for (int p = 0; p < FLEXNET_MAX_PATH_PROBES; p++)
    {
        if (FlexNetPathProbes[p].active &&
            (now - FlexNetPathProbes[p].sent_time) > FLEXNET_PATH_PROBE_TIMEOUT)
        {
            FlexNet_Log("PATH-TIMEOUT: qso=%d target=%s (%lds elapsed)",
                        FlexNetPathProbes[p].qso,
                        FlexNetPathProbes[p].target_call,
                        (long)(now - FlexNetPathProbes[p].sent_time));
            if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: PATH-REQ to %s qso=%d timed out",
                        FlexNetPathProbes[p].target_call,
                        FlexNetPathProbes[p].qso);
            flex_sysop_probe_close(FlexNetPathProbes[p].sysop_ring,
                                   FlexNetPathProbes[p].qso,
                                   FLEX_SPROBE_TIMEOUT, NULL, 0, now);
            FlexNetPathProbes[p].active = FALSE;
            FlexNetPathProbes[p].qso    = 0;
        }
    }

    /* Item #10 — background path probing. Round-robin through
       FlexNetDests[] one entry per FLEXNET_PATH_PROBE_INTERVAL seconds,
       sending a CE type-6 PATH_REQ. Replies (type-7 PATH_REP) populate
       FlexNetDests[].path_hops[] via flex_handle_path_rep so the BPQ
       D command renders the cached path. Mirrors flexnetd's
       poll_cycle.c:612-662 path-probe pattern. */
    if (FlexNetDestCount > 0 &&
        (now - g_last_path_probe) >= FLEXNET_PATH_PROBE_INTERVAL)
    {
        /* Decode our own callsign once for skip comparison. */
        char mycall_norm[20] = {0};
        ConvFromAX25(MYCALL, mycall_norm);
        { int sl = (int)strlen(mycall_norm);
          while (sl > 0 && mycall_norm[sl-1] == ' ') mycall_norm[--sl] = '\0'; }

        /* Round-robin selection — advance past unreachable / own-call
           entries, send one probe per interval. */
        int tries = 0;
        while (tries < FlexNetDestCount)
        {
            if (g_path_probe_idx >= FlexNetDestCount) g_path_probe_idx = 0;
            int idx = g_path_probe_idx++;
            tries++;

            struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[idx];
            if (e->rtt >= FLEXNET_RTT_INFINITY) continue;
            if (strcasecmp(e->callsign, mycall_norm) == 0) continue;
            /* Also skip if we already have a fresh cached path —
               don't re-probe unnecessarily. */
            if (e->path_len > 0 &&
                (now - e->path_updated) < FLEXNET_PATH_CACHE_TTL)
                continue;

            int sent = flex_send_path_req(idx, e->callsign, e->ssid_lo);
            if (sent == 0)
            {
                FlexNet_Log("PATH-PROBE-BG: idx=%d target=%s (round-robin)",
                            idx, e->callsign);
                g_last_path_probe = now;
                break;  /* one probe per interval — don't burst */
            }
            /* sent < 0 means pending table full — try a later tick */
        }
    }
}

/* ── L3RTT Probe ────────────────────────────────────────────────────── */

static int flex_send_l3rtt_probe(int dest_idx,
    const char * target_call, int target_ssid)
{
    /* Find a free probe slot */
    struct FLEXNET_PROBE * probe = NULL;
    for (int i = 0; i < FLEXNET_MAX_PROBES; i++)
    {
        if (!FlexNetProbes[i].active)
        {
            probe = &FlexNetProbes[i];
            break;
        }
    }
    if (!probe) return -1;

    /* The probe goes to the destination's next hop. "First session on
       its port" picked the wrong neighbour whenever several FlexNet
       neighbours share one AXUDP port; kept only as the fallback. */
    int port = FlexNetDests[dest_idx].port;
    struct FLEXNET_SESSION * sess = NULL;
    int via = FlexNetDests[dest_idx].via_session_idx;
    if (via >= 0 && via < g_flex_max_sessions &&
        FlexNetSessions[via].active && FlexNetSessions[via].port == port)
        sess = &FlexNetSessions[via];
    for (int i = 0; !sess && i < g_flex_max_sessions; i++)
    {
        if (FlexNetSessions[i].active && FlexNetSessions[i].port == port)
        {
            sess = &FlexNetSessions[i];
            break;
        }
    }
    if (!sess || !sess->LINK) return -1;

    /* Get our callsign */
    char mycall[20] = {0};
    if (sess->LINK->LINKPORT && sess->LINK->LINKPORT->PORTCALL[0])
    {
        ConvFromAX25(sess->LINK->LINKPORT->PORTCALL, mycall);
        int slen = strlen(mycall);
        while (slen > 0 && mycall[slen - 1] == ' ')
            mycall[--slen] = '\0';
    }
    if (!mycall[0]) return -1;

    /* Build target with SSID */
    char target_full[FLEXNET_MAX_CALLSIGN + 4];
    if (target_ssid >= 0)
        snprintf(target_full, sizeof(target_full), "%s-%d",
                 target_call, target_ssid);
    else
        snprintf(target_full, sizeof(target_full), "%s", target_call);

    /* Build L3RTT probe frame: L3RTT:<target>\r<our_call>\r */
    unsigned char frame[128];
    int flen = snprintf((char *)frame, sizeof(frame),
                        "L3RTT:%s\r%s\r", target_full, mycall);
    if (flen <= 0 || flen >= (int)sizeof(frame)) return -1;

    flex_send_frame(sess->LINK, FLEXNET_PID_CF, frame, flen);

    /* Record pending probe */
    memset(probe, 0, sizeof(*probe));
    probe->active = 1;
    strncpy(probe->target_call, target_call, FLEXNET_MAX_CALLSIGN - 1);
    probe->target_ssid = target_ssid;
    probe->dest_index = dest_idx;
    probe->sent_time = time(NULL);
    probe->got_reply = FALSE;

    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: L3RTT probe sent for %s", target_full);
    return 0;
}

static int flex_check_probe_reply(unsigned char * data, int len,
                                  LINKTABLE * LINK)
{
    /* Parse after "L3RTT:" prefix — extract target callsign */
    const char * p = (const char *)(data + 6);  /* skip "L3RTT:" */
    int remaining = len - 6;

    /* Target callsign is first field before \r */
    char target[FLEXNET_MAX_CALLSIGN + 4] = {0};
    int ti = 0;
    while (ti < remaining && ti < (int)sizeof(target) - 1 &&
           p[ti] != '\r' && p[ti] != '\0')
    {
        target[ti] = p[ti];
        ti++;
    }
    target[ti] = '\0';

    /* Strip SSID from target for matching */
    char target_base[FLEXNET_MAX_CALLSIGN] = {0};
    strncpy(target_base, target, FLEXNET_MAX_CALLSIGN - 1);
    char * dash = strchr(target_base, '-');
    if (dash) *dash = '\0';

    /* Search pending probes for a match */
    for (int i = 0; i < FLEXNET_MAX_PROBES; i++)
    {
        struct FLEXNET_PROBE * probe = &FlexNetProbes[i];
        if (!probe->active) continue;
        if (strcasecmp(probe->target_call, target_base) != 0) continue;

        /* Match found — parse hops from the reply */
        /* Skip past target\r to get to hop list */
        const char * hp = p + ti;
        int hrem = remaining - ti;
        if (hrem > 0 && *hp == '\r') { hp++; hrem--; }

        probe->reply_hop_count = 0;

        while (hrem > 0 && probe->reply_hop_count < FLEXNET_MAX_PATH_HOPS)
        {
            /* Skip whitespace/CR */
            while (hrem > 0 && (*hp == '\r' || *hp == '\n' || *hp == ' '))
            { hp++; hrem--; }
            if (hrem <= 0) break;

            /* Read hop callsign until \r or end */
            char hop[FLEXNET_MAX_CALLSIGN] = {0};
            int hi = 0;
            while (hrem > 0 && hi < FLEXNET_MAX_CALLSIGN - 1 &&
                   *hp != '\r' && *hp != '\n' && *hp != '\0')
            {
                hop[hi++] = *hp++;
                hrem--;
            }
            hop[hi] = '\0';

            /* Trim trailing spaces */
            while (hi > 0 && hop[hi - 1] == ' ')
                hop[--hi] = '\0';

            if (hi > 0)
            {
                strncpy(probe->reply_hops[probe->reply_hop_count],
                        hop, FLEXNET_MAX_CALLSIGN - 1);
                probe->reply_hop_count++;
            }
        }

        probe->got_reply = TRUE;

        /* Copy path into destination entry cache */
        if (probe->dest_index >= 0 &&
            probe->dest_index < FlexNetDestCount)
        {
            struct FLEXNET_DEST_ENTRY * dest =
                &FlexNetDests[probe->dest_index];
            dest->path_len = probe->reply_hop_count;
            for (int h = 0; h < probe->reply_hop_count; h++)
                strncpy(dest->path_hops[h], probe->reply_hops[h],
                        FLEXNET_MAX_CALLSIGN - 1);
            dest->path_updated = time(NULL);
        }

        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: L3RTT reply for %s, %d hops",
                    target, probe->reply_hop_count);
        probe->active = 0;
        return 1;  /* handled */
    }

    return 0;  /* not our probe */
}

/* ── CE type-6/7 PATH_REQ / PATH_REP (item #7+#8, v1.4.0) ─────────────── */
/*
 * Wire format (matches flexnetd/ce_proto.c):
 *   byte 0: '6' (PATH_REQ) or '7' (PATH_REP)
 *   byte 1: HOP_BYTE = CE_PATH_HOP_BYTE_BASE (0x20) + hop_count
 *   bytes 2-6: QSO field — 5 ASCII chars, right-justified numeric.
 *              High bit of byte 0 = CE_PATH_TRACE_BIT (TRACE-kind flag).
 *   bytes 7+: space-separated callsigns.
 *              REQ: <origin> <target>
 *              REP: <origin> <hop1> [<hop2> ...]
 */

static int flex_parse_path_frame(const unsigned char * data, int len,
                                 int * out_is_reply,
                                 int * out_qso, int * out_trace,
                                 int * out_hop_count,
                                 char * out_origin,
                                 char  out_hops[][FLEXNET_MAX_CALLSIGN],
                                 int * out_n_hops)
{
    if (!data || len < 2 + CE_PATH_QSO_FIELD_LEN) return -1;
    if (data[0] != '6' && data[0] != '7') return -1;

    int is_reply  = (data[0] == '7') ? 1 : 0;
    int hop_count = (int)data[1] - CE_PATH_HOP_BYTE_BASE;
    if (hop_count < 0) hop_count = 0;

    /* QSO field: mask trace bit, parse ASCII number tolerating spaces */
    char qso_buf[CE_PATH_QSO_FIELD_LEN + 1];
    memcpy(qso_buf, data + 2, CE_PATH_QSO_FIELD_LEN);
    qso_buf[CE_PATH_QSO_FIELD_LEN] = '\0';
    int trace = (qso_buf[0] & CE_PATH_TRACE_BIT) ? 1 : 0;
    qso_buf[0] = (char)((unsigned char)qso_buf[0] & ~CE_PATH_TRACE_BIT);
    for (int i = 0; i < CE_PATH_QSO_FIELD_LEN; i++)
    {
        if (qso_buf[i] < '0' || qso_buf[i] > '9')
            qso_buf[i] = ' ';
    }
    int qso = atoi(qso_buf);

    if (out_is_reply)  *out_is_reply  = is_reply;
    if (out_qso)       *out_qso       = qso;
    if (out_trace)     *out_trace     = trace;
    if (out_hop_count) *out_hop_count = hop_count;

    /* Parse space-separated callsign list. First call = origin; rest = hops. */
    int pos = 2 + CE_PATH_QSO_FIELD_LEN;
    int n   = 0;
    char first[FLEXNET_MAX_CALLSIGN] = {0};
    if (out_origin) out_origin[0] = '\0';

    while (pos < len && n < FLEXNET_MAX_PATH_HOPS + 1)
    {
        /* skip spaces */
        while (pos < len && data[pos] == ' ') pos++;
        if (pos >= len) break;
        char call[FLEXNET_MAX_CALLSIGN] = {0};
        int ci = 0;
        while (pos < len && data[pos] != ' ' && data[pos] != '\r' &&
               data[pos] != '\0' && ci < (int)sizeof(call) - 1)
        {
            call[ci++] = (char)data[pos++];
        }
        if (ci == 0) break;
        if (n == 0)
        {
            strncpy(first, call, sizeof(first) - 1);
            if (out_origin)
                strncpy(out_origin, call, FLEXNET_MAX_CALLSIGN - 1);
        }
        else if (out_hops)
        {
            strncpy(out_hops[n - 1], call, FLEXNET_MAX_CALLSIGN - 1);
        }
        n++;
    }
    int n_hops = (n > 0) ? n - 1 : 0;
    if (out_n_hops) *out_n_hops = n_hops;
    return is_reply ? CE_FRAME_PATH_REP : CE_FRAME_PATH_REQ;
}

static int flex_build_path_req(unsigned char * buf, int buflen,
                               int qso, int trace,
                               const char * origin, const char * next_hop,
                               const char * target)
{
    if (!buf || !origin || !next_hop || !target) return -1;

    /* QSO field: 5 chars right-justified, set TRACE bit on byte 0 if trace */
    char qso_buf[CE_PATH_QSO_FIELD_LEN + 1];
    snprintf(qso_buf, sizeof(qso_buf), "%5u",
             (unsigned)((qso < 0 ? 0 : qso) % 100000));
    if (trace)
        qso_buf[0] = (char)((unsigned char)qso_buf[0] | CE_PATH_TRACE_BIT);

    int ol = (int)strlen(origin);
    int nl = (int)strlen(next_hop);
    int tl = (int)strlen(target);
    int needed = 1 + 1 + CE_PATH_QSO_FIELD_LEN + ol + 1 + nl + 1 + tl;
    if (needed > buflen) return -1;

    /* Wire format (observed on real network, dual-port capture 2026-05-12):
       byte 0    : '6'
       byte 1    : 0x20 + hop_count (1 = "one intermediate named in body")
       bytes 2-6 : QSO field (5-char right-justified)
       bytes 7+  : <origin> ' ' <next_hop> ' ' <target>
       Each forwarder appends its own next-hop selection and bumps the
       hop-count byte. */
    int pos = 0;
    buf[pos++] = '6';
    buf[pos++] = (unsigned char)(CE_PATH_HOP_BYTE_BASE + 1);  /* hop=1 */
    memcpy(buf + pos, qso_buf, CE_PATH_QSO_FIELD_LEN);
    pos += CE_PATH_QSO_FIELD_LEN;
    memcpy(buf + pos, origin, ol);
    pos += ol;
    buf[pos++] = ' ';
    memcpy(buf + pos, next_hop, nl);
    pos += nl;
    buf[pos++] = ' ';
    memcpy(buf + pos, target, tl);
    pos += tl;
    return pos;
}

static int flex_build_path_rep(unsigned char * buf, int buflen,
                               int qso, int trace,
                               const char * const * hops, int n_hops)
{
    if (!buf) return -1;
    if (n_hops < 1 || n_hops > FLEXNET_MAX_PATH_HOPS) return -1;

    char qso_buf[CE_PATH_QSO_FIELD_LEN + 1];
    snprintf(qso_buf, sizeof(qso_buf), "%5u",
             (unsigned)((qso < 0 ? 0 : qso) % 100000));
    if (trace)
        qso_buf[0] = (char)((unsigned char)qso_buf[0] | CE_PATH_TRACE_BIT);

    if (buflen < 2 + CE_PATH_QSO_FIELD_LEN) return -1;
    int pos = 0;
    buf[pos++] = '7';
    buf[pos++] = (unsigned char)(CE_PATH_HOP_BYTE_BASE + n_hops);
    memcpy(buf + pos, qso_buf, CE_PATH_QSO_FIELD_LEN);
    pos += CE_PATH_QSO_FIELD_LEN;

    /* Hops space-separated; first hop has NO leading space (per
       flexnetd's note). */
    for (int i = 0; i < n_hops; i++)
    {
        const char * h = hops ? hops[i] : NULL;
        if (!h || !*h) continue;
        int hl = (int)strlen(h);
        int need = (i == 0 ? 0 : 1) + hl;
        if (pos + need >= buflen) return -1;
        if (i > 0) buf[pos++] = ' ';
        memcpy(buf + pos, h, hl);
        pos += hl;
    }
    return pos;
}

/*
 * Is a type-6 target ours? FLEX_TARGET_NODE: MYCALL's base call with an
 * SSID inside the range our own record advertises (case-insensitive).
 * FLEX_TARGET_LOCAL: one of our advertised local calls, exact SSID. 0
 * otherwise. Without the local half, a peer that asks for a call we just
 * advertised gets no type-7 at all. Any SSID used to count as us: IW2OHX-13
 * answered a query for IW2OHX-12 with [IW2OHX-13] (2026-10-08).
 */
#define FLEX_TARGET_NODE   1
#define FLEX_TARGET_LOCAL  2
static int flex_target_is_us(const char * target)
{
    if (flex_local_find(target) >= 0) return FLEX_TARGET_LOCAL;

    char mycall_norm[20] = {0};
    ConvFromAX25(MYCALL, mycall_norm);
    /* trim trailing spaces */
    { int sl = (int)strlen(mycall_norm);
      while (sl > 0 && mycall_norm[sl-1] == ' ') mycall_norm[--sl] = '\0'; }

    /* Case-insensitive equal */
    if (strcasecmp(mycall_norm, target) == 0) return FLEX_TARGET_NODE;

    char own[20] = {0};
    int  my_ssid = 0, own_lo = 0, own_hi = 0;
    flex_own_base_call(own, sizeof(own), &my_ssid);
    flex_own_ssid_range(my_ssid, &own_lo, &own_hi);
    return flex_call_in_range(target, own, own_lo, own_hi)
               ? FLEX_TARGET_NODE : 0;
}

/* Is `target` one of our own direct FlexNet session peers? Only then is
 * "us, then the target" a truthful two-hop chain. Compared on the
 * normalised human form so SSIDs are honoured: IW2OHX-4 is a direct
 * neighbour, IW2OHX-3 is not, and they share a base call.
 */
static BOOL flex_target_is_direct_peer(const char * target)
{
    if (!target || !target[0]) return FALSE;

    /* "CALL-0" and "CALL" are the same station; ConvFromAX25 never
       writes "-0", path requests sometimes do. */
    char t[20] = {0};
    strncpy(t, target, sizeof(t) - 1);
    size_t tl = strlen(t);
    if (tl > 2 && strcmp(t + tl - 2, "-0") == 0) t[tl - 2] = '\0';

    for (int si = 0; si < g_flex_max_sessions; si++)
    {
        if (!FlexNetSessions[si].active || !FlexNetSessions[si].LINK)
            continue;
        char peer[20] = {0};
        flex_sess_peer_call(&FlexNetSessions[si], peer, sizeof(peer));
        if (peer[0] && strcasecmp(peer, t) == 0) return TRUE;
    }
    return FALSE;
}

/* Resolve a PATH_REQ target ("CALL" or "CALL-n") to a FlexNetDests row
 * we can actually reach. Matches the SSID-in-range rule the transit
 * CREQ hook uses, so path answers and forwarding decisions agree.
 * Returns the index, or -1.
 */
static int flex_find_dest_for_target(const char * target)
{
    if (!target || !target[0]) return -1;

    /* v2.14.1 — a bare call IS SSID 0: ConvFromAX25 never writes "-0",
       so "IQ2LB" is what a connect to IQ2LB-0 arrives as. Reading it as
       "any SSID" sent C IQ2LB to the cheapest IQ2LB row, the 6-6
       external, and gave C BY COST that row's cost (2) against NET/ROM. */
    char base[20] = {0};
    int  ssid = 0;
    strncpy(base, target, sizeof(base) - 1);
    char * dash = strchr(base, '-');
    if (dash) { ssid = atoi(dash + 1); *dash = '\0'; }
    return flex_find_best_dest(base, ssid);
}

/* The D-table row a connect to base[-ssid] would use; ssid < 0 = any.
   -1 when no finite row covers it. */
static int flex_find_best_dest(const char * base, int ssid)
{
    /* B-4 — the cheapest row covering the target, not the first. Rows
       for one callsign can overlap (a neighbour's own range beside a
       narrower one learned elsewhere, (X)Net's IQ2LB 0-0 beside 0-5), and
       the first in table order was simply whichever arrived first. Cost
       is counted from here, as the D table chooses (§7.2). */
    int best = -1, best_cost = FLEXNET_RTT_INFINITY;
    for (int i = 0; i < FlexNetDestCount; i++)
    {
        const struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[i];
        if (d->rtt >= FLEXNET_RTT_INFINITY) continue;
        if (strcasecmp(d->callsign, base) != 0) continue;
        if (ssid >= 0 && (ssid < d->ssid_lo || ssid > d->ssid_hi)) continue;
        int c = flex_offer_cost(d->rtt, d->via_session_idx,
                                d->callsign, d->ssid_lo, d->ssid_hi);
        if (c < best_cost)
        {
            best = i;
            best_cost = c;
        }
    }
    return best;
}

/* ── On-demand path probing ─────────────────────────────────────────────
 *
 * The background probe walks the destination table round-robin, one per
 * FLEXNET_PATH_PROBE_INTERVAL (60s), so a cold node with ~190
 * destinations needs over three hours to cache every chain. Until a
 * chain is cached we answer nothing, and a peer with no answer cannot
 * render `D <dest>` — observed on IW2OHX-4 2026-09-17: `D DB0FAA`
 * printed `T=19` with no `route:` line while our background probe was
 * still at index 13 of 190. The connect itself worked, because
 * hop-by-hop L2 forwarding needs no full path. So this is a visibility
 * gap, not a routing one.
 *
 * When a peer asks about a destination we have not cached, probe it now
 * so the next query can be answered. Two rate limits, because a sysop
 * sweeping `D` across the table would otherwise turn one keystroke into
 * ~190 probes into the live mesh: at most one on-demand probe every
 * FLEXNET_ONDEMAND_PROBE_GAP seconds, and never the same target twice
 * within FLEXNET_ONDEMAND_PROBE_REPEAT.
 *
 * The recent-target table is deliberately separate from
 * FLEXNET_DEST_ENTRY: route updates memcpy whole entries from the
 * incoming record, which would silently reset a timestamp stored there
 * and defeat the per-target limit. */
#define FLEXNET_ONDEMAND_PROBE_GAP      3
#define FLEXNET_ONDEMAND_PROBE_REPEAT 120
#define FLEXNET_ONDEMAND_RECENT        32

static struct
{
    char   call[20];        /* normalised; ConvFromAX25 can exceed 10 chars */
    time_t probed;
} g_ondemand_recent[FLEXNET_ONDEMAND_RECENT];
static int    g_ondemand_next       = 0;
static time_t g_last_ondemand_probe = 0;

/* Probe `target` now if both rate limits allow. Returns TRUE if a probe
 * was actually sent. Never fails the caller: a declined probe just means
 * the answer arrives via the background walk instead. */
static BOOL flex_ondemand_probe(int dest_idx, const char * target)
{
    time_t now = time(NULL);

    if ((now - g_last_ondemand_probe) < FLEXNET_ONDEMAND_PROBE_GAP)
        return FALSE;

    for (int i = 0; i < FLEXNET_ONDEMAND_RECENT; i++)
    {
        if (!g_ondemand_recent[i].call[0]) continue;
        if (strcasecmp(g_ondemand_recent[i].call, target) != 0) continue;
        if ((now - g_ondemand_recent[i].probed) < FLEXNET_ONDEMAND_PROBE_REPEAT)
            return FALSE;
        break;
    }

    if (dest_idx < 0 || dest_idx >= FlexNetDestCount) return FALSE;

    struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[dest_idx];
    if (flex_send_path_req(dest_idx, d->callsign, d->ssid_lo) != 0)
        return FALSE;       /* no free probe slot — background walk covers it */

    g_last_ondemand_probe = now;
    strncpy(g_ondemand_recent[g_ondemand_next].call, target,
            sizeof(g_ondemand_recent[0].call) - 1);
    g_ondemand_recent[g_ondemand_next].call[
        sizeof(g_ondemand_recent[0].call) - 1] = '\0';
    g_ondemand_recent[g_ondemand_next].probed = now;
    g_ondemand_next = (g_ondemand_next + 1) % FLEXNET_ONDEMAND_RECENT;

    FlexNet_Log("PATH-PROBE-DEMAND: target=%s (peer asked, cache cold)",
                target);
    return TRUE;
}

/* ── FLEXPROBE — sysop path queries ─────────────────────────────────────
 *
 * The answer to a path query arrives seconds after the command has
 * returned, and a production build logs nothing, so the outcome is kept
 * here for `FLEXPROBE` with no argument to show. The ring is separate
 * from FlexNetPathProbes[]: a probe slot is freed the moment it is
 * answered, and the sysop asks afterwards. */
struct FLEXNET_SYSOP_PROBE
{
    BOOL   in_use;
    int    qso;
    int    state;                               /* FLEX_SPROBE_* */
    char   target[FLEXNET_MAX_CALLSIGN + 4];
    char   via[20];
    time_t sent;
    long   elapsed;                             /* seconds to the outcome */
    char   hops[FLEXNET_MAX_PATH_HOPS][FLEXNET_MAX_CALLSIGN];
    int    n_hops;
};

static struct FLEXNET_SYSOP_PROBE FlexNetSysopProbes[FLEXNET_SYSOP_PROBE_RING];
static int    g_sysop_probe_next = 0;
static time_t g_last_sysop_probe = 0;

/*
 * Record a sysop probe that was just sent, overwriting the oldest entry.
 * @return its 1-based ring index, for FLEXNET_PATH_PROBE.sysop_ring
 */
static int flex_sysop_probe_add(const char * target, const char * via,
                                int qso, time_t now)
{
    int i = g_sysop_probe_next;
    g_sysop_probe_next = (g_sysop_probe_next + 1) % FLEXNET_SYSOP_PROBE_RING;

    struct FLEXNET_SYSOP_PROBE * r = &FlexNetSysopProbes[i];
    memset(r, 0, sizeof(*r));
    r->in_use = TRUE;
    r->qso    = qso;
    r->state  = FLEX_SPROBE_PENDING;
    r->sent   = now;
    snprintf(r->target, sizeof(r->target), "%s", target ? target : "");
    snprintf(r->via, sizeof(r->via), "%s", via ? via : "");
    return i + 1;
}

/*
 * Store the outcome of the sysop probe at 1-based `ring`.
 * @note A no-op for 0 (a background probe), for an entry already closed,
 *       and for one reused since by a newer probe (its QSO differs) —
 *       eight sysop probes inside one timeout would otherwise let a late
 *       answer land on the wrong row.
 */
static void flex_sysop_probe_close(int ring, int qso, int state,
                                   const char (*hops)[FLEXNET_MAX_CALLSIGN],
                                   int n_hops, time_t now)
{
    if (ring < 1 || ring > FLEXNET_SYSOP_PROBE_RING) return;
    struct FLEXNET_SYSOP_PROBE * r = &FlexNetSysopProbes[ring - 1];
    if (!r->in_use || r->qso != qso || r->state != FLEX_SPROBE_PENDING)
        return;

    r->state   = state;
    r->elapsed = (long)(now - r->sent);
    r->n_hops  = 0;
    if (!hops) return;
    if (n_hops > FLEXNET_MAX_PATH_HOPS) n_hops = FLEXNET_MAX_PATH_HOPS;
    for (int h = 0; h < n_hops; h++)
    {
        strncpy(r->hops[h], hops[h], FLEXNET_MAX_CALLSIGN - 1);
        r->hops[h][FLEXNET_MAX_CALLSIGN - 1] = '\0';
    }
    r->n_hops = n_hops < 0 ? 0 : n_hops;
}

/*
 * Parse a FLEXPROBE argument: "CALL" or "CALL-SSID", case-insensitive,
 * ended by CR, LF, a space or NUL. Anything after it is ignored, as the
 * D command ignores trailing tokens.
 * @param call     out: upper-cased base callsign, 1..6 letters/digits
 * @param ssid     out: 0..15, or -1 when none was given
 * @return 0 parsed; -1 empty (list the results); -2 malformed
 */
static int flex_parse_probe_target(const char * tail, char * call,
                                   size_t call_len, int * ssid)
{
    if (!call || call_len < 7 || !ssid) return -2;
    call[0] = '\0';
    *ssid = -1;
    if (!tail) return -1;

    while (*tail == ' ') tail++;
    if (*tail == '\0' || *tail == '\r' || *tail == '\n') return -1;

    size_t n = 0;
    while (isalnum((unsigned char)*tail))
    {
        if (n == 6) return -2;
        call[n++] = (char)toupper((unsigned char)*tail++);
    }
    call[n] = '\0';
    if (n == 0) return -2;

    if (*tail == '-')
    {
        tail++;
        int v = 0, digits = 0;
        while (isdigit((unsigned char)*tail))
        {
            if (++digits > 2) return -2;
            v = v * 10 + (*tail++ - '0');
        }
        if (digits == 0 || v > 15) return -2;
        *ssid = v;
    }

    if (*tail != '\0' && *tail != ' ' && *tail != '\r' && *tail != '\n')
        return -2;
    return 0;
}

/* ── Deferred path answers ──────────────────────────────────────────────
 *
 * The on-demand probe fixed "the cache is cold for three hours", but not
 * the request that triggered it. Measured on IW2OHX-4, 2026-09-18:
 *
 *   11:01:32 PATH-PROBE-DEMAND: target=DB0DLG-6 (peer asked, cache cold)
 *   11:01:32 PATH-REQ-NOANSWER: ... [probing now]
 *   11:01:32 PATH-REP-RX: hops=9 target=DB0DLG (0s elapsed)
 *
 * The answer arrived in the same second — just after we had already
 * answered the peer with silence. So `D <dest>` showed no route on the
 * first try and would have worked on the second, while `C <dest>`
 * succeeded either way (hop-by-hop forwarding needs no path). That split
 * is exactly the inconsistency an operator sees.
 *
 * So park the request, and when the reply lands, replay it. Replaying
 * the ORIGINAL frame through flex_handle_path_req() rather than
 * factoring the answer out keeps one code path for both cases: a
 * deferred answer cannot drift from a direct one.
 */
#define FLEXNET_MAX_DEFERRED_REQ   8
#define FLEXNET_DEFERRED_REQ_TTL  20   /* s; probes reply in ~0s or not at all */
#define FLEXNET_DEFERRED_FRAME_MAX 96

struct FLEXNET_DEFERRED_REQ
{
    BOOL          in_use;
    int           peer_idx;
    char          target_base[20];      /* base call, no SSID */
    unsigned char frame[FLEXNET_DEFERRED_FRAME_MAX];
    int           frame_len;
    time_t        parked_at;
};
static struct FLEXNET_DEFERRED_REQ FlexNetDeferred[FLEXNET_MAX_DEFERRED_REQ];

/* Set while replaying, so a replay that still cannot answer parks
   nothing and cannot feed itself. */
static BOOL g_path_replaying = FALSE;

/* Strip "-n" so "DB0DLG-6" matches a probe's base "DB0DLG". */
static void flex_base_call(const char * call, char * out, size_t outsz)
{
    if (!out || outsz == 0) return;
    out[0] = '\0';
    if (!call) return;
    size_t n = 0;
    while (call[n] && call[n] != '-' && n + 1 < outsz) { out[n] = call[n]; n++; }
    out[n] = '\0';
}

static void flex_defer_path_req(int peer_idx, const char * target,
                                const unsigned char * data, int len)
{
    if (g_path_replaying) return;
    if (len <= 0 || len > FLEXNET_DEFERRED_FRAME_MAX) return;
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return;

    time_t now = time(NULL);
    int slot = -1;
    for (int i = 0; i < FLEXNET_MAX_DEFERRED_REQ; i++)
    {
        if (!FlexNetDeferred[i].in_use ||
            (now - FlexNetDeferred[i].parked_at) > FLEXNET_DEFERRED_REQ_TTL)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0) return;               /* all parked and fresh — drop it */

    struct FLEXNET_DEFERRED_REQ * d = &FlexNetDeferred[slot];
    d->in_use    = TRUE;
    d->peer_idx  = peer_idx;
    d->frame_len = len;
    memcpy(d->frame, data, (size_t)len);
    flex_base_call(target, d->target_base, sizeof(d->target_base));
    d->parked_at = now;

    FlexNet_Log("PATH-DEFER: parked %s for peer slot %d (slot %d) — will "
                "answer when the probe replies", d->target_base, peer_idx,
                slot);
}

/* ── CE type-6 traversal forwarding ─────────────────────────────────────
 *
 * A type-6 is not a question put to one node; it is a chain under
 * construction. Captured from PC/Flexnet IW2OHX-12 on 2026-09-18
 * (research/path_query_2026-09-18/TYPE6_IS_A_TRAVERSAL.md):
 *
 *   in   '6' 0x21 "    0" "IW2OHX-4 IW2OHX-12 IR3UGM"
 *   out  '6' 0x22 "    0" "IW2OHX-4 IW2OHX-12 IW2OHX-14 IR3UGM"
 *
 * The node that cannot finish the chain INSERTS its own next hop toward
 * the target immediately before the target, bumps the byte after the
 * type, and passes the type-6 on. The node finally adjacent to the
 * target replies type-7, which travels back down the chain.
 *
 * Why this matters here: answering from our own path cache is a
 * shortcut, and it fails in two ways that forwarding does not. A cached
 * chain longer than 8 digis cannot be answered at all (DB0LHR at 13,
 * DB0ACA-15 at 9), and our own probe times out about 11% of the time
 * (261 replies / 31 timeouts in one process). Forwarding removes both,
 * because then no single node has to know or express the whole path.
 *
 * On the header: we copy the inbound bytes and add 1 to the byte after
 * the type, which is precisely the transformation the capture shows.
 * That byte's exact meaning is NOT settled — `flex_build_path_rep()`
 * treats it as CE_PATH_HOP_BYTE_BASE + n_hops, and the replies we
 * receive do not all fit that reading. Reproducing the observed delta
 * needs no theory, so no theory is assumed. The 5-char QSO field is
 * passed through untouched; the originator uses it to match the reply.
 */
static BOOL flex_forward_path_req(int asker_idx, const char * target,
                                  int dest_idx,
                                  const char * origin,
                                  char hops[][FLEXNET_MAX_CALLSIGN],
                                  int n_hops,
                                  const unsigned char * data, int len)
{
    if (!g_flexnet_path_forward_enabled) return FALSE;

    const int hdr = 2 + CE_PATH_QSO_FIELD_LEN;
    if (len < hdr || n_hops < 1) { g_path_fwd_declined++; return FALSE; }

    /* Which neighbour do we reach the target through? */
    if (dest_idx < 0 || dest_idx >= FlexNetDestCount)
    {
        g_path_fwd_declined++;
        FlexNet_Log("PATH-FWD-DECLINE: target=%s not in our dest table",
                    target);
        return FALSE;
    }
    struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[dest_idx];
    int via = d->via_session_idx;
    if (via < 0 || via >= g_flex_max_sessions || !FlexNetSessions[via].active)
        via = flex_session_for_call(d->via_callsign);
    if (via < 0 || via >= g_flex_max_sessions ||
        !FlexNetSessions[via].active || !FlexNetSessions[via].LINK)
    {
        g_path_fwd_declined++;
        FlexNet_Log("PATH-FWD-DECLINE: target=%s no live session via %s",
                    target, d->via_callsign[0] ? d->via_callsign : "?");
        return FALSE;
    }

    /* Never hand it back to the peer that asked. */
    if (via == asker_idx)
    {
        g_path_fwd_declined++;
        FlexNet_Log("PATH-FWD-DECLINE: target=%s next hop IS the asker",
                    target);
        return FALSE;
    }

    char nexthop[20] = {0};
    flex_sess_peer_call(&FlexNetSessions[via], nexthop, sizeof(nexthop));
    if (!nexthop[0]) { g_path_fwd_declined++; return FALSE; }

    /* Loop guard: if the next hop is already in the chain, this
       traversal has been there. The chain is the only loop information
       the wire carries. */
    if (strcasecmp(origin, nexthop) == 0)
    {
        g_path_fwd_declined++;
        FlexNet_Log("PATH-FWD-DECLINE: target=%s next hop %s is the origin",
                    target, nexthop);
        return FALSE;
    }
    for (int i = 0; i < n_hops; i++)
        if (strcasecmp(hops[i], nexthop) == 0)
        {
            g_path_fwd_declined++;
            FlexNet_Log("PATH-FWD-DECLINE: target=%s next hop %s already in "
                        "chain — loop", target, nexthop);
            return FALSE;
        }

    /* Bound the traversal. The chain length is the only hop limit the
       protocol offers, exactly as with L2 forwarding. */
    if (n_hops + 1 >= FLEXNET_MAX_PATH_HOPS)
    {
        g_path_fwd_declined++;
        FlexNet_Log("PATH-FWD-DECLINE: target=%s chain full (%d hops)",
                    target, n_hops);
        return FALSE;
    }

    /* Rebuild: origin, hops[0..n-2], nexthop, target. */
    unsigned char out[256];
    if ((int)sizeof(out) < hdr) { g_path_fwd_declined++; return FALSE; }
    memcpy(out, data, (size_t)hdr);
    out[1] = (unsigned char)(data[1] + 1);      /* observed delta */

    int pos = hdr;
    const char * parts[FLEXNET_MAX_PATH_HOPS + 2];
    int np = 0;
    parts[np++] = origin;
    for (int i = 0; i < n_hops - 1; i++) parts[np++] = hops[i];
    parts[np++] = nexthop;
    parts[np++] = target;

    for (int i = 0; i < np; i++)
    {
        int hl = (int)strlen(parts[i]);
        int need = (i == 0 ? 0 : 1) + hl;
        if (pos + need + 1 >= (int)sizeof(out))
        {
            g_path_fwd_declined++;
            FlexNet_Log("PATH-FWD-DECLINE: target=%s rebuilt frame too long",
                        target);
            return FALSE;
        }
        if (i > 0) out[pos++] = ' ';
        memcpy(out + pos, parts[i], (size_t)hl);
        pos += hl;
    }
    out[pos++] = '\r';

    flex_send_frame(FlexNetSessions[via].LINK, FLEXNET_PID_CE, out, pos);
    g_path_fwd_sent++;

    FlexNet_Log("PATH-FWD: target=%s -> next=%s (chain %d -> %d hops, "
                "hopbyte 0x%02x -> 0x%02x, %d bytes)",
                target, nexthop, n_hops, np - 1,
                (unsigned)data[1], (unsigned)out[1], pos);
    if (FLEXNET_DEBUG)
        FlexNet_Info("FlexNet: PATH-FWD target=%s via %s (traversal "
                      "forwarded, not answered)", target, nexthop);
    return TRUE;
}

/* Incoming PATH_REQ: reply with type-7 for us AND for transit
 * destinations; drop only when we genuinely cannot answer. */
static void flex_handle_path_req(LINKTABLE * LINK,
                                 struct FLEXNET_SESSION * sess,
                                 unsigned char * data, int len)
{
    int is_reply, qso, trace, hop_count, n_hops;
    char origin[FLEXNET_MAX_CALLSIGN] = {0};
    char hops[FLEXNET_MAX_PATH_HOPS][FLEXNET_MAX_CALLSIGN] = {{0}};

    int rc = flex_parse_path_frame(data, len,
                                   &is_reply, &qso, &trace, &hop_count,
                                   origin, hops, &n_hops);
    if (rc < 0 || is_reply)
    {
        FlexNet_Log("PATH-REQ-DROP: parse failed (len=%d rc=%d)", len, rc);
        flex_parse_note_link(FLEX_PARSE_MALFORMED, LINK, "PATH-REQ", data, len);
        return;
    }

    /* REQ payload layout: hops[0..n_hops-1] are space-separated callsigns
       AFTER the origin. For a fresh REQ, n_hops == 1 (the target). For an
       intermediate-relayed REQ the array contains the accumulated path,
       last element being the target. */
    if (n_hops <= 0)
    {
        FlexNet_Log("PATH-REQ-DROP: no target field");
        flex_parse_note_link(FLEX_PARSE_MALFORMED, LINK, "PATH-REQ", data, len);
        return;
    }
    const char * target = hops[n_hops - 1];

    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: PATH-REQ qso=%d origin=%s target=%s "
                "hop_count=%d (us=%d)",
                qso, origin, target, hop_count, flex_target_is_us(target));

    char mycall_norm[20] = {0};
    ConvFromAX25((unsigned char *)MYCALL, (unsigned char *)mycall_norm);
    { int sl = (int)strlen(mycall_norm);
      while (sl > 0 && mycall_norm[sl-1] == ' ') mycall_norm[--sl] = '\0'; }

    /* Chain we are about to advertise, and the FIRST element is the
       ASKER, not us.
     *
     * Every working type-7 we receive is anchored that way. Frames off
     * the wire, replying to probes WE originated:
     *
     *   '7' 'C' "   51" "IR2UFV IW2OHX-14 IW2OHX-12 IQ2LB-6"
     *   '7' '$' "   41" "IR2UFV IW2OHX-14 HB9ON-15 HB9ON-10"
     *
     * — the chain starts with IR2UFV, the originator of the request. It
     * is also how PC/Flexnet's answers render on IW2OHX-4:
     * `IW2OHX-4 IW2OHX-12 IW2OHX-14 HB9ON-15 VE3MCH-8 VA3BAL-8`, asker
     * first.
     *
     * We used to start at mycall. IW2OHX-4 then received a chain that
     * did not begin with itself, could not anchor it, rendered no
     * `route:` line, and bounced a type-7 straight back at us (logged as
     * PATH-REP-DROP: unsolicited) — observed 2026-09-17 22:07 for
     * target=IR3UHU-1 with a chain well inside the digi limit, so
     * length was not the problem.
     *
     * Our own cache stores the chain with the originator stripped
     * (path_hops = first-hop..target, see flex_handle_path_rep), so the
     * full answer is: asker, us, then the cached chain. */
    const char * reply_hops[FLEXNET_MAX_PATH_HOPS] = { origin, mycall_norm };
    int n_reply = 2;
    int target_us = flex_target_is_us(target);

    /* A local call is one hop beyond us, exactly like a direct peer:
       asker, us, it. The asker digis through us, and L2Code delivers
       the frame here instead of repeating it (FlexNet_IsLocalCall). */
    if (target_us == FLEX_TARGET_LOCAL)
        reply_hops[n_reply++] = target;

    if (!target_us)
    {
        /* TRANSIT PATH ANSWER.
         *
         * This used to drop, and dropping is what broke transit end to
         * end: a peer that has installed a route via us asks us for the
         * hop chain, gets silence, and so can neither render `D <dest>`
         * nor build a connect — observed on IW2OHX-14 2026-09-17 as
         * `D IW2OHX-4` showing `T=3` with no `route:` line, then
         * `C IW2OHX-4` → `link setup (14)... *** link failure`. Only
         * destinations WE announce were affected, because every other
         * destination's request is answered by somebody else. The route
         * advertisement (G1) was fine; the path query was not.
         *
         * We answer from our own resolved path rather than relaying the
         * request, because we already probe destinations ourselves and
         * cache the chain (`path_hops[]`, populated by type-7 replies).
         * Relaying would mean correlating QSO ids across two sessions —
         * real M6 forwarding, worth doing only if a destination we
         * cannot answer for turns up in practice.
         */
        if (!g_flexnet_transit_enabled)
        {
            FlexNet_Log("PATH-REQ-DROP: target=%s not us, transit disabled",
                        target);
            return;
        }

        int di = flex_find_dest_for_target(target);
        if (di < 0)
        {
            FlexNet_Log("PATH-REQ-DROP: target=%s not us and not in our "
                        "dest table", target);
            return;
        }

        struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[di];
        /* path_updated is 0 until a type-7 reply lands, and `now - 0` is
           the epoch — which is how this log came to report
           `age=1789673536s`. Report -1 for "never" instead of a number
           that looks like data. */
        time_t age = d->path_updated ? time(NULL) - d->path_updated : -1;

        /* v2.6 — a direct neighbour is one hop beyond us whatever the
           cache says, and a cached chain that passes through us again is
           a loop. Both were answered from the cache before: IW2OHX-14
           rendered `route: IW2OHX-14 IW2OHX-12 IW2OHX-12 IQ2LB` for the
           IW2OHX-12 RF neighbour IQ2LB (2026-10-08). */
        BOOL cache_unusable = flex_chain_has_call(
            (const char (*)[FLEXNET_MAX_CALLSIGN])d->path_hops, d->path_len,
            mycall_norm) ||
            !flex_chain_ends_at(
            (const char (*)[FLEXNET_MAX_CALLSIGN])d->path_hops, d->path_len,
            d->callsign, d->ssid_lo, d->ssid_hi);
        if (flex_target_is_direct_peer(target))
        {
            reply_hops[n_reply++] = target;
        }
        else if (d->path_len > 0 && d->path_updated && !cache_unusable &&
                 age <= FLEXNET_PATH_CACHE_TTL)
        {
            for (int h = 0; h < d->path_len &&
                            n_reply < FLEXNET_MAX_PATH_HOPS; h++)
            {
                if (!d->path_hops[h][0]) continue;
                reply_hops[n_reply++] = d->path_hops[h];
            }
        }
        else
        {
            /* NEVER answer with a truncated chain.
             *
             * A `via_callsign` fallback was tried here and is actively
             * harmful: on 2026-09-17 it answered IW2OHX-4's query for
             * IR8CSB — four hops away by our own earlier probe — with
             * `hops=2 [IR2UFV IW2OHX-14]`. -4 concluded IR8CSB was one
             * hop beyond us, built the AX.25 two-digi chain
             * `IW2OHX-4* IR2UFV`, we dutifully repeated it, and the
             * fully-repeated frame was then addressed to a station that
             * is not an AXIP peer of ours and went nowhere:
             * `*** link failure with IR8CSB`.
             *
             * Staying silent is strictly better. The peer cannot
             * conclude it may digipeat, so it falls back to a NetROM
             * CREQ, which is the mechanism §6 exists to forward. Our
             * own background probe fills the cache within a probe cycle
             * and the next query is answered in full. A wrong chain is
             * worse than no chain. */
            /* Prefer forwarding: it answers the peer from the node that
               actually knows, so a probe timeout here stops mattering.
               Only fall back to probe-and-park when forwarding is off or
               declines. */
            BOOL fwd = flex_forward_path_req((int)(sess - FlexNetSessions),
                                             target, di, origin, hops,
                                             n_hops, data, len);
            BOOL probed = FALSE;
            if (!fwd)
            {
                probed = flex_ondemand_probe(di, target);
                if (probed)
                    flex_defer_path_req((int)(sess - FlexNetSessions), target,
                                        data, len);
            }
            FlexNet_Log("PATH-REQ-NOANSWER: target=%s reachable via %s but "
                        "no cached chain (path_len=%d age=%lds) — staying "
                        "silent rather than answering a truncated path"
                        "%s",
                        target,
                        d->via_callsign[0] ? d->via_callsign : "?",
                        d->path_len, (long)age,
                        fwd ? " [traversal forwarded]"
                            : (probed ? " [probing now]" : ""));
            return;
        }
    }

    /* A chain that is TOO LONG is as wrong as a truncated one.
     *
     * reply_hops is [us, ...path..., target]; the asking peer turns all
     * but the final entry into digipeaters, so it needs n_reply-1 of
     * them. AX.25 holds 8. On 2026-09-17 we answered IW2OHX-4's query
     * for DB0ALG with hops=11 — ten digis — and -4, unable to express
     * that address field, rendered no `route:` line and failed the
     * connect: `link setup (4)... *** link failure with DB0ALG`. The
     * identical connect succeeded eighteen minutes later, when an empty
     * cache made us stay silent and -4 fell back to the two-digi chain
     * `IW2OHX-4* IR2UFV` that FlexNet_L2Transit() then extended one hop
     * at a time — across ten hops.
     *
     * That is the whole point of hop-by-hop rewriting: no node needs the
     * full path, so supplying an unusable one replaces a mechanism that
     * works with one that cannot. Our own background probe is what fills
     * the cache and triggers this, so the failure appears per
     * destination, after each is probed, on a node that still looks
     * healthy.
     *
     * Cap on the port we would answer over, as FlexNet_L2Transit() does.
     * We cannot know the ASKING peer's PORTMAXDIGIS, so the AX.25
     * ceiling is the only defensible bound. */
    /* Endpoints are not digipeaters: reply_hops[0] is the asker and the
       last entry is the target, so the chain it must repeat through is
       everything between them. */
    int reply_digis = n_reply - 2;
    int digi_cap = (LINK->LINKPORT && LINK->LINKPORT->PORTMAXDIGIS)
                       ? LINK->LINKPORT->PORTMAXDIGIS
                       : FLEXNET_L2_MAX_DIGIS;
    if (digi_cap > FLEXNET_L2_MAX_DIGIS) digi_cap = FLEXNET_L2_MAX_DIGIS;

    if (reply_digis > digi_cap)
    {
        FlexNet_Log("PATH-REQ-TOOLONG: target=%s chain needs %d digis > "
                    "cap %d — staying silent so the peer falls back to "
                    "hop-by-hop L2 forwarding, which carries it",
                    target, reply_digis, digi_cap);
        if (FLEXNET_DEBUG)
            FlexNet_Info("FlexNet: PATH-REQ-TOOLONG target=%s digis=%d "
                         "cap=%d — silent (L2 transit carries it)",
                         target, reply_digis, digi_cap);

        /* We cannot express this chain, but we do not have to: hand the
           traversal on and let the node adjacent to the target answer.
           That is the whole point of forwarding — no single node has to
           express a path it cannot carry. */
        (void)flex_forward_path_req((int)(sess - FlexNetSessions), target,
                                    flex_find_dest_for_target(target),
                                    origin, hops, n_hops, data, len);
        return;
    }

    unsigned char reply[256];
    int rlen = flex_build_path_rep(reply, sizeof(reply), qso, trace,
                                   reply_hops, n_reply);
    if (rlen <= 0)
    {
        FlexNet_Log("PATH-REQ-DROP: build_rep failed (n_hops=%d)", n_reply);
        return;
    }
    flex_send_frame(LINK, FLEXNET_PID_CE, reply, rlen);
    {
        char chain[160] = {0};
        for (int h = 0; h < n_reply; h++)
        {
            if (h) strncat(chain, " ", sizeof(chain) - strlen(chain) - 1);
            strncat(chain, reply_hops[h], sizeof(chain) - strlen(chain) - 1);
        }
        FlexNet_Log("PATH-REP-TX: -> origin=%s qso=%d trace=%d target=%s "
                    "hops=%d [%s] (%d bytes)",
                    origin, qso, trace, target, n_reply, chain, rlen);
    }
}

/* Relay a type-7 answer one hop back toward the station that asked.
 *
 * Returns TRUE if the frame was passed on. The chain identifies the path
 * completely, so "who asked" is whoever sits immediately before us in
 * it — no per-traversal state. If we are the first element the answer is
 * ours to keep, and if we are absent the frame is not ours at all. */
static BOOL flex_relay_path_rep(const char * origin,
                                char hops[][FLEXNET_MAX_CALLSIGN],
                                int n_hops,
                                const unsigned char * data, int len)
{
    if (!g_flexnet_path_forward_enabled) return FALSE;
    if (n_hops < 1 || len <= 0) return FALSE;

    char mycall[20] = {0};
    ConvFromAX25((unsigned char *)MYCALL, (unsigned char *)mycall);
    { int sl = (int)strlen(mycall);
      while (sl > 0 && mycall[sl-1] == ' ') mycall[--sl] = '\0'; }
    if (!mycall[0]) return FALSE;

    /* Walk the chain as [origin, hops[0..n-1]] and locate ourselves. */
    if (strcasecmp(origin, mycall) == 0)
        return FALSE;                   /* we are the originator — keep it */

    int me = -1;
    for (int i = 0; i < n_hops; i++)
        if (strcasecmp(hops[i], mycall) == 0) { me = i; break; }
    if (me < 0) return FALSE;           /* not in this chain */

    const char * prev = (me == 0) ? origin : hops[me - 1];
    int via = flex_session_for_call(prev);
    if (via < 0 || !FlexNetSessions[via].active || !FlexNetSessions[via].LINK)
    {
        FlexNet_Log("PATH-REP-RELAY-DECLINE: prev hop %s has no live "
                    "session", prev);
        return FALSE;
    }

    flex_send_frame(FlexNetSessions[via].LINK, FLEXNET_PID_CE,
                    (unsigned char *)data, len);
    g_path_rep_relayed++;
    FlexNet_Log("PATH-REP-RELAY: answer for chain origin=%s passed back to "
                "%s (we are hop %d of %d, %d bytes)",
                origin, prev, me + 1, n_hops, len);
    return TRUE;
}

/* Incoming PATH_REP: match QSO to pending probe, populate path cache. */
/* Does a path chain contain `call` (case-insensitive, exact SSID)? */
static BOOL flex_chain_has_call(const char chain[][FLEXNET_MAX_CALLSIGN],
                                int n, const char * call)
{
    if (!call || !call[0]) return FALSE;
    for (int i = 0; i < n && i < FLEXNET_MAX_PATH_HOPS; i++)
        if (chain[i][0] && strcasecmp(chain[i], call) == 0) return TRUE;
    return FALSE;
}

static void flex_handle_path_rep(LINKTABLE * LINK,
                                 struct FLEXNET_SESSION * sess,
                                 unsigned char * data, int len)
{
    (void)sess;
    int is_reply, qso, trace, hop_count, n_hops;
    char origin[FLEXNET_MAX_CALLSIGN] = {0};
    char hops[FLEXNET_MAX_PATH_HOPS][FLEXNET_MAX_CALLSIGN] = {{0}};

    int rc = flex_parse_path_frame(data, len,
                                   &is_reply, &qso, &trace, &hop_count,
                                   origin, hops, &n_hops);
    if (rc < 0 || !is_reply)
    {
        FlexNet_Log("PATH-REP-DROP: parse failed (len=%d rc=%d)", len, rc);
        flex_parse_note_link(FLEX_PARSE_MALFORMED, LINK, "PATH-REP", data, len);
        return;
    }

    /* Find matching pending probe */
    int slot = -1;
    for (int i = 0; i < FLEXNET_MAX_PATH_PROBES; i++)
    {
        if (FlexNetPathProbes[i].active &&
            FlexNetPathProbes[i].qso == qso)
        {
            slot = i;
            break;
        }
    }
    if (slot < 0)
    {
        /* Not a reply to a probe of ours. It may still be the answer to
           a traversal we FORWARDED, on its way back to whoever asked —
           so relay it before calling it unsolicited.
         *
         * The frame is self-describing: the chain is
         * [origin, ...hops..., target], so find our own callsign in it
         * and pass the frame to the element before us. No reverse-path
         * state is needed, which is the nice property of this design.
         *
         * Forwarded unchanged. The capture shows the ANSWERING node
         * bumping the byte after the type once; there is no evidence of
         * relays bumping it again, so nothing is invented here. */
        if (flex_relay_path_rep(origin, hops, n_hops, data, len))
            return;

        FlexNet_Log("PATH-REP-DROP: unsolicited qso=%d origin=%s hops=%d",
                    qso, origin, n_hops);
        return;
    }

    struct FLEXNET_PATH_PROBE * probe = &FlexNetPathProbes[slot];
    probe->got_reply       = TRUE;
    probe->reply_hop_count = n_hops;
    for (int h = 0; h < n_hops && h < FLEXNET_MAX_PATH_HOPS; h++)
        strncpy(probe->reply_hops[h], hops[h], FLEXNET_MAX_CALLSIGN - 1);

    /* v2.6 — a chain that passes through us again is a loop, not a path:
       a neighbour asked about a destination it reaches through US answers
       with us in the chain (IW2OHX-14 answered IW2OHX-12's query for its
       own RF neighbour IQ2LB with [IW2OHX-12 IQ2LB]). Caching it made us
       serve that loop to every asker. Keep the old cache entry instead. */
    char mycall_s[20] = {0};
    flex_normalize_callsign((unsigned char *)MYCALL, mycall_s,
                            sizeof(mycall_s));
    BOOL loops = flex_chain_has_call(
        (const char (*)[FLEXNET_MAX_CALLSIGN])hops, n_hops, mycall_s);
    if (loops)
        FlexNet_Log("PATH-REP-LOOP: qso=%d target=%s chain passes through "
                    "us — not cached", qso, probe->target_call);

    /* A chain must end at the destination it answers for. IR2UFV cached
       [IW2OHX-13] as its path to IW2OHX-12 after -13 answered as if it
       were the target, and then served it (2026-10-08). */
    BOOL wrong_end = FALSE;
    if (!loops && probe->dest_index >= 0 &&
        probe->dest_index < FlexNetDestCount)
    {
        const struct FLEXNET_DEST_ENTRY * pd =
            &FlexNetDests[probe->dest_index];
        wrong_end = !flex_chain_ends_at(
            (const char (*)[FLEXNET_MAX_CALLSIGN])hops, n_hops,
            pd->callsign, pd->ssid_lo, pd->ssid_hi);
        if (wrong_end)
            FlexNet_Log("PATH-REP-WRONG-END: qso=%d target=%s chain ends at "
                        "%s — not cached", qso, probe->target_call,
                        n_hops > 0 ? hops[n_hops - 1] : "(empty)");
    }

    /* Populate destination's path cache. */
    if (!loops && !wrong_end &&
        probe->dest_index >= 0 && probe->dest_index < FlexNetDestCount)
    {
        struct FLEXNET_DEST_ENTRY * dest = &FlexNetDests[probe->dest_index];
        dest->path_len = n_hops;
        for (int h = 0; h < n_hops && h < FLEXNET_MAX_PATH_HOPS; h++)
            strncpy(dest->path_hops[h], hops[h],
                    FLEXNET_MAX_CALLSIGN - 1);
        dest->path_updated = time(NULL);
        g_path_cache_dirty = 1;   /* trigger persist on next save tick */
    }

    FlexNet_Log("PATH-REP-RX: qso=%d origin=%s hops=%d target=%s "
                "(matched slot=%d, %lds elapsed)",
                qso, origin, n_hops, probe->target_call, slot,
                (long)(time(NULL) - probe->sent_time));

    flex_sysop_probe_close(probe->sysop_ring, qso,
                           loops ? FLEX_SPROBE_LOOP
                                 : (wrong_end ? FLEX_SPROBE_WRONG_END
                                              : FLEX_SPROBE_ANSWERED),
                           (const char (*)[FLEXNET_MAX_CALLSIGN])hops,
                           n_hops, time(NULL));

    /* Clear pending */
    probe->active = FALSE;
    probe->qso    = 0;

    /* The cache for this target is now warm. If a peer asked about it
       while it was cold, answer that original request now by replaying
       its frame — see the Deferred path answers block. Without this the
       peer's first `D <dest>` renders no route even though the answer
       arrived milliseconds later. */
    {
        char base[20] = {0};
        flex_base_call(probe->target_call, base, sizeof(base));
        time_t now = time(NULL);

        for (int i = 0; i < FLEXNET_MAX_DEFERRED_REQ; i++)
        {
            struct FLEXNET_DEFERRED_REQ * d = &FlexNetDeferred[i];
            if (!d->in_use) continue;
            if ((now - d->parked_at) > FLEXNET_DEFERRED_REQ_TTL)
            {
                d->in_use = FALSE;      /* stale — the probe never answered */
                continue;
            }
            if (strcasecmp(d->target_base, base) != 0) continue;

            struct FLEXNET_SESSION * psess = &FlexNetSessions[d->peer_idx];
            /* Consume the entry BEFORE replaying: the replay must not be
               able to re-park or re-enter this one. */
            d->in_use = FALSE;
            if (!psess->active || !psess->LINK) continue;

            unsigned char copy[FLEXNET_DEFERRED_FRAME_MAX];
            int clen = d->frame_len;
            memcpy(copy, d->frame, (size_t)clen);

            FlexNet_Log("PATH-DEFER-REPLAY: answering parked request for %s "
                        "to peer slot %d", base, d->peer_idx);

            g_path_replaying = TRUE;
            flex_handle_path_req(psess->LINK, psess, copy, clen);
            g_path_replaying = FALSE;
        }
    }
}

/* The session a path probe for `target` ("CALL-n") goes out on: the
   destination's chosen neighbour, healed from via_callsign when the index
   was cleared by a session death, else the target itself when it is a
   direct neighbour. -1 when none applies. */
static int flex_probe_session(int dest_idx, const char * target)
{
    if (dest_idx >= 0 && dest_idx < FlexNetDestCount)
    {
        struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[dest_idx];
        int vidx = d->via_session_idx;
        if (vidx >= 0 && vidx < g_flex_max_sessions &&
            FlexNetSessions[vidx].active && FlexNetSessions[vidx].LINK)
            return vidx;
        if (d->via_callsign[0])
        {
            int healed = flex_session_for_call(d->via_callsign);
            if (healed >= 0 && FlexNetSessions[healed].LINK)
            {
                d->via_session_idx = healed;
                return healed;
            }
        }
    }

    /* "CALL-0" is "CALL"; session peers are stored without "-0". */
    char t[20] = {0};
    if (!target) return -1;
    strncpy(t, target, sizeof(t) - 1);
    size_t tl = strlen(t);
    if (tl > 2 && strcmp(t + tl - 2, "-0") == 0) t[tl - 2] = '\0';
    int direct = flex_session_for_call(t);
    if (direct >= 0 && FlexNetSessions[direct].LINK) return direct;
    return -1;
}

/* Allocate a fresh QSO, send PATH_REQ via flex_probe_session().
   Returns 0 on success, -1 on error or when no neighbour fits. */
static int flex_send_path_req(int dest_idx,
                              const char * target_call, int target_ssid)
{
    return flex_send_path_req_ex(dest_idx, target_call, target_ssid,
                                 NULL, NULL, 0) == 0 ? 0 : -1;
}

/*
 * flex_send_path_req() for a caller that reports why it failed.
 * @param slot_out  FlexNetPathProbes[] slot used, when non-NULL
 * @param via_out   the neighbour asked, when non-NULL
 * @return 0 sent; FLEX_PROBE_ERR_FULL every slot pending;
 *         FLEX_PROBE_ERR_NO_NBR no neighbour carries the destination;
 *         FLEX_PROBE_ERR_BUILD no free QSO or the frame did not fit
 */
static int flex_send_path_req_ex(int dest_idx,
                                 const char * target_call, int target_ssid,
                                 int * slot_out, char * via_out,
                                 size_t via_len)
{
    /* Find a free probe slot */
    struct FLEXNET_PATH_PROBE * probe = NULL;
    int slot = -1;
    for (int i = 0; i < FLEXNET_MAX_PATH_PROBES; i++)
    {
        if (!FlexNetPathProbes[i].active)
        {
            probe = &FlexNetPathProbes[i];
            slot = i;
            break;
        }
    }
    if (!probe) return FLEX_PROBE_ERR_FULL;

    /* Build target string with SSID suffix. */
    char target_full[FLEXNET_MAX_CALLSIGN + 4];
    if (target_ssid >= 0)
        snprintf(target_full, sizeof(target_full), "%s-%d",
                 target_call, target_ssid);
    else
        snprintf(target_full, sizeof(target_full), "%s", target_call);

    /* Route the probe through the neighbour the D-table picked for this
       destination. No resolvable neighbour means no probe: the first
       active session used to stand in, and a neighbour that is not on
       the path either answers wrongly or not at all — IR2UFV sent its
       probe for its own neighbour IW2OHX-12 to IW2OHX-13 (2026-10-08). */
    int vidx = flex_probe_session(dest_idx, target_full);
    if (vidx < 0) return FLEX_PROBE_ERR_NO_NBR;
    struct FLEXNET_SESSION * sess = &FlexNetSessions[vidx];

    /* Allocate fresh non-zero QSO not currently in use. */
    int qso = 0;
    for (int tries = 0; tries < 65536; tries++)
    {
        g_path_qso_counter++;
        if (g_path_qso_counter == 0) g_path_qso_counter = 1;
        int candidate = (int)g_path_qso_counter;
        int collision = 0;
        for (int j = 0; j < FLEXNET_MAX_PATH_PROBES; j++)
        {
            if (FlexNetPathProbes[j].active &&
                FlexNetPathProbes[j].qso == candidate)
            { collision = 1; break; }
        }
        if (!collision) { qso = candidate; break; }
    }
    if (qso == 0) return FLEX_PROBE_ERR_BUILD;

    /* Our origin: normalised MYCALL. */
    char mycall_norm[20] = {0};
    ConvFromAX25(MYCALL, mycall_norm);
    { int sl = (int)strlen(mycall_norm);
      while (sl > 0 && mycall_norm[sl-1] == ' ') mycall_norm[--sl] = '\0'; }

    /* Next-hop callsign: the FlexNet neighbour we're sending the REQ to.
       Required for xnet-compatible wire format (it expects each forwarder
       to name its next-hop in the body so the path accumulates as the
       frame propagates). */
    char next_hop[20] = {0};
    ConvFromAX25(sess->LINK->LINKCALL, next_hop);
    { int sl = (int)strlen(next_hop);
      while (sl > 0 && next_hop[sl-1] == ' ') next_hop[--sl] = '\0'; }

    unsigned char frame[128];
    int flen = flex_build_path_req(frame, sizeof(frame), qso, 0,
                                   mycall_norm, next_hop, target_full);
    if (flen <= 0) return FLEX_PROBE_ERR_BUILD;
    flex_send_frame(sess->LINK, FLEXNET_PID_CE, frame, flen);

    /* Record pending probe. */
    memset(probe, 0, sizeof(*probe));
    probe->active        = TRUE;
    probe->qso           = qso;
    probe->trace         = 0;
    strncpy(probe->target_call, target_call, FLEXNET_MAX_CALLSIGN - 1);
    probe->target_ssid   = target_ssid;
    probe->dest_index    = dest_idx;
    probe->sent_time     = time(NULL);
    probe->got_reply     = FALSE;

    FlexNet_Log("PATH-REQ-TX: -> origin=%s next=%s target=%s qso=%d slot=%d "
                "(%d bytes)",
                mycall_norm, next_hop, target_full, qso, slot, flen);
    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: PATH-REQ-TX next=%s target=%s qso=%d",
                next_hop, target_full, qso);
    if (slot_out) *slot_out = slot;
    if (via_out && via_len > 0)
        snprintf(via_out, via_len, "%s", next_hop);
    return 0;
}

/* ── On-disk path cache (v2.x item #1) ────────────────────────────────── */
/*
 * File format (text, line-oriented, one destination per line):
 *
 *   # linbpq-flexnet path cache v1
 *   <call> <ssid_lo> <ssid_hi> <path_updated> <path_len> <hop1> [<hop2> ...]
 *
 * Lines starting with '#' are comments. Entries with path_len < 1 are
 * skipped. Loader merges into an existing FlexNetDests[] slot when the
 * (call, ssid_lo, ssid_hi) tuple already exists, otherwise creates a
 * placeholder slot with rtt=FLEXNET_RTT_INFINITY — the next
 * CE-COMPACT-BATCH from a peer promotes that slot to reachable while
 * leaving the cached path intact.
 *
 * Save is gated on a dirty flag set whenever flex_handle_path_rep
 * updates a cache row; that bounds the disk-write rate to one write
 * per FLEXNET_PATH_CACHE_SAVE_INTERVAL even if many probes land.
 */

/*
 * Move `from` over `to`, replacing `to` if it exists.
 * @return 0 on success; on failure the negated OS error code
 *         (errno on POSIX, GetLastError() on Windows).
 * @note POSIX rename() replaces an existing target atomically. Windows
 *       rename() fails with EEXIST instead, so on the Windows build the
 *       path cache was written once and never refreshed.
 */
static int flex_replace_file(const char * from, const char * to)
{
#ifdef WIN32
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return 0;
    return -(int)GetLastError();
#else
    if (rename(from, to) == 0)
        return 0;
    return -errno;
#endif
}

static int flex_path_cache_save(void)
{
    FILE * fp = fopen(FLEXNET_PATH_CACHE_FILE ".tmp", "w");
    if (!fp)
    {
        FlexNet_Log("PATH-CACHE-SAVE: fopen failed errno=%d (%s)",
                    errno, strerror(errno));
        return -1;
    }
    fprintf(fp, "# linbpq-flexnet path cache v1\n");
    fprintf(fp, "# format: call ssid_lo ssid_hi path_updated path_len hop1 hop2 ...\n");

    time_t now = time(NULL);
    int written = 0;
    for (int i = 0; i < FlexNetDestCount; i++)
    {
        struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[i];
        if (e->path_len <= 0) continue;
        if (e->callsign[0] == '\0') continue;
        if ((now - e->path_updated) >= FLEXNET_PATH_CACHE_PERSIST_TTL) continue;

        fprintf(fp, "%s %d %d %ld %d",
                e->callsign, e->ssid_lo, e->ssid_hi,
                (long)e->path_updated, e->path_len);
        for (int h = 0; h < e->path_len && h < FLEXNET_MAX_PATH_HOPS; h++)
        {
            if (e->path_hops[h][0])
                fprintf(fp, " %s", e->path_hops[h]);
        }
        fputc('\n', fp);
        written++;
    }

    if (fflush(fp) != 0 || fclose(fp) != 0)
    {
        FlexNet_Log("PATH-CACHE-SAVE: flush/close failed errno=%d", errno);
        unlink(FLEXNET_PATH_CACHE_FILE ".tmp");
        return -1;
    }
    int rc = flex_replace_file(FLEXNET_PATH_CACHE_FILE ".tmp",
                               FLEXNET_PATH_CACHE_FILE);
    if (rc != 0)
    {
        FlexNet_Log("PATH-CACHE-SAVE: replace failed error=%d", -rc);
        unlink(FLEXNET_PATH_CACHE_FILE ".tmp");
        return -1;
    }

    FlexNet_Log("PATH-CACHE-SAVE: wrote %d entries to %s",
                written, FLEXNET_PATH_CACHE_FILE);
    if (FLEXNET_DEBUG)
        FlexNet_Info("FlexNet: path cache saved (%d entries)", written);
    return written;
}

static int flex_path_cache_load(void)
{
    FILE * fp = fopen(FLEXNET_PATH_CACHE_FILE, "r");
    if (!fp)
    {
        if (errno != ENOENT)
            FlexNet_Log("PATH-CACHE-LOAD: fopen failed errno=%d (%s)",
                        errno, strerror(errno));
        return 0;
    }

    char line[1024];
    int loaded = 0, skipped_stale = 0, skipped_bad = 0;
    time_t now = time(NULL);

    while (fgets(line, sizeof(line), fp))
    {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\0') continue;

        char call[FLEXNET_MAX_CALLSIGN] = {0};
        int  ssid_lo = 0, ssid_hi = 0, path_len = 0;
        long path_updated = 0;
        int  consumed = 0;
        if (sscanf(line, "%15s %d %d %ld %d%n",
                   call, &ssid_lo, &ssid_hi,
                   &path_updated, &path_len, &consumed) < 5)
        {
            skipped_bad++;
            continue;
        }
        if (path_len < 1 || path_len > FLEXNET_MAX_PATH_HOPS)
        {
            skipped_bad++;
            continue;
        }
        if ((now - (time_t)path_updated) >= FLEXNET_PATH_CACHE_PERSIST_TTL)
        {
            skipped_stale++;
            continue;
        }

        /* Parse path_len hop callsigns after the consumed prefix */
        char hops[FLEXNET_MAX_PATH_HOPS][FLEXNET_MAX_CALLSIGN] = {{0}};
        int  n_parsed = 0;
        const char * p = line + consumed;
        while (n_parsed < path_len)
        {
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\n' || *p == '\0') break;
            int hi = 0;
            while (*p && *p != ' ' && *p != '\t' &&
                   *p != '\n' && hi < FLEXNET_MAX_CALLSIGN - 1)
            {
                hops[n_parsed][hi++] = *p++;
            }
            hops[n_parsed][hi] = '\0';
            n_parsed++;
        }
        if (n_parsed != path_len)
        {
            skipped_bad++;
            continue;
        }
        /* v2.6 — a chain through ourselves is a loop saved before
           flex_handle_path_rep refused to cache one; drop it. */
        {
            char me[20] = {0};
            flex_normalize_callsign((unsigned char *)MYCALL, me, sizeof(me));
            if (flex_chain_has_call(
                    (const char (*)[FLEXNET_MAX_CALLSIGN])hops, n_parsed, me))
            {
                skipped_bad++;
                continue;
            }
        }
        /* ...and one that does not end at its destination was a wrong
           answer saved before flex_handle_path_rep checked for it. */
        if (!flex_chain_ends_at((const char (*)[FLEXNET_MAX_CALLSIGN])hops,
                                n_parsed, call, ssid_lo, ssid_hi))
        {
            skipped_bad++;
            continue;
        }

        /* Locate existing slot or allocate placeholder */
        int idx = flex_find_dest(call, ssid_lo, ssid_hi);
        if (idx < 0)
        {
            if (FlexNetDestCount >= g_flex_max_dests)
            {
                skipped_bad++;
                continue;
            }
            idx = FlexNetDestCount++;
            struct FLEXNET_DEST_ENTRY * ne = &FlexNetDests[idx];
            memset(ne, 0, sizeof(*ne));
            strncpy(ne->callsign, call, FLEXNET_MAX_CALLSIGN - 1);
            ne->ssid_lo = ssid_lo;
            ne->ssid_hi = ssid_hi;
            ne->rtt     = FLEXNET_RTT_INFINITY;
            ne->via_session_idx = -1;   /* will be set by next CE-COMPACT-BATCH */
        }
        struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[idx];
        e->path_len     = path_len;
        e->path_updated = (time_t)path_updated;
        for (int h = 0; h < path_len; h++)
            strncpy(e->path_hops[h], hops[h], FLEXNET_MAX_CALLSIGN - 1);
        loaded++;
    }
    fclose(fp);

    FlexNet_Log("PATH-CACHE-LOAD: loaded=%d stale=%d bad=%d from %s",
                loaded, skipped_stale, skipped_bad,
                FLEXNET_PATH_CACHE_FILE);
    if (FLEXNET_DEBUG)
        FlexNet_Info("FlexNet: path cache loaded (%d entries, %d stale, %d bad)",
                      loaded, skipped_stale, skipped_bad);
    return loaded;
}

/* ── D Command: Detail View ─────────────────────────────────────────── */

static int flex_dest_shown_cost(const struct FLEXNET_DEST_ENTRY * e)
{
    return flex_offer_cost(e->rtt, e->via_session_idx,
                           e->callsign, e->ssid_lo, e->ssid_hi);
}

static void flex_show_dest_detail(TRANSPORTENTRY * Session,
    char ** Bufferptr_p, int dest_idx,
    const char * query_call, int query_ssid)
{
    struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[dest_idx];

    *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p,
        "*** %s  (%d-%d) T=%d\r",
        e->callsign, e->ssid_lo, e->ssid_hi, flex_dest_shown_cost(e));

    /* Check for cached path. One that runs through us again is a loop
       (v2.6) and is not shown; the synthesized route below is. */
    time_t now = time(NULL);
    char me[20] = {0};
    flex_normalize_callsign((unsigned char *)MYCALL, me, sizeof(me));
    if (e->path_len > 0 &&
        (now - e->path_updated) < FLEXNET_PATH_CACHE_TTL &&
        !flex_chain_has_call(
            (const char (*)[FLEXNET_MAX_CALLSIGN])e->path_hops, e->path_len,
            me) &&
        flex_chain_ends_at(
            (const char (*)[FLEXNET_MAX_CALLSIGN])e->path_hops, e->path_len,
            e->callsign, e->ssid_lo, e->ssid_hi) &&
        (!e->via_callsign[0] ||
         flex_same_station(e->path_hops[0], e->via_callsign)))
    {
        /* v2.15: a chain that leaves by another neighbour than the
           current next hop was cached before the route moved (-4 showed
           `IW2OHX-14 T=1` via IQ2LB, probed while the -14 link was still
           down after a restart); the synthesized route is the true one. */
        /* Show cached path. PATH_REP from xnet does not include the
           originator in the hop list (we were the originator), so prepend
           MYCALL to match xnet's own D-command display convention. */
        char mycall_norm[20] = {0};
        ConvFromAX25(MYCALL, mycall_norm);
        { int sl = (int)strlen(mycall_norm);
          while (sl > 0 && mycall_norm[sl-1] == ' ') mycall_norm[--sl] = '\0'; }

        *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p,
            "*** route: %s", mycall_norm);
        for (int h = 0; h < e->path_len; h++)
            *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p,
                " %s", e->path_hops[h]);
        *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p, "\r");
    }
    else
    {
        /* No cached PATH_REP data (path_hops[] empty or stale).
           Synthesize a path from our local D-table.

           Algorithm: render `<MYCALL> <via_callsign> <target>`.
           That's 3 callsigns when via_callsign != target (relayed),
           or 2 when via_callsign == target (direct neighbor).

           This is a PARTIAL path, and it is DISPLAY ONLY — never
           answer a peer with it (see flex_handle_path_req).

           An earlier version of this comment claimed our background
           PATH_REQ probes receive no replies. That was false: the log
           holds 185 `PATH_REP from IW2OHX-14` and 39 from IW2OHX-12.
           Replies arrive in volume, and the cached-path branch above
           does populate — which is exactly how we came to answer a
           peer with an 11-hop chain it could not carry. */
        char mycall_norm[20] = {0};
        ConvFromAX25(MYCALL, mycall_norm);
        { int sl = (int)strlen(mycall_norm);
          while (sl > 0 && mycall_norm[sl-1] == ' ') mycall_norm[--sl] = '\0'; }

        /* v2.10 — compare whole stations, not strings: the row holds the
           base call ("IW2OHX", 14-14) and the neighbour "IW2OHX-14", so
           the old strcasecmp never matched and `D IW2OHX-14` printed
           `route: IW2OHX-13 IW2OHX-14 IW2OHX-14`. Display only — the
           connect path (Cmd.c) compares full AX.25 calls already. */
        char target[24] = {0};
        flex_detail_target(e, query_ssid, target, sizeof(target));

        *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p,
            "*** route: %s", mycall_norm);
        if (e->via_callsign[0] &&
            !flex_same_station(e->via_callsign, target))
        {
            *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p,
                " %s", e->via_callsign);
        }
        *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p, " %s\r", target);
    }
}

/* ── D <call> * — per-neighbour view (v2.11) ─────────────────────────── */

/* Compact age for a D * cell: 42s, 3m05s, 2h10m, 4d03h. */
static void flex_dest_age(long secs, char * buf, size_t buflen)
{
    if (secs < 0) secs = 0;
    if (secs < 60)
        snprintf(buf, buflen, "%lds", secs);
    else if (secs < 3600)
        snprintf(buf, buflen, "%ldm%02lds", secs / 60, secs % 60);
    else if (secs < 86400)
        snprintf(buf, buflen, "%ldh%02ldm", secs / 3600, (secs % 3600) / 60);
    else
        snprintf(buf, buflen, "%ldd%02ldh", secs / 86400,
                 (secs % 86400) / 3600);
}

/* One row of `D <call> *`. The first two columns are (X)Net's layout,
 * fitted to live output of `D <call> *` on (X)Net 1.39 (2026-11-17):
 * 4 spaces, neighbour %-9s, value %6d — positive = the cost that
 * neighbour offers (as received, '+' penalty included: a `+` link showed
 * 2001 for an offer of 1), negative = what this node last advertised to
 * a neighbour that offers nothing. The rest is ours: '*' on the current
 * next hop, then both directions with their age.
 * rx / tx < 0 = none. */
static void flex_dest_alt_row(char * buf, size_t buflen, const char * peer,
                              int rx, long rx_age, int tx, long tx_age,
                              BOOL next_hop)
{
    char val[16], rxc[32], txc[32], age[16];

    if (rx >= 0)
        snprintf(val, sizeof(val), "%6d", rx);
    else if (tx >= 0)
        snprintf(val, sizeof(val), "%6d", -tx);
    else
        snprintf(val, sizeof(val), "%6s", "-");

    if (rx >= 0)
    {
        flex_dest_age(rx_age, age, sizeof(age));
        snprintf(rxc, sizeof(rxc), "%d %s", rx, age);
    }
    else
        snprintf(rxc, sizeof(rxc), "-");

    if (tx >= 0)
    {
        flex_dest_age(tx_age, age, sizeof(age));
        snprintf(txc, sizeof(txc), "%d %s", tx, age);
    }
    else
        snprintf(txc, sizeof(txc), "-");

    snprintf(buf, buflen, "    %-9s%s %c rx %-14s tx %s",
             peer, val, next_hop ? '*' : ' ', rxc, txc);
}

/* `D <call> *`: for one destination, every FlexNet neighbour's offer
 * (learned[]) and what this node last told it (advertised[]). A routing
 * disagreement between two nodes is visible here from one end. */
static void flex_show_dest_alts(TRANSPORTENTRY * Session,
    char ** Bufferptr_p, int dest_idx, BOOL sysop)
{
    const struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[dest_idx];
    time_t now = time(NULL);
    int shown = 0;

    *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p,
        "*** %s  (%d-%d) T=%d\r",
        e->callsign, e->ssid_lo, e->ssid_hi, flex_dest_shown_cost(e));

    for (int si = 0; si < g_flex_max_sessions; si++)
    {
        const struct FLEXNET_SESSION * sess = &FlexNetSessions[si];
        if (!sess->active || !sess->LINK) continue;
        if (!sysop && (flex_sess_link_opts(si) & FLEX_LOPT_HIDDEN)) continue;

        char peer[20] = {0};
        flex_sess_peer_call(sess, peer, sizeof(peer));
        if (!peer[0]) continue;

        int  rx = -1, tx = -1;
        long rx_age = 0, tx_age = 0;

        /* Without transit learned[] is not kept: only the chosen next
           hop's offer is known, from the row itself. */
        if (g_flexnet_transit_enabled)
        {
            const struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[si];
            for (int ri = 0; ri < st->count; ri++)
            {
                const struct FLEXNET_LEARNED_ROUTE * lr = &st->routes[ri];
                if (lr->ssid_lo != e->ssid_lo || lr->ssid_hi != e->ssid_hi ||
                    strncmp(lr->dest_call, e->callsign,
                            FLEXNET_MAX_CALLSIGN) != 0)
                    continue;
                if (lr->rtt_at_neighbour > 0 &&
                    lr->rtt_at_neighbour < FLEXNET_RTT_INFINITY)
                {
                    rx = flex_link_opts_cost(flex_sess_link_opts(si),
                                             lr->rtt_at_neighbour);
                    rx_age = (long)(now - lr->last_heard);
                }
                break;
            }
        }
        else if (e->via_session_idx == si && e->rtt < FLEXNET_RTT_INFINITY)
        {
            rx = e->rtt;
            rx_age = (long)(now - e->last_updated);
        }

        const struct FLEXNET_ADVERTISED_ROUTE * a =
            flex_adv_find(si, e->callsign, e->ssid_lo, e->ssid_hi, FALSE);
        if (a && a->last_advertised_rtt >= 0)
        {
            tx = a->last_advertised_rtt;
            tx_age = (long)(now - a->last_advertised_at);
        }

        char row[96];
        flex_dest_alt_row(row, sizeof(row), peer, rx, rx_age, tx, tx_age,
                          e->via_session_idx == si &&
                          e->rtt < FLEXNET_RTT_INFINITY);
        *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p, "%s\r", row);
        shown++;
    }
    if (!shown)
        *Bufferptr_p = Cmdprintf(Session, *Bufferptr_p,
            "    (no FlexNet links)\r");
}

/* ── D Command Handler ───────────────────────────────────────────────── */

/* qsort comparator state — sort by via-cost / callsign / age. */
static int g_dest_sort_mode_qs = 0;
static time_t g_dest_sort_now_qs = 0;

static int flex_dest_cmp_qs(const void * a, const void * b)
{
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    const struct FLEXNET_DEST_ENTRY * ea = &FlexNetDests[ia];
    const struct FLEXNET_DEST_ENTRY * eb = &FlexNetDests[ib];

    switch (g_dest_sort_mode_qs)
    {
    case 1: /* COST — ascending RTT, ties broken by callsign */
    {
        int ca = flex_dest_shown_cost(ea), cb = flex_dest_shown_cost(eb);
        if (ca != cb) return ca - cb;
    }
        return strcasecmp(ea->callsign, eb->callsign);
    case 2: /* CALL — alphabetical, ties broken by ssid_lo */
    {
        int c = strcasecmp(ea->callsign, eb->callsign);
        if (c != 0) return c;
        return ea->ssid_lo - eb->ssid_lo;
    }
    case 3: /* AGE — freshest path_updated first; uncached last */
    {
        time_t aa = (ea->path_len > 0) ? ea->path_updated : 0;
        time_t bb = (eb->path_len > 0) ? eb->path_updated : 0;
        if (aa != bb) return (bb > aa) ? 1 : -1;  /* newer first */
        return strcasecmp(ea->callsign, eb->callsign);
    }
    default:
        return ia - ib;
    }
}

void FlexNet_CmdDest(TRANSPORTENTRY * Session, char * Bufferptr,
                     char * CmdTail, struct CMDX * CMD)
{
    char callsign_filter[FLEXNET_MAX_CALLSIGN] = {0};
    int  have_filter = 0;

    /* Optional modifiers — parsed in any order:
         <neigh>     route-via filter (neighbour callsign, optional -SSID)
         !           cached-path only (path_len>0 and within TTL)
         ?           uncached only
         /COST       sort by RTT ascending
         /CALL       sort by callsign alphabetically
         /AGE        sort by path_updated (freshest first)
       Plus the existing callsign-filter token (may include wildcards
       or be a bare "*" meaning show-all). A bare "*" AFTER a callsign
       is (X)Net's `D <call> *`: the per-neighbour view. */
    char via_filter[FLEXNET_MAX_CALLSIGN] = {0};
    int  have_via_filter = 0;
    BOOL want_alts = FALSE;
    int  cache_filter = 0;  /* 0=none, 1=cached-only, 2=uncached-only */
    int  sort_mode = 0;     /* 0=none, 1=COST, 2=CALL, 3=AGE */

    if (CmdTail && *CmdTail && *CmdTail != '\r' && *CmdTail != '\n')
    {
        while (*CmdTail == ' ') CmdTail++;
        while (*CmdTail && *CmdTail != '\r' && *CmdTail != '\n')
        {
            while (*CmdTail == ' ') CmdTail++;
            if (!*CmdTail || *CmdTail == '\r' || *CmdTail == '\n') break;

            char tok[FLEXNET_MAX_CALLSIGN] = {0};
            int  ti = 0;
            while (*CmdTail && *CmdTail != ' ' &&
                   *CmdTail != '\r' && *CmdTail != '\n' &&
                   ti < (int)sizeof(tok) - 1)
            {
                tok[ti++] = (char)toupper((unsigned char)*CmdTail++);
            }
            tok[ti] = '\0';
            if (ti == 0) continue;

            if (tok[0] == '<')
            {
                /* "<NEIGH" or "< NEIGH" — neighbour-via filter. */
                char * src = (tok[1]) ? &tok[1] : NULL;
                if (!src)
                {
                    while (*CmdTail == ' ') CmdTail++;
                    ti = 0;
                    while (*CmdTail && *CmdTail != ' ' &&
                           *CmdTail != '\r' && *CmdTail != '\n' &&
                           ti < (int)sizeof(tok) - 1)
                    {
                        tok[ti++] = (char)toupper((unsigned char)*CmdTail++);
                    }
                    tok[ti] = '\0';
                    if (ti > 0) src = tok;
                }
                if (src && *src)
                {
                    strncpy(via_filter, src, sizeof(via_filter) - 1);
                    have_via_filter = 1;
                }
            }
            else if (tok[0] == '/' && ti > 1)
            {
                if      (strcmp(&tok[1], "COST") == 0) sort_mode = 1;
                else if (strcmp(&tok[1], "CALL") == 0) sort_mode = 2;
                else if (strcmp(&tok[1], "AGE")  == 0) sort_mode = 3;
            }
            else if (tok[0] == '!' && tok[1] == '\0')
            {
                cache_filter = 1;
            }
            else if (tok[0] == '?' && tok[1] == '\0')
            {
                cache_filter = 2;
            }
            else if (tok[0] == '*' && tok[1] == '\0' && have_filter)
            {
                want_alts = TRUE;
            }
            else if (!have_filter)
            {
                strncpy(callsign_filter, tok, sizeof(callsign_filter) - 1);
                have_filter = 1;
            }
            /* Subsequent unrecognised tokens are ignored — keeps the
               grammar forward-compatible. */
        }
    }

    /* v2.3 — a local call is not in the table (it is never learned), so
       without this `D SR4BBX` would claim we have no route to it. */
    if (have_filter && flex_external_port(callsign_filter))
    {
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "%s: external station on port %d (FLEXNETEXTERNAL, advertised "
            "at cost 1)\r", callsign_filter,
            flex_external_port(callsign_filter));
        SendCommandReply(Session, REPLYBUFFER,
            (int)(Bufferptr - (char *)REPLYBUFFER));
        return;
    }
    if (have_filter && flex_local_find(callsign_filter) >= 0)
    {
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "%s: local call of this node (FLEXNETLOCAL, advertised at "
            "cost 1)\r", callsign_filter);
        SendCommandReply(Session, REPLYBUFFER,
            (int)(Bufferptr - (char *)REPLYBUFFER));
        return;
    }

    if (FlexNetDestCount == 0)
    {
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "No FlexNet destinations\r");
        SendCommandReply(Session, REPLYBUFFER,
            (int)(Bufferptr - (char *)REPLYBUFFER));
        return;
    }

    /* ── Specific destination query (no wildcard) ────────────── */

    if (have_filter && strchr(callsign_filter, '*') == NULL)
    {
        /* Parse optional SSID: "W4MLB-1" -> call=W4MLB, ssid=1 */
        char query_call[FLEXNET_MAX_CALLSIGN] = {0};
        int  query_ssid = -1;
        char * dash = strchr(callsign_filter, '-');
        if (dash)
        {
            int clen = (int)(dash - callsign_filter);
            if (clen > 0 && clen < FLEXNET_MAX_CALLSIGN)
            {
                strncpy(query_call, callsign_filter, clen);
                query_call[clen] = '\0';
                query_ssid = atoi(dash + 1);
            }
        }
        else
        {
            strncpy(query_call, callsign_filter,
                    FLEXNET_MAX_CALLSIGN - 1);
        }

        /* The row a connect would use (B-4: cheapest, not first); a bare
           call is SSID 0 as for C. Only when no row covers SSID 0 does D
           show the cheapest row of any range — display only, the header
           names the range. query_ssid stays -1 for the route line. */
        int found_idx = flex_find_best_dest(query_call,
                                            query_ssid < 0 ? 0 : query_ssid);
        if (found_idx < 0 && query_ssid < 0)
            found_idx = flex_find_best_dest(query_call, -1);

        if (found_idx >= 0 && want_alts)
        {
            BOOL sysop = (Session->Secure_Session ||
                          Session->PASSWORD == 0xFFFF ||
                          (Session->L4CIRCUITTYPE & BPQHOST)) ? TRUE : FALSE;
            flex_show_dest_alts(Session, &Bufferptr, found_idx, sysop);
            SendCommandReply(Session, REPLYBUFFER,
                (int)(Bufferptr - (char *)REPLYBUFFER));
            return;
        }
        if (found_idx >= 0)
        {
            flex_show_dest_detail(Session, &Bufferptr, found_idx,
                                  query_call, query_ssid);
            SendCommandReply(Session, REPLYBUFFER,
                (int)(Bufferptr - (char *)REPLYBUFFER));
            return;
        }
        /* Not found as exact match — fall through to list mode
           using callsign_filter as prefix match */
    }

    /* ── Wildcard / list mode ────────────────────────────────── */

    int  match_mode = 0;  /* 0=prefix, 1=suffix, 2=substring */
    char match_str[FLEXNET_MAX_CALLSIGN] = {0};

    if (have_filter)
    {
        int flen = strlen(callsign_filter);

        /* Bare "*" means show all */
        if (flen == 1 && callsign_filter[0] == '*')
        {
            have_filter = 0;
        }
        else
        {
        int has_leading  = (callsign_filter[0] == '*');
        int has_trailing = (flen > 0 && callsign_filter[flen - 1] == '*');

        if (has_leading && has_trailing && flen > 2)
        {
            /* *HU* = substring match */
            match_mode = 2;
            int mi = 0;
            for (int i = 1; i < flen - 1 && mi < FLEXNET_MAX_CALLSIGN - 1; i++)
                match_str[mi++] = callsign_filter[i];
            match_str[mi] = '\0';
        }
        else if (has_leading && flen > 1)
        {
            /* *MLB = suffix match */
            match_mode = 1;
            strncpy(match_str, callsign_filter + 1,
                    FLEXNET_MAX_CALLSIGN - 1);
        }
        else if (has_trailing && flen > 1)
        {
            /* IW* = prefix match (strip *) */
            match_mode = 0;
            strncpy(match_str, callsign_filter, flen - 1);
            match_str[flen - 1] = '\0';
        }
        else
        {
            /* IW2OHX = plain prefix match */
            match_mode = 0;
            strncpy(match_str, callsign_filter,
                    FLEXNET_MAX_CALLSIGN - 1);
        }
        }  /* end else (not bare "*") */
    }

    Bufferptr = Cmdprintf(Session, Bufferptr,
        "FlexNet Destinations:\r");

    time_t now_list = time(NULL);
    int shown = 0;

    /* Pre-extract the via-filter callsign and optional SSID once, so
       the per-row check is just two comparisons. */
    char vf_call[FLEXNET_MAX_CALLSIGN] = {0};
    int  vf_ssid = -1;
    if (have_via_filter)
    {
        char * dash = strchr(via_filter, '-');
        if (dash)
        {
            int clen = (int)(dash - via_filter);
            if (clen > 0 && clen < FLEXNET_MAX_CALLSIGN)
            {
                strncpy(vf_call, via_filter, clen);
                vf_call[clen] = '\0';
                vf_ssid = atoi(dash + 1);
            }
        }
        else
        {
            strncpy(vf_call, via_filter, sizeof(vf_call) - 1);
        }
    }

    /* Build a list of candidate indices (so sorting is applied to a
       small int array, not to FlexNetDests[] itself). */
    int * order = g_dest_order;     /* g_flex_max_dests, see flex_tables_alloc() */
    int order_len = 0;
    for (int i = 0; i < FlexNetDestCount; i++) order[order_len++] = i;

    if (sort_mode != 0 && order_len > 1)
    {
        g_dest_sort_mode_qs = sort_mode;
        g_dest_sort_now_qs  = now_list;
        qsort(order, order_len, sizeof(int), flex_dest_cmp_qs);
    }

    /* v1.9.5+ cosmetic: emit dests in 3 columns, xnet-style.
       Each cell is 24 chars: "%-6s %-5s %5d%-2s " ' '*remainder.
       3 columns × 24 chars = 72 chars per line. */
    char line[256];
    int  line_pos = 0;
    int  col = 0;
    const int CELL_WIDTH = 24;

    for (int oi = 0; oi < order_len; oi++)
    {
        int i = order[oi];
        struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[i];
        if (e->rtt >= FLEXNET_RTT_INFINITY) continue;
        if (e->callsign[0] == '\0') continue;

        /* Via-neighbour filter ("D < IW2OHX-14"). The route's chosen
           neighbour is stored verbatim in via_callsign, possibly with
           SSID embedded (e.g. "IW2OHX-14"). Compare base and SSID
           separately so the operator can write "D < IW2OHX" to match
           any SSID of that base call. */
        if (have_via_filter)
        {
            char ec[FLEXNET_MAX_CALLSIGN] = {0};
            int  es = -1;
            const char * vcall = e->via_callsign;
            if (vcall[0])
            {
                const char * ed = strchr(vcall, '-');
                if (ed)
                {
                    int clen = (int)(ed - vcall);
                    if (clen > 0 && clen < FLEXNET_MAX_CALLSIGN)
                    {
                        strncpy(ec, vcall, clen);
                        ec[clen] = '\0';
                        es = atoi(ed + 1);
                    }
                }
                else
                {
                    strncpy(ec, vcall, sizeof(ec) - 1);
                }
            }
            if (ec[0] == '\0' || strcasecmp(ec, vf_call) != 0) continue;
            if (vf_ssid >= 0 && es != vf_ssid) continue;
        }

        /* Cached-path filter — '!' = only fresh-path entries,
           '?' = only entries with no fresh cached path. */
        if (cache_filter)
        {
            int has_path =
                (e->path_len > 0 &&
                 (now_list - e->path_updated) < FLEXNET_PATH_CACHE_TTL);
            if (cache_filter == 1 && !has_path) continue;
            if (cache_filter == 2 &&  has_path) continue;
        }

        if (have_filter)
        {
            int skip = 0;
            int mlen = strlen(match_str);

            switch (match_mode)
            {
            case 0: /* prefix */
                if (strncasecmp(e->callsign, match_str, mlen) != 0)
                    skip = 1;
                break;
            case 1: /* suffix */
            {
                int clen = strlen(e->callsign);
                if (clen < mlen ||
                    strcasecmp(e->callsign + clen - mlen, match_str) != 0)
                    skip = 1;
                break;
            }
            case 2: /* substring */
            {
                char uc[FLEXNET_MAX_CALLSIGN], um[FLEXNET_MAX_CALLSIGN];
                int ci;
                for (ci = 0; e->callsign[ci] && ci < FLEXNET_MAX_CALLSIGN - 1; ci++)
                    uc[ci] = toupper((unsigned char)e->callsign[ci]);
                uc[ci] = '\0';
                for (ci = 0; match_str[ci] && ci < FLEXNET_MAX_CALLSIGN - 1; ci++)
                    um[ci] = toupper((unsigned char)match_str[ci]);
                um[ci] = '\0';
                if (strstr(uc, um) == NULL)
                    skip = 1;
                break;
            }
            }
            if (skip) continue;
        }

        char ssid_range[12];
        snprintf(ssid_range, sizeof(ssid_range), "%d-%d",
                 e->ssid_lo, e->ssid_hi);

        /* Path marker: '!' if PATH_REP cache is populated and fresh.
           Empty cell otherwise — the destination is still reachable
           (RTT column carries the cost) but no full hop chain is on
           file yet. The D-detail view falls back to local-walk in
           that case. */
        const char * path_mark =
            (e->path_len > 0 &&
             (now_list - e->path_updated) < FLEXNET_PATH_CACHE_TTL)
            ? "!" : "";

        /* Build the cell — fixed width, padded with trailing spaces
           so columns line up regardless of SSID-range or RTT width. */
        char cell[40];
        int  clen = snprintf(cell, sizeof(cell),
            "%-6s %-5s %5d%-2s",
            e->callsign, ssid_range, flex_dest_shown_cost(e),
            path_mark[0] ? "! " : "  ");
        if (clen < 0) clen = 0;
        if (clen > (int)sizeof(cell) - 1) clen = (int)sizeof(cell) - 1;
        while (clen < CELL_WIDTH && clen < (int)sizeof(cell) - 1)
            cell[clen++] = ' ';
        cell[clen] = '\0';

        line_pos += snprintf(line + line_pos,
                             sizeof(line) - line_pos, "%s", cell);
        col++;

        if (col >= 3)
        {
            Bufferptr = Cmdprintf(Session, Bufferptr, "%s\r", line);
            line[0] = '\0';
            line_pos = 0;
            col = 0;
        }
        shown++;
    }

    /* Flush any partial last line */
    if (col > 0 && line_pos > 0)
        Bufferptr = Cmdprintf(Session, Bufferptr, "%s\r", line);

    if (shown == 0)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "(no matching destinations)\r");
    else
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "\r%d destinations\r", shown);

    if (!have_filter)
    {
        int first = 1;
        for (int i = 0; i < FlexNetLocalCount; i++)
        {
            int st = FlexNetLocalCalls[i].state;
            if (st != FLEX_LOCAL_BOUND && st != FLEX_LOCAL_COVERED) continue;
            char call[16];
            flex_local_format(i, call, sizeof(call));
            char ext[20] = "";
            if (FlexNetLocalCalls[i].ext_port)      /* external: its port */
                snprintf(ext, sizeof(ext), "(p%d%s)",
                         FlexNetLocalCalls[i].ext_port,
                         st == FLEX_LOCAL_COVERED ? ",range" : "");
            Bufferptr = Cmdprintf(Session, Bufferptr, "%s %s%s",
                                  first ? "Local calls (cost 1):" : "", call,
                                  ext);
            first = 0;
        }
        /* v2.11.3 — the APPLICATION calls our range record carries. */
        static char rcall[NumberofAppls][FLEXNET_MAX_CALLSIGN];
        static char rcmd[NumberofAppls][14];
        int nr = flex_local_range_apps(rcall, rcmd, NumberofAppls);
        for (int i = 0; i < nr; i++)
        {
            Bufferptr = Cmdprintf(Session, Bufferptr, "%s %s(%s,range)",
                                  first ? "Local calls (cost 1):" : "",
                                  rcall[i], rcmd[i]);
            first = 0;
        }
        if (!first) Bufferptr = Cmdprintf(Session, Bufferptr, "\r");
    }

    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* ── FL Command Handler ─────────────────────────────────────────────── */

static void flex_format_uptime(time_t elapsed, char * buf, int buflen)
{
    if (elapsed < 0) elapsed = 0;

    int days = (int)(elapsed / 86400);
    int hrs  = (int)((elapsed % 86400) / 3600);
    int mins = (int)((elapsed % 3600) / 60);
    int secs = (int)(elapsed % 60);

    if (days > 0)
        snprintf(buf, buflen, "%dd %02d:%02d", days, hrs, mins);
    else
        snprintf(buf, buflen, "%02d:%02d:%02d", hrs, mins, secs);
}

/* FL "Own": our own smoothed link time to the peer, 100 ms ticks — the
   first half of the link table's rtt. LT next to it is the peer's report,
   not our measurement. Until the first LT round-trip lands,
   our_link_time is only FlexNet_InitSession's seed, so print "-" as
   (X)Net does for a link it has not measured. */
static void flex_fl_qt_cell(char * buf, size_t buflen, uint32_t samples,
                            int link_time)
{
    if (samples == 0)
        snprintf(buf, buflen, "-");
    else
        snprintf(buf, buflen, "%d", link_time);
}

/* v2.9.0 — the link table at the top of FL, laid out as (X)Net's L so
   the two read side by side: one row per protocol on a link, Q (NET/ROM,
   quality), I (INP3) and F (FlexNet). Column widths, the K/M byte cells
   and the connect-time format are copied from live (X)Net 1.39 output;
   the column meanings from the (X)Net 1.38 manual §4.1.8. */
#define FLEX_FL_MAX_ROWS 128

struct flex_fl_row
{
    int  group;             /* sort key: 0 = Q/I rows, 1 = F rows */
    int  port;
    char call[10];          /* (X)Net's 9-char call column */
    int  dst;               /* -1 = blank */
    char type;              /* 'Q', 'I' or 'F' */
    int  qt;                /* Q: quality; I/F: link time; -1 = '-' */
    int  rtt_own;           /* 100 ms ticks; -1 = '-' */
    int  rtt_peer;
    BOOL up;                /* FALSE: every AX.25 cell prints '-' */
    int  queued;
    long connect_s;
    long long tx_bytes;
    long long rx_bytes;
    int  txq;
    int  rxq;
    int  rr_tenths;         /* rr+% x 10 */
    long long bps;
};

/* A byte count in (X)Net's 4-character cell: "745 ", "6.7K", " 44K",
   "1.2M". Below 1000 the unit position is a space. */
static void flex_fl_bytes(char * buf, size_t buflen, long long v)
{
    static const char units[] = "KMGT";
    if (v < 0) v = 0;
    if (v < 1000)
    {
        snprintf(buf, buflen, "%3lld ", v);
        return;
    }
    double d = (double)v / 1024.0;
    size_t u = 0;
    while (d >= 999.5 && u + 1 < sizeof(units) - 1)
    {
        d /= 1024.0;
        u++;
    }
    if (d < 9.95)
        snprintf(buf, buflen, "%3.1f%c", d, units[u]);
    else
        snprintf(buf, buflen, "%3.0f%c", d, units[u]);
}

/* (X)Net's connect column: "39m 59s", "2h 24m", "6d 08h". */
static void flex_fl_connect(char * buf, size_t buflen, long s)
{
    if (s < 0) s = 0;
    if (s < 3600)
        snprintf(buf, buflen, "%ldm %02lds", s / 60, s % 60);
    else if (s < 86400)
        snprintf(buf, buflen, "%ldh %02ldm", s / 3600, (s % 3600) / 60);
    else
        snprintf(buf, buflen, "%ldd %02ldh", s / 86400, (s % 86400) / 3600);
}

/* txq and rxq: good frames as a share of all, rounded down so that any
   loss shows as 99 rather than 100, as (X)Net's do. Nothing sent yet
   counts as no loss. */
static int flex_fl_pct(long long good, long long bad)
{
    if (good < 0) good = 0;
    if (bad < 0) bad = 0;
    long long total = good + bad;
    if (total == 0) return 100;
    return (int)((good * 100) / total);
}

/* rr+%: RR(P) polls as a share of all frames we sent, in tenths. */
static int flex_fl_rr_tenths(long long polls, long long iframes)
{
    if (polls < 0) polls = 0;
    if (iframes < 0) iframes = 0;
    long long total = polls + iframes;
    if (total == 0) return 0;
    return (int)((polls * 1000 + total / 2) / total);
}

/* INP3 SRTTs are kept in 10 ms units; the table shows 100 ms ticks.
   0 means not measured yet. */
static int flex_fl_ticks_10ms(int v10)
{
    if (v10 <= 0) return -1;
    return (v10 + 5) / 10;
}

/* Q/T of an I or F row. Live (X)Net output fits Q/T = (own + peer) / 2
   rounded half up on every I and F link (e.g. 3/600 -> 302, 0/5 -> 3,
   1/2 -> 2), and never prints an F link below 1. With one side unknown
   the other stands alone. */
static int flex_fl_qt_avg(int own, int peer, int floor_one)
{
    int v;
    if (own < 0 && peer < 0) return -1;
    if (own < 0) v = peer;
    else if (peer < 0) v = own;
    else v = (own + peer + 1) / 2;
    if (floor_one && v < 1) v = 1;
    return v;
}

static void flex_fl_num(char * buf, size_t buflen, int v)
{
    if (v < 0)
        snprintf(buf, buflen, "-");
    else
        snprintf(buf, buflen, "%d", v);
}

/* One table row, without the line terminator. A row that is not up
   ends in (X)Net's own fixed "not connected" tail, which sits one
   column off its live-row grid. */
static void flex_fl_format_row(char * out, size_t outlen,
                               const struct flex_fl_row * r)
{
    char dst[8] = "", qt[8], own[8], peer[8], q[8];
    if (r->dst >= 0) snprintf(dst, sizeof(dst), "%d", r->dst);
    flex_fl_num(qt, sizeof(qt), r->qt);
    flex_fl_num(own, sizeof(own), r->rtt_own);
    flex_fl_num(peer, sizeof(peer), r->rtt_peer);

    if (!r->up)
    {
        snprintf(out, outlen,
            "%2d:%-9.9s %4s %c %3s %3s/%-3s   -  - - -     -    -     -/-"
            "     -.-      -",
            r->port, r->call, dst, r->type, qt, own, peer);
        return;
    }

    char con[16], txb[8], rxb[8], txq[8], rr[24];
    flex_fl_connect(con, sizeof(con), r->connect_s);
    flex_fl_bytes(txb, sizeof(txb), r->tx_bytes);
    flex_fl_bytes(rxb, sizeof(rxb), r->rx_bytes);
    flex_fl_num(q, sizeof(q), r->queued);
    snprintf(txq, sizeof(txq), "%d", r->txq);
    snprintf(rr, sizeof(rr), "%d.%d", r->rr_tenths / 10, r->rr_tenths % 10);
    snprintf(out, outlen,
        "%2d:%-9.9s %4s %c %3s %3s/%-3s %3s %7s  %4s %4s %4s/%-3d %5s %6lld",
        r->port, r->call, dst, r->type, qt, own, peer, q, con,
        txb, rxb, txq, r->rxq, rr, r->bps);
}

static int flex_fl_row_cmp(const void * a, const void * b)
{
    const struct flex_fl_row * x = a;
    const struct flex_fl_row * y = b;
    if (x->group != y->group) return x->group - y->group;
    if (x->port != y->port) return x->port - y->port;
    return strcmp(x->call, y->call);
}

/* AX.25 cells of a row, from the link it runs on. */
static void flex_fl_fill_l2(struct flex_fl_row * r, struct _LINKTABLE * L)
{
    r->up = (L && flex_l2_connected(L)) ? TRUE : FALSE;
    if (!r->up) return;
    r->queued = COUNT_AT_L2(L);
    r->connect_s = L->ConnectTime ? (long)(time(NULL) - L->ConnectTime) : 0;
    r->tx_bytes = L->bytesTXed;
    r->rx_bytes = L->bytesRXed;
    r->txq = flex_fl_pct(L->framesTXed, L->framesResent);
    r->rxq = flex_fl_pct(L->framesRXed, L->framesRXrepeated);
    r->rr_tenths = flex_fl_rr_tenths(L->pollsTXed,
        (long long)L->framesTXed + L->framesResent);
    r->bps = r->connect_s > 0
        ? (r->tx_bytes + r->rx_bytes) * 8 / r->connect_s : 0;
}

/* ConvFromAX25 pads the call with spaces. */
static void flex_trim_call(char * call)
{
    size_t len = strlen(call);
    while (len > 0 && call[len - 1] == ' ')
        call[--len] = '\0';
}

/* Destinations reached through this FlexNet session: each D entry
   counts on the one session its chosen next hop runs on, so the column
   adds up to the reachable part of the D table (X)Net-style. */
static int flex_fl_sess_routes(int sess_idx)
{
    int n = 0;
    for (int j = 0; j < FlexNetDestCount; j++)
        if (FlexNetDests[j].via_session_idx == sess_idx &&
            FlexNetDests[j].rtt < FLEXNET_RTT_INFINITY)
            n++;
    return n;
}

/* The same for a NET/ROM or INP3 neighbour: NODES entries whose first
   choice is this neighbour — the best INP3 route where the node has one,
   else the best NET/ROM route. */
static int flex_fl_nbr_dests(struct ROUTE * R)
{
    int n = 0;
    struct DEST_LIST * D = DESTS;
    for (int i = 0; i < MAXDESTS; i++, D++)
    {
        if (D->DEST_CALL[0] == 0) continue;
        struct ROUTE * best = D->INP3ROUTE[0].ROUT_NEIGHBOUR
                            ? D->INP3ROUTE[0].ROUT_NEIGHBOUR
                            : D->NRROUTE[0].ROUT_NEIGHBOUR;
        if (best == R) n++;
    }
    return n;
}

/* A ')' FlexNet link hides the whole link from a non-sysop, so its
   NET/ROM or INP3 row goes too. */
static BOOL flex_fl_link_hidden(struct _LINKTABLE * L)
{
    if (!L) return FALSE;
    for (int i = 0; i < g_flex_max_sessions; i++)
        if (FlexNetSessions[i].active && FlexNetSessions[i].LINK == L &&
            (flex_sess_link_opts(i) & FLEX_LOPT_HIDDEN))
            return TRUE;
    return FALSE;
}

static int flex_fl_collect_nbrs(struct flex_fl_row * rows, int n, BOOL sysop)
{
    struct ROUTE * R = NEIGHBOURS;
    for (int i = 0; i < MAXNEIGHBOURS && n < FLEX_FL_MAX_ROWS; i++, R++)
    {
        if (R->NEIGHBOUR_CALL[0] == 0) continue;
        struct _LINKTABLE * L = R->NEIGHBOUR_LINK;
        if (!sysop && flex_fl_link_hidden(L)) continue;

        struct flex_fl_row * r = &rows[n];
        memset(r, 0, sizeof(*r));
        flex_fl_fill_l2(r, L);
        r->dst = flex_fl_nbr_dests(R);
        /* A NET/ROM neighbour heard only in NODES broadcasts has no AX.25
           link; list it while it carries routes or the config names it. */
        if (!r->up && r->dst == 0 && !(R->NEIGHBOUR_FLAG & LOCKEDBYCONFIG))
            continue;

        char normcall[20] = {0};
        ConvFromAX25(R->NEIGHBOUR_CALL, (UCHAR *)normcall);
        flex_trim_call(normcall);
        snprintf(r->call, sizeof(r->call), "%.9s", normcall);
        r->group = 0;
        r->port = R->NEIGHBOUR_PORT;
        if (R->INP3Node)
        {
            r->type = 'I';
            r->rtt_own = flex_fl_ticks_10ms(R->SRTT);
            r->rtt_peer = flex_fl_ticks_10ms(R->NeighbourSRTT);
            r->qt = flex_fl_qt_avg(r->rtt_own, r->rtt_peer, 0);
        }
        else
        {
            r->type = 'Q';
            r->qt = R->NEIGHBOUR_QUAL;
            r->rtt_own = r->rtt_peer = -1;
        }
        n++;
    }
    return n;
}

static int flex_fl_collect_flexnet(struct flex_fl_row * rows, int n,
                                   BOOL sysop)
{
    for (int i = 0; i < g_flex_max_sessions && n < FLEX_FL_MAX_ROWS; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active || !sess->LINK) continue;
        if (sess->LINK->LINKCALL[0] == 0) continue;
        if (!flex_l2_connected(sess->LINK)) continue;
        if (!sysop && (flex_sess_link_opts(i) & FLEX_LOPT_HIDDEN)) continue;

        struct flex_fl_row * r = &rows[n++];
        memset(r, 0, sizeof(*r));
        char normcall[20] = {0};
        ConvFromAX25(sess->LINK->LINKCALL, (UCHAR *)normcall);
        flex_trim_call(normcall);
        snprintf(r->call, sizeof(r->call), "%.9s", normcall);
        r->group = 1;
        r->port = sess->port;
        r->type = 'F';
        r->dst = flex_fl_sess_routes(i);
        r->rtt_own = sess->lt_sample_count ? sess->our_link_time : -1;
        r->rtt_peer = sess->peer_lt_count
            ? (int)(sess->peer_link_time > 99999 ? 99999
                                                 : sess->peer_link_time)
            : -1;
        r->qt = flex_fl_qt_avg(r->rtt_own, r->rtt_peer, 1);
        flex_fl_fill_l2(r, sess->LINK);
    }

    /* A declared KISS FlexNet neighbour that is not up gets the row
       (X)Net prints for a configured link that is down. */
    for (int i = 0; i < g_port_link_count && n < FLEX_FL_MAX_ROWS; i++)
    {
        struct FLEXNET_PORT_LINK * pl = &g_port_links[i];
        if (!sysop && (pl->opts & FLEX_LOPT_HIDDEN)) continue;
        struct _LINKTABLE * L = NULL;
        if (pl->usable && FindLink(pl->axcall, (UCHAR *)MYCALL, pl->port, &L)
            && flex_l2_connected(L) && L->FlexNetLink)
            continue;

        struct flex_fl_row * r = &rows[n++];
        memset(r, 0, sizeof(*r));
        snprintf(r->call, sizeof(r->call), "%.9s", pl->call);
        r->group = 1;
        r->port = pl->port;
        r->type = 'F';
        r->dst = -1;
        r->qt = r->rtt_own = r->rtt_peer = -1;
    }
    return n;
}

static char * flex_fl_link_table(TRANSPORTENTRY * Session, char * Bufferptr,
                                 BOOL sysop)
{
    /* Static: 128 rows is too much for the stack of a command handler,
       and commands run one at a time under the node semaphore. */
    static struct flex_fl_row rows[FLEX_FL_MAX_ROWS];
    int n = flex_fl_collect_nbrs(rows, 0, sysop);
    n = flex_fl_collect_flexnet(rows, n, sysop);
    if (n > 1)
        qsort(rows, (size_t)n, sizeof(rows[0]), flex_fl_row_cmp);

    Bufferptr = Cmdprintf(Session, Bufferptr,
        "\rLink to       dst  Q/T    rtt    tx connect   tx   rx   "
        "txq/rxq  rr+%%  bit/s\r\r");
    for (int i = 0; i < n; i++)
    {
        char line[128];
        flex_fl_format_row(line, sizeof(line), &rows[i]);
        Bufferptr = Cmdprintf(Session, Bufferptr, "%s\r", line);
    }
    if (n == 0)
        Bufferptr = Cmdprintf(Session, Bufferptr, "(no links)\r");
    if (n == FLEX_FL_MAX_ROWS)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "(first %d links only)\r", FLEX_FL_MAX_ROWS);
    return Cmdprintf(Session, Bufferptr, "\r");
}

/* "FL" alone is the link overview; "FL +" adds the FlexNet detail
   below it, as (X)Net's "L +" extends its L. */
static BOOL flex_fl_wants_detail(const char * tail)
{
    if (!tail) return FALSE;
    while (*tail == ' ' || *tail == '\t') tail++;
    return *tail == '+' ? TRUE : FALSE;
}

void FlexNet_CmdLinks(TRANSPORTENTRY * Session, char * Bufferptr,
                      char * CmdTail, struct CMDX * CMD)
{
    int shown = 0;
    /* v2.4 ')' — the same test Cmd.c applies to sysop-only commands. */
    BOOL sysop = (Session->Secure_Session ||
                  Session->PASSWORD == 0xFFFF ||
                  (Session->L4CIRCUITTYPE & BPQHOST)) ? TRUE : FALSE;

    Bufferptr = flex_fl_link_table(Session, Bufferptr, sysop);
    if (!flex_fl_wants_detail(CmdTail))
    {
        SendCommandReply(Session, REPLYBUFFER,
            (int)(Bufferptr - (char *)REPLYBUFFER));
        return;
    }

    /* The FlexNet detail table keeps its v2.8 row layout: pr-digi-mcp,
       the station dashboard and qa/ parse these rows by position, and
       ask for them with "FL +". */
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "FlexNet Links:\r");
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "Link         Port  Status     LT     Own   KA     Uptime      Routes\r");
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "------------ ----  ---------  ------ ----- -----  ----------  ------\r");

    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active || !sess->LINK) continue;
        if (sess->LINK->LINKCALL[0] == 0) continue;  /* ghost */
        if (!flex_l2_connected(sess->LINK)) continue; /* dead */
        if (!sysop &&
            (flex_sess_link_opts(i) & FLEX_LOPT_HIDDEN)) continue;

        /* Decode neighbor callsign */
        char normcall[20] = {0};
        ConvFromAX25(sess->LINK->LINKCALL, normcall);
        int slen = strlen(normcall);
        while (slen > 0 && normcall[slen - 1] == ' ')
            normcall[--slen] = '\0';

        /* Determine status */
        const char * status;
        if (flex_is_established(sess) && sess->sent_routes)
            status = "CONNECTED";
        else if (flex_is_established(sess))
            status = "INIT";
        else
            status = "PENDING";

        /* Uptime */
        char uptime_str[16];
        flex_format_uptime(time(NULL) - sess->session_start,
                           uptime_str, sizeof(uptime_str));

        /* Per session, not per port: two FlexNet neighbours on one BPQ
           port would otherwise both count every destination. */
        int route_count = flex_fl_sess_routes((int)(sess - FlexNetSessions));

        /* Format link time: ticks (100ms units) → seconds */
        char lt_str[8];
        long lt_ms = sess->peer_link_time * 100;
        if (lt_ms >= 1000)
            snprintf(lt_str, sizeof(lt_str), "%lds", lt_ms / 1000);
        else
            snprintf(lt_str, sizeof(lt_str), "0.%lds", lt_ms / 100);

        char qt_str[8];
        flex_fl_qt_cell(qt_str, sizeof(qt_str), sess->lt_sample_count,
                        sess->our_link_time);

        Bufferptr = Cmdprintf(Session, Bufferptr,
            "%-12s %-4d  %-9s  %-6s %-5s %-5d  %-10s  %d\r",
            normcall, sess->port, status,
            lt_str, qt_str, sess->keepalive_count,
            uptime_str, route_count);
        shown++;
    }

    if (shown == 0)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "(no active FlexNet links)\r");

    /* B-5 — why sessions came and went, on every build. */
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "\rSessions: started=%lu closed=%lu reaped=%lu slot-moves=%lu\r",
        g_sess_started, g_sess_closed, g_sess_reaped, g_sess_migrated);
    for (int k = 0; k < FLEX_SESS_EVENTS; k++)
    {
        int e = (g_sess_event_next + FLEX_SESS_EVENTS - 1 - k)
                % FLEX_SESS_EVENTS;
        if (!g_sess_events[e].t) continue;
        char when[16] = "?";
        struct tm * tmv = localtime(&g_sess_events[e].t);
        if (tmv) strftime(when, sizeof(when), "%d %H:%M:%S", tmv);
        Bufferptr = Cmdprintf(Session, Bufferptr, "  %s  %-10s %s\r",
            when, g_sess_events[e].peer, g_sess_events[e].what);
    }
    {
        char pline[192];
        struct tm * tml = g_parse_stats.last_t
                          ? localtime(&g_parse_stats.last_t) : NULL;
        if (flex_parse_footer(pline, sizeof(pline), &g_parse_stats, tml) > 0)
            Bufferptr = Cmdprintf(Session, Bufferptr, "%s", pline);
    }

    /* v2.4 — link options, listed only when some link has any, so the
       output of a node without them is unchanged. A non-sysop sees
       neither a hidden link's row nor its options. */
    {
        int with_opts = 0;
        for (int i = 0; i < g_flex_max_sessions; i++)
        {
            struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
            if (!sess->active || !sess->LINK) continue;
            if (sess->LINK->LINKCALL[0] == 0) continue;
            int o = flex_sess_link_opts(i);
            if (o == 0) continue;
            if (!sysop && (o & FLEX_LOPT_HIDDEN)) continue;

            if (with_opts++ == 0)
                Bufferptr = Cmdprintf(Session, Bufferptr,
                    "\rFlexNet Link options\r");

            char pcall[20] = {0}, ostr[8];
            flex_sess_peer_call(sess, pcall, sizeof(pcall));
            flex_link_opts_format(o, ostr, sizeof(ostr));
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "  %-12s %-4s %s%s%s%s%s\r", pcall, ostr,
                (o & FLEX_LOPT_NO_NBR)    ? " no-neighbour" : "",
                (o & FLEX_LOPT_NO_BEHIND) ? " no-transit"   : "",
                (o & FLEX_LOPT_OWN_ONLY)  ? " own-only"     : "",
                (o & FLEX_LOPT_PENALTY)   ? " +2000"        : "",
                (o & FLEX_LOPT_HIDDEN)    ? " hidden"       : "");
        }
    }

    /* v2.5 — FLEXNETLINK neighbours, listed only when some are declared.
       The table above shows a link once it is up; this shows the ones
       that are not, which is what an operator needs on a quiet RF port. */
    if (g_port_link_count > 0)
    {
        int listed = 0;
        for (int i = 0; i < g_port_link_count; i++)
        {
            struct FLEXNET_PORT_LINK * pl = &g_port_links[i];
            if (!sysop && (pl->opts & FLEX_LOPT_HIDDEN)) continue;

            const char * st = "unusable";
            if (pl->usable)
            {
                struct _LINKTABLE * L = NULL;
                if (!FindLink(pl->axcall, (UCHAR *)MYCALL, pl->port, &L))
                    st = pl->backoff ? "no answer" : "down";
                else if (flex_l2_connected(L))
                    st = L->FlexNetLink ? "up" : "L2 up";
                else if (L->L2STATE == 2 || L->L2STATE == 1)
                    st = "connecting";
                else
                    st = "closing";
            }
            if (listed++ == 0)
                Bufferptr = Cmdprintf(Session, Bufferptr,
                    "\rFlexNet KISS links\r");
            char ostr[8];
            flex_link_opts_format(pl->opts, ostr, sizeof(ostr));
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "  %-12s port %-3d %-4s %-10s opens=%lu\r",
                pl->call, pl->port, ostr, st, pl->opens);
        }
    }

    /* v2.3 — what this node claims beyond its own call, and what it
       refused to claim. FlexNet_Init is lazy (first session), so run it
       here too or a node with no link yet would show every entry as
       unchecked. */
    FlexNet_Init();
    static char rcall[NumberofAppls][FLEXNET_MAX_CALLSIGN];
    static char rcmd[NumberofAppls][14];
    int n_range_apps = flex_local_range_apps(rcall, rcmd, NumberofAppls);
    if (FlexNetLocalCount > 0 || g_flexnet_local_apps || n_range_apps > 0)
    {
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "\rFlexNet Local calls%s  echo-skips=%lu\r",
            g_flexnet_local_apps ? " (FLEXNETLOCALAPPS YES)" : "",
            g_flexnet_local_echo_skips);
        for (int i = 0; i < FlexNetLocalCount; i++)
        {
            char call[16];
            flex_local_format(i, call, sizeof(call));
            char ext[24] = "";
            if (FlexNetLocalCalls[i].ext_port)
                snprintf(ext, sizeof(ext), "  [external, port %d]",
                         FlexNetLocalCalls[i].ext_port);
            Bufferptr = Cmdprintf(Session, Bufferptr, "  %-10s %s%s%s\r",
                call, flex_local_state_name(FlexNetLocalCalls[i].state),
                FlexNetLocalCalls[i].from_apps ? "  [from APPLICATION]" : "",
                ext);
        }
        /* v2.11.3 — APPLICATION calls on NODECALL's base inside the range:
           no entry of their own above, the range record carries them. */
        for (int i = 0; i < n_range_apps; i++)
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "  %-10s %s  [APPLICATION %s]\r", rcall[i],
                flex_local_state_name(FLEX_LOCAL_COVERED), rcmd[i]);
        if (FlexNetLocalCount == 0 && n_range_apps == 0)
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "  (no APPLICATION call outside NODECALL's base)\r");
    }

    if (g_flexnet_l2_framelen > 0)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "L2 frame length cap %d (FLEXNETL2FRAMELEN): split=%lu\r",
            g_flexnet_l2_framelen, g_l2_framelen_splits);

    /* v2.2 rc4 — transit state, so a Phase 1 soak can be read off the
       node instead of only out of the console log. */
    if (g_flexnet_transit_enabled)
    {
        Bufferptr = Cmdprintf(Session, Bufferptr, "\r");
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "FlexNet Transit (FLEXNETTRANSIT YES)  rtt0-skips=%lu "
            "rtt0-withdrawn=%lu\r",
            g_flexnet_rtt0_skips, g_flexnet_rtt0_withdrawn);
        if (g_flexnet_l2_transit_enabled)
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "L2 forwarding ON: extended=%lu contracted=%lu "
                "declined=%lu\r"
                "  circuits=%d repinned=%lu looped=%lu evicted=%lu\r"
                "  cross-port %s: frames=%lu\r",
                g_l2_fwd_extended, g_l2_fwd_contracted, g_l2_fwd_declined,
                flex_l2_active_circuits(), g_l2_fwd_repinned,
                g_l2_fwd_looped, g_l2_fwd_evicted,
                flex_crossport_active() ? "ON" : "off", g_l2_fwd_crossport);
        if (g_flexnet_path_forward_enabled)
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "Path forwarding ON: forwarded=%lu declined=%lu "
                "replies-relayed=%lu\r",
                g_path_fwd_sent, g_path_fwd_declined, g_path_rep_relayed);
        int n_covered = 0;
        for (int i = 0; i < FlexNetLocalCount; i++)
            if (FlexNetLocalCalls[i].state == FLEX_LOCAL_COVERED) n_covered++;
        if (n_covered)
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "Range relay: out=%lu back=%lu dropped=%lu circuits=%d\r",
                g_relay_out, g_relay_back, g_relay_drop, flex_relay_live());
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "Peer         Family  Learned  Direct  Advert  Queued  Tokens\r");
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "------------ ------  -------  ------  ------  ------  ------\r");

        for (int i = 0; i < g_flex_max_sessions; i++)
        {
            struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
            if (!sess->active || !sess->LINK) continue;
            if (sess->LINK->LINKCALL[0] == 0) continue;
            if (!sysop && (flex_sess_link_opts(i) & FLEX_LOPT_HIDDEN))
                continue;

            char tcall[20] = {0};
            flex_sess_peer_call(sess, tcall, sizeof(tcall));

            int direct = 0;
            for (int ri = 0; ri < FlexNetLearned[i].count; ri++)
                if (FlexNetLearned[i].routes[ri].is_direct_neighbour)
                    direct++;

            int qd = 0;
            for (int ai = 0; ai < FlexNetAdvertised[i].count; ai++)
                if (FlexNetAdvertised[i].advs[ai].pending) qd++;

            Bufferptr = Cmdprintf(Session, Bufferptr,
                "%-12s %-6s  %7d  %6d  %6d  %6d  %6.2f\r",
                tcall, flex_peer_family(sess),
                FlexNetLearned[i].count, direct,
                FlexNetAdvertised[i].count, qd,
                FlexNetAdvertised[i].tokens);
        }
    }

    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* ── FLEXPROBE Command Handler ───────────────────────────────────────── */

static const char * flex_sysop_probe_state_str(int state)
{
    switch (state)
    {
    case FLEX_SPROBE_PENDING:   return "waiting";
    case FLEX_SPROBE_ANSWERED:  return "answered";
    case FLEX_SPROBE_LOOP:      return "loop, not cached";
    case FLEX_SPROBE_WRONG_END: return "wrong end, not cached";
    case FLEX_SPROBE_TIMEOUT:   return "no answer";
    default:                    return "?";
    }
}

static char * flex_cmd_probe_list(TRANSPORTENTRY * Session, char * Bufferptr)
{
    time_t now = time(NULL);
    char me[20] = {0};
    flex_normalize_callsign((unsigned char *)MYCALL, me, sizeof(me));
    int shown = 0;

    for (int k = 0; k < FLEXNET_SYSOP_PROBE_RING; k++)
    {
        int i = (g_sysop_probe_next + FLEXNET_SYSOP_PROBE_RING - 1 - k)
                % FLEXNET_SYSOP_PROBE_RING;
        const struct FLEXNET_SYSOP_PROBE * r = &FlexNetSysopProbes[i];
        if (!r->in_use) continue;

        if (shown++ == 0)
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "FlexNet path queries (newest first):\r"
                "Target       Via          QSO    Age    Result\r");
        char res[32];
        if (r->state == FLEX_SPROBE_PENDING)
            snprintf(res, sizeof(res), "waiting");
        else
            snprintf(res, sizeof(res), "%s in %lds",
                     flex_sysop_probe_state_str(r->state), r->elapsed);
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "%-12s %-12s %-6d %-6ld %s\r", r->target, r->via, r->qso,
            (long)(now - r->sent), res);
        if (r->n_hops > 0)
        {
            Bufferptr = Cmdprintf(Session, Bufferptr, "  %s: %s",
                r->state == FLEX_SPROBE_ANSWERED ? "route" : "chain", me);
            for (int h = 0; h < r->n_hops; h++)
                Bufferptr = Cmdprintf(Session, Bufferptr, " %s", r->hops[h]);
            Bufferptr = Cmdprintf(Session, Bufferptr, "\r");
        }
    }
    if (shown == 0)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "No path queries sent. Usage: FLEXPROBE <call>[-ssid]\r");
    return Bufferptr;
}

static char * flex_cmd_probe_send(TRANSPORTENTRY * Session, char * Bufferptr,
                                  const char * call, int ssid)
{
    time_t now = time(NULL);
    long wait = FLEXNET_SYSOP_PROBE_GAP - (long)(now - g_last_sysop_probe);
    if (g_last_sysop_probe && wait > 0)
        return Cmdprintf(Session, Bufferptr,
            "Wait %lds before the next path query\r", wait);

    int di = flex_find_best_dest(call, ssid);
    if (di < 0)
        return Cmdprintf(Session, Bufferptr,
            "%s: no FlexNet route (see D)\r", call);

    const struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[di];
    int use_ssid = ssid >= 0 ? ssid : d->ssid_lo;
    char target[FLEXNET_MAX_CALLSIGN + 4], me[20] = {0};
    if (use_ssid == 0) snprintf(target, sizeof(target), "%s", d->callsign);
    else snprintf(target, sizeof(target), "%s-%d", d->callsign, use_ssid);
    flex_normalize_callsign((unsigned char *)MYCALL, me, sizeof(me));
    if (strcasecmp(target, me) == 0)
        return Cmdprintf(Session, Bufferptr, "%s is this node\r", target);

    int slot = -1;
    char via[20] = {0};
    int rc = flex_send_path_req_ex(di, d->callsign, use_ssid,
                                   &slot, via, sizeof(via));
    if (rc == FLEX_PROBE_ERR_FULL)
        return Cmdprintf(Session, Bufferptr,
            "All %d path queries are pending - try again in %ds\r",
            FLEXNET_MAX_PATH_PROBES, FLEXNET_PATH_PROBE_TIMEOUT);
    if (rc == FLEX_PROBE_ERR_NO_NBR)
        return Cmdprintf(Session, Bufferptr,
            "%s: no FlexNet neighbour to ask\r", target);
    if (rc != 0 || slot < 0)
        return Cmdprintf(Session, Bufferptr,
            "%s: path query could not be built\r", target);

    struct FLEXNET_PATH_PROBE * pr = &FlexNetPathProbes[slot];
    pr->sysop_ring = flex_sysop_probe_add(target, via, pr->qso, now);
    g_last_sysop_probe = now;
    FlexNet_Log("PATH-PROBE-SYSOP: target=%s via=%s qso=%d", target, via,
                pr->qso);
    return Cmdprintf(Session, Bufferptr,
        "Path query for %s sent via %s (QSO %d). "
        "Result within %ds: FLEXPROBE\r",
        target, via, pr->qso, FLEXNET_PATH_PROBE_TIMEOUT);
}

/*
 * FLEXPROBE [call[-ssid]] — sysop only (listed before PASSWORD in
 * Cmd.c's COMMANDS[]). With a callsign, send a CE type-6 path query for
 * it now, whatever the cache holds; without one, list the outcome of the
 * last FLEXNET_SYSOP_PROBE_RING queries sent this way.
 */
void FlexNet_CmdProbe(TRANSPORTENTRY * Session, char * Bufferptr,
                      char * CmdTail, struct CMDX * CMD)
{
    (void)CMD;
    char call[8];
    int  ssid;
    int  prc = flex_parse_probe_target(CmdTail, call, sizeof(call), &ssid);

    if (prc == -1)
        Bufferptr = flex_cmd_probe_list(Session, Bufferptr);
    else if (prc < 0)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "Usage: FLEXPROBE [<call>[-ssid]]\r");
    else
        Bufferptr = flex_cmd_probe_send(Session, Bufferptr, call, ssid);

    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* ── FLRESET — FlexNet routing reset (v2.12) ──────────────────────────
 * PROTOCOL_SPEC §5.3.8: (X)Net's routing reset is an ordinary type-0
 * init sent on the live session (capture 2026-11-17, `'0>%!' CR` in I55
 * with no DISC/SABM), followed by a keepalive, its whole table and link
 * time measured afresh. We send the same, all at once: only a LinBPQ
 * neighbour answers the init with its own (§5.3.7); (X)Net and WAMPES
 * were seen not to (2026-12-08), so waiting for an answer would only
 * delay the table. Routes learned from the neighbour are kept, as (X)Net
 * kept them: it told its other neighbours nothing during a reset. */
static void flex_routing_reset(int idx, time_t now)
{
    struct FLEXNET_SESSION * sess = &FlexNetSessions[idx];
    char rcall[20] = {0};
    flex_sess_peer_call(sess, rcall, sizeof(rcall));

    /* Stamps last_init_tx, so the reinit guard also holds off answering
       the neighbour's answer. */
    flex_send_init(sess->LINK, sess);
    g_reset_tx[idx] = now;

    sess->sent_routes    = FALSE;
    sess->pcf_quiesced   = FALSE;
    sess->quiesced_since = 0;
    flex_adv_clear(idx);

    sess->lt_smoothed_10ms = 0;
    sess->lt_sample_count  = 0;
    sess->lt_tx_pending    = FALSE;

    unsigned char ka[FLEXNET_KEEPALIVE_LEN];
    int klen = flex_build_keepalive(ka, sizeof(ka), sess);
    if (klen > 0)
        flex_send_frame(sess->LINK, FLEXNET_PID_CE, ka, klen);
    sess->last_keepalive = now;

    flex_send_own_routes(sess->LINK, FALSE);
    sess->sent_routes = TRUE;
    flex_advertise_seed_peer(idx);

    flex_sess_event(rcall, "routing reset sent");
    flex_rlog_link(rcall, FLEV_RESET);
    FlexNet_Log("FLRESET: routing reset sent to %s on port %d",
                rcall, sess->port);
}

void FlexNet_CmdReset(TRANSPORTENTRY * Session, char * Bufferptr,
                      char * CmdTail, struct CMDX * CMD)
{
    (void)CMD;
    char call[8];
    int  ssid, port;
    int  prc = flex_parse_reset_args(CmdTail, call, sizeof(call), &ssid, &port);

    if (prc < 0)
    {
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "Usage: FLRESET <call>[-ssid] [<port>]\r");
        SendCommandReply(Session, REPLYBUFFER,
            (int)(Bufferptr - (char *)REPLYBUFFER));
        return;
    }

    time_t now = time(NULL);
    int found = 0;
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active || !sess->LINK) continue;
        if (port && sess->port != port) continue;
        char rcall[20] = {0};
        flex_sess_peer_call(sess, rcall, sizeof(rcall));
        if (!flex_reset_call_match(rcall, call, ssid)) continue;
        found++;

        if (!flex_l2_connected(sess->LINK) || !flex_is_established(sess))
        {
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "Link to %d:%s not established, no reset sent.\r",
                sess->port, rcall);
            continue;
        }
        if (flex_reset_state(g_reset_tx[i], now) == FLEX_RESET_WAITING)
        {
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "Link to %d:%s: reset already waiting for an answer.\r",
                sess->port, rcall);
            continue;
        }
        flex_routing_reset(i, now);
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "Link to %d:%s reset.\r", sess->port, rcall);
        /* §6.3.2: PC/Flexnet restarts its measurement on an init. */
        if (flex_peer_is_pcf(sess))
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "  PC/Flexnet neighbour: its cost for this link starts high "
                "and takes minutes to settle.\r");
    }

    if (!found)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "No FlexNet link to %s%s%.0d%s%.0d.\r", call,
            ssid ? "-" : "", ssid, port ? " on port " : "", port);

    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* ── v2.13 FLINK — FlexNet links at runtime ──────────────────────────
 *
 * The (X)Net `ro flexnet add/del/list` equivalent. Nothing is saved:
 * every reply that changes a link prints the bpq32.cfg line that would
 * make it permanent. */

#define FLEX_FLINK_LIST  0
#define FLEX_FLINK_ADD   1
#define FLEX_FLINK_DEL   2

struct FLEX_FLINK_ARGS
{
    int  verb;
    int  port;
    char call[12];
    BOOL have_opts;
    int  opts;
    char host[64];
    int  udp;
    BOOL keep;
};

/* `CALL[-SSID]`, base 1-6 letters/digits, SSID 0-15. Upper-cases in place;
   writes "CALL" for SSID 0, as ConvFromAX25 prints it. */
static BOOL flex_flink_call(const char * in, char * out, size_t outlen)
{
    char   base[8] = {0};
    size_t n = 0;
    const char * p = in;
    while (*p && *p != '-')
    {
        if (!isalnum((unsigned char)*p) || n >= 6) return FALSE;
        base[n++] = (char)toupper((unsigned char)*p++);
    }
    if (n == 0) return FALSE;
    int ssid = 0;
    if (*p == '-')
    {
        p++;
        if (!isdigit((unsigned char)*p)) return FALSE;
        char * end = NULL;
        long v = strtol(p, &end, 10);
        if (*end || v < 0 || v > 15) return FALSE;
        ssid = (int)v;
    }
    if (ssid) snprintf(out, outlen, "%s-%d", base, ssid);
    else      snprintf(out, outlen, "%s", base);
    return TRUE;
}

/* An `F<options>` word: 'F' then only option characters. A host name
   that happens to start with F ("fw.example.net") is not one. */
static BOOL flex_flink_opts_word(const char * w, int * opts)
{
    if (w[0] != 'F' && w[0] != 'f') return FALSE;
    return FlexNet_ParseLinkOpts(w + 1, opts) == 0;
}

/* Parse the FLINK command tail.
 *
 *   (empty) | LIST
 *   ADD <port> <call> [F<opts>] [<host> <udp-port>] [KEEP]
 *   DEL <port> <call>
 *
 * @param err  set to a one-line reason on failure
 * @return 0 on success, -1 on a usage error
 */
static int flex_flink_parse(const char * tail, struct FLEX_FLINK_ARGS * a,
                            const char ** err)
{
    char buf[200];
    char * tok[10];
    int  nt = 0;

    memset(a, 0, sizeof(*a));
    *err = NULL;
    snprintf(buf, sizeof(buf), "%s", tail ? tail : "");
    for (char * t = strtok(buf, " \t\r\n"); t && nt < 10;
         t = strtok(NULL, " \t\r\n"))
        tok[nt++] = t;
    if (nt == 0) { a->verb = FLEX_FLINK_LIST; return 0; }

    if (!strcasecmp(tok[0], "LIST") || !strcasecmp(tok[0], "L"))
    {
        a->verb = FLEX_FLINK_LIST;
        if (nt > 1) { *err = "LIST takes no arguments"; return -1; }
        return 0;
    }
    if (!strcasecmp(tok[0], "ADD") || !strcasecmp(tok[0], "A"))
        a->verb = FLEX_FLINK_ADD;
    else if (!strcasecmp(tok[0], "DEL") || !strcasecmp(tok[0], "D"))
        a->verb = FLEX_FLINK_DEL;
    else { *err = "unknown subcommand"; return -1; }

    if (nt < 3) { *err = "port and callsign needed"; return -1; }
    char * end = NULL;
    long port = strtol(tok[1], &end, 10);
    if (*end || port < 1 || port > 63) { *err = "bad port number"; return -1; }
    a->port = (int)port;
    if (!flex_flink_call(tok[2], a->call, sizeof(a->call)))
    {
        *err = "bad callsign";
        return -1;
    }
    if (a->verb == FLEX_FLINK_DEL)
    {
        if (nt > 3) { *err = "DEL takes only port and callsign"; return -1; }
        return 0;
    }

    for (int i = 3; i < nt; i++)
    {
        int o = 0;
        if (!strcasecmp(tok[i], "KEEP"))
        {
            if (a->keep) { *err = "KEEP given twice"; return -1; }
            a->keep = TRUE;
        }
        else if (flex_flink_opts_word(tok[i], &o))
        {
            if (a->have_opts) { *err = "options given twice"; return -1; }
            a->have_opts = TRUE;
            a->opts = o;
        }
        else if (!a->host[0])
        {
            if (strlen(tok[i]) >= sizeof(a->host))
            {
                *err = "host name too long";
                return -1;
            }
            snprintf(a->host, sizeof(a->host), "%s", tok[i]);
            if (i + 1 >= nt) { *err = "UDP port missing after host"; return -1; }
            long udp = strtol(tok[++i], &end, 10);
            if (*end || udp < 1 || udp > 65535)
            {
                *err = "bad UDP port";
                return -1;
            }
            a->udp = (int)udp;
        }
        else { *err = "unexpected word"; return -1; }
    }
    return 0;
}

static int flex_flink_session(int port, const char * call)
{
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active || !sess->LINK || sess->port != port) continue;
        char rcall[20] = {0};
        flex_sess_peer_call(sess, rcall, sizeof(rcall));
        if (!strcasecmp(rcall, call)) return i;
    }
    return -1;
}

static struct FLEXNET_PORT_LINK * flex_flink_keeper(int port, const char * call)
{
    for (int i = 0; i < g_port_link_count; i++)
        if (g_port_links[i].port == port &&
            !strcasecmp(g_port_links[i].call, call))
            return &g_port_links[i];
    return NULL;
}

static BOOL flex_flink_is_kiss(int port)
{
    struct PORTCONTROL * PORT = GetPortTableEntryFromPortNum(port);
    return PORT && (PORT->PORTTYPE == FLEX_HW_ASYNC ||
                    PORT->PORTTYPE == FLEX_HW_I2C);
}

static char * flex_flink_row(TRANSPORTENTRY * Session, char * Bufferptr,
                             int port, const char * call, const char * type,
                             int opts, BOOL keep, BOOL runtime,
                             const char * addr)
{
    char o[8];
    flex_link_opts_format(opts, o, sizeof(o));
    const char * state = "down";
    int dst = 0;
    int si = flex_flink_session(port, call);
    if (si >= 0)
    {
        state = flex_is_established(&FlexNetSessions[si]) ? "up" : "setup";
        for (int d = 0; d < FlexNetDestCount; d++)
            if (FlexNetDests[d].via_session_idx == si &&
                !FlexNetDests[d].is_infinity)
                dst++;
    }
    return Cmdprintf(Session, Bufferptr,
        "%4d %-10s %-5s %-5s %-4s %-7s %-5s %4d %s\r",
        port, call, type, o, keep ? "yes" : "-",
        runtime ? "runtime" : "cfg", state, dst, addr);
}

static char * flex_flink_list(TRANSPORTENTRY * Session, char * Bufferptr)
{
    int rows = 0;
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "Port Call       Type  Opts  Keep Source  State  Dst Address\r");
    for (int port = 1; port <= 63; port++)
    {
        struct FLEX_MAP_INFO mi;
        for (int k = 0; FlexNet_AXIPMapGet(port, k, &mi) == 1; k++)
        {
            char addr[96];
            snprintf(addr, sizeof(addr), "%s:%d%s", mi.host, mi.udp,
                     mi.resolved ? "" : " (unresolved)");
            Bufferptr = flex_flink_row(Session, Bufferptr, port, mi.call,
                                       "AXUDP", mi.opts,
                                       flex_flink_keeper(port, mi.call) != NULL,
                                       mi.runtime, addr);
            rows++;
        }
    }
    for (int i = 0; i < g_port_link_count; i++)
    {
        struct FLEXNET_PORT_LINK * pl = &g_port_links[i];
        if (!flex_flink_is_kiss(pl->port)) continue;
        Bufferptr = flex_flink_row(Session, Bufferptr, pl->port, pl->call,
                                   "KISS", pl->opts, TRUE, pl->runtime,
                                   pl->usable ? "-" : "- (not usable)");
        rows++;
    }
    return Cmdprintf(Session, Bufferptr,
        "%d link%s. Links added or removed with FLINK are not saved to "
        "bpq32.cfg.\r", rows, rows == 1 ? "" : "s");
}

/* Apply a changed option set now rather than on the next 5 s poll. */
static void flex_flink_apply_opts(void)
{
    g_link_opts_polled = 0;
    flex_link_opts_poll(time(NULL));
}

static void flex_flink_purge_forget(int port, const char * call);

static char * flex_flink_add(TRANSPORTENTRY * Session, char * Bufferptr,
                             const struct FLEX_FLINK_ARGS * a)
{
    char o[8];
    flex_link_opts_format(a->opts, o, sizeof(o));
    BOOL axip = FlexNet_AXIPMapGet(a->port, 0, &(struct FLEX_MAP_INFO){0}) >= 0;

    if (axip)
    {
        flex_flink_purge_forget(a->port, a->call);   /* a re-ADD revives it */
        int rc = FlexNet_AXIPMapAdd(a->port, a->call, a->host, a->udp, a->opts);
        if (rc == -3)
            return Cmdprintf(Session, Bufferptr, "%s has no MAP entry on port "
                "%d: give its address, FLINK ADD %d %s %s <host> <udp-port>\r",
                a->call, a->port, a->port, a->call, o);
        if (rc == -4)
            return Cmdprintf(Session, Bufferptr,
                "Port %d: MAP table full.\r", a->port);
        if (rc < 0)
            return Cmdprintf(Session, Bufferptr, "Port %d: cannot add %s.\r",
                             a->port, a->call);
        if (a->keep && !flex_flink_keeper(a->port, a->call))
        {
            int krc = 0;
            struct FLEXNET_PORT_LINK * pl =
                flex_port_link_append(a->port, a->call, 0, TRUE, &krc);
            if (pl)
            {
                pl->usable = TRUE;
                pl->next_try = time(NULL) + 1;
            }
            else
                Bufferptr = Cmdprintf(Session, Bufferptr,
                    "KEEP not set: link keeper table full (%d).\r",
                    FLEXNET_MAX_PORT_LINKS);
        }
        flex_flink_apply_opts();

        struct FLEX_MAP_INFO mi = {0};
        for (int k = 0; FlexNet_AXIPMapGet(a->port, k, &mi) == 1; k++)
            if (!strcasecmp(mi.call, a->call)) break;
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "Link %d:%s %s: %s, %s UDP %d%s.\r", a->port, a->call,
            rc == 0 ? "added" : "updated", o, mi.host, mi.udp,
            flex_flink_keeper(a->port, a->call) ? ", kept up from here" : "");
        if (!flex_flink_keeper(a->port, a->call))
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "The neighbour opens the link; add KEEP to open it from "
                "this node.\r");
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "Not saved. In bpq32.cfg, port %d: MAP %s %s UDP %d %s\r",
            a->port, a->call, mi.host, mi.udp, o);
        if (flex_flink_keeper(a->port, a->call))
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "  and before CONFIG: FLEXNETLINK=%s\r", a->call);
        return Bufferptr;
    }

    if (!flex_flink_is_kiss(a->port))
        return Cmdprintf(Session, Bufferptr, "Port %d is not an AXUDP or "
                         "KISS port.\r", a->port);
    if (a->host[0])
        return Cmdprintf(Session, Bufferptr,
                         "Port %d is a KISS port: no address.\r", a->port);

    struct FLEXNET_PORT_LINK * pl = flex_flink_keeper(a->port, a->call);
    BOOL fresh = pl == NULL;
    if (pl)
        pl->opts = a->opts;
    else
    {
        int krc = 0;
        pl = flex_port_link_append(a->port, a->call, a->opts, TRUE, &krc);
        if (!pl)
            return Cmdprintf(Session, Bufferptr, "Link table full (%d).\r",
                             FLEXNET_MAX_PORT_LINKS);
        pl->usable = TRUE;
        pl->next_try = time(NULL) + 1;
    }
    if (!flex_port_is_flexnet(a->port))
    {
        if (g_flex_port_count >= FLEXNET_MAX_FLEX_PORTS)
        {
            g_port_link_count--;           /* the entry just appended */
            return Cmdprintf(Session, Bufferptr,
                             "Too many FlexNet ports (%d).\r",
                             FLEXNET_MAX_FLEX_PORTS);
        }
        g_flex_ports[g_flex_port_count++] = a->port;
        Bufferptr = Cmdprintf(Session, Bufferptr,
                              "FlexNet enabled on port %d.\r", a->port);
    }
    pl->usable = TRUE;
    flex_flink_apply_opts();
    Bufferptr = Cmdprintf(Session, Bufferptr, "Link %d:%s %s: %s.\r",
                          a->port, a->call, fresh ? "added" : "updated", o);
    return Cmdprintf(Session, Bufferptr,
        "Not saved. In bpq32.cfg, port %d block: FLEXNET=YES and "
        "FLEXNETLINK=%s %s\r", a->port, a->call, o);
}

/* AXUDP entries FLINK DEL left dying (bpqaxip.c): freed once no link of
   ours to the station is left, so the DISC and its retries still reach
   it. Not before PURGE_MIN, so frames already queued leave first; a link
   of ours still there after PURGE_MAX is cut. A station a user still has
   a circuit with keeps its address until that link is gone. */
#define FLEX_FLINK_PURGE_SLOTS   16
#define FLEX_FLINK_PURGE_MIN      2   /* s */
#define FLEX_FLINK_PURGE_MAX    180   /* s */

struct FLEX_FLINK_PURGE
{
    int    port;
    char   call[12];
    time_t since;
};
static struct FLEX_FLINK_PURGE g_flink_purge[FLEX_FLINK_PURGE_SLOTS];
static int g_flink_purge_n = 0;

static void flex_flink_purge_drop(int i)
{
    (void)FlexNet_AXIPMapPurge(g_flink_purge[i].port, g_flink_purge[i].call);
    memmove(&g_flink_purge[i], &g_flink_purge[i + 1],
            sizeof(g_flink_purge[0]) * (size_t)(g_flink_purge_n - i - 1));
    g_flink_purge_n--;
}

static void flex_flink_purge_forget(int port, const char * call)
{
    for (int i = 0; i < g_flink_purge_n; i++)
        if (g_flink_purge[i].port == port && strcmp(g_flink_purge[i].call, call) == 0)
        {
            memmove(&g_flink_purge[i], &g_flink_purge[i + 1],
                    sizeof(g_flink_purge[0]) * (size_t)(g_flink_purge_n - i - 1));
            g_flink_purge_n--;
            return;
        }
}

static void flex_flink_purge_add(int port, const char * call, time_t now)
{
    if (g_flink_purge_n >= FLEX_FLINK_PURGE_SLOTS)
        flex_flink_purge_drop(0);               /* oldest goes now */
    struct FLEX_FLINK_PURGE * p = &g_flink_purge[g_flink_purge_n++];
    p->port = port;
    snprintf(p->call, sizeof(p->call), "%s", call);
    p->since = now;
}

static void flex_flink_purge_poll(time_t now)
{
    for (int i = 0; i < g_flink_purge_n; )
    {
        struct FLEX_FLINK_PURGE * p = &g_flink_purge[i];
        if (now - p->since < FLEX_FLINK_PURGE_MIN) { i++; continue; }

        UCHAR ax[7];
        struct _LINKTABLE * L = NULL;
        BOOL live = ConvToAX25((unsigned char *)p->call, ax) &&
                    FindLink(ax, (UCHAR *)MYCALL, p->port, &L) && L &&
                    L->L2STATE != 0;
        if (live && L->CIRCUITPOINTER != NULL) { i++; continue; }
        if (live && now - p->since < FLEX_FLINK_PURGE_MAX) { i++; continue; }
        if (live) CLEAROUTLINK(L);
        flex_flink_purge_drop(i);
    }
}

static char * flex_flink_del(TRANSPORTENTRY * Session, char * Bufferptr,
                             const struct FLEX_FLINK_ARGS * a)
{
    BOOL removed = FALSE;

    for (int i = 0; i < g_port_link_count; i++)
    {
        if (g_port_links[i].port != a->port ||
            strcasecmp(g_port_links[i].call, a->call) != 0) continue;
        memmove(&g_port_links[i], &g_port_links[i + 1],
                sizeof(g_port_links[0]) * (size_t)(g_port_link_count - i - 1));
        g_port_link_count--;
        removed = TRUE;
        break;
    }

    int rc = FlexNet_AXIPMapDel(a->port, a->call);
    if (rc >= 0) removed = TRUE;
    if (rc == 0) flex_flink_purge_add(a->port, a->call, time(NULL));
    if (!removed)
        return Cmdprintf(Session, Bufferptr,
                         "No FlexNet link to %s on port %d.\r",
                         a->call, a->port);

    /* After the tables, so nothing re-opens or re-adopts the link: the
       keeper is gone and the peer is no longer FlexNet-mapped. */
    int si = flex_flink_session(a->port, a->call);
    if (si >= 0)
    {
        flex_sess_event(a->call, "removed by FLINK");
        FlexNet_CloseSession(FlexNetSessions[si].LINK);
    }

    /* Then the L2 link itself, whether or not a session sat on it: a DISC
       for a connected one, and one still being opened (the keeper's SABM
       run) is abandoned rather than left retrying. A link with a circuit
       is a user's or NET/ROM's, not ours. */
    UCHAR ax[7];
    struct _LINKTABLE * L = NULL;
    BOOL l2_closed = FALSE;
    if (ConvToAX25((unsigned char *)a->call, ax) &&
        FindLink(ax, (UCHAR *)MYCALL, a->port, &L) && L &&
        L->CIRCUITPOINTER == NULL && L->L2STATE != 4)
    {
        if (flex_l2_connected(L))
        {
            L->L2RETRIES -= 1;             /* one DISC, as Cmd.c's LINKS reset */
            L->L2STATE = 4;
            L2SENDCOMMAND(L, FLEX_AX25_DISC | FLEX_AX25_PF);
        }
        else
            CLEAROUTLINK(L);
        l2_closed = TRUE;
    }

    Bufferptr = Cmdprintf(Session, Bufferptr, "Link %d:%s removed%s.\r",
                          a->port, a->call,
                          si >= 0 ? ", link closed and its routes withdrawn"
                          : l2_closed ? ", link closed" : "");
    if (rc == 1)
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "Its MAP entry from bpq32.cfg stays, without F: the station is "
            "still reachable as plain AXIP.\r");
    return Cmdprintf(Session, Bufferptr,
        "Not saved: remove it from bpq32.cfg too.\r");
}

void FlexNet_CmdLink(TRANSPORTENTRY * Session, char * Bufferptr,
                     char * CmdTail, struct CMDX * CMD)
{
    (void)CMD;
    FlexNet_Init();
    struct FLEX_FLINK_ARGS a;
    const char * err = NULL;

    if (flex_flink_parse(CmdTail, &a, &err) != 0)
    {
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "FLINK: %s.\r"
            "Usage: FLINK                list FlexNet links\r"
            "       FLINK ADD <port> <call> [F<opts>] [<host> <udp-port>] [KEEP]\r"
            "       FLINK DEL <port> <call>\r", err);
    }
    else if (a.verb == FLEX_FLINK_LIST)
        Bufferptr = flex_flink_list(Session, Bufferptr);
    else if (a.verb == FLEX_FLINK_ADD)
        Bufferptr = flex_flink_add(Session, Bufferptr, &a);
    else
        Bufferptr = flex_flink_del(Session, Bufferptr, &a);

    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* ── CE Frame Classifier ─────────────────────────────────────────────── */

static int flex_parse_ce_frame(unsigned char * data, int len)
{
    if (len <= 0) return -1;

    /* Keepalive: '2' prefix followed by any number of spaces.
       (X)Net emits 241-byte frames ('2' + 240 spaces); PC/Flexnet
       emits 201-byte frames ('2' + 200 spaces). Per the FlexNet
       protocol spec a receiver should accept any length >= 2 whose
       body after the leading '2' is whitespace. Match on prefix +
       second-byte-space; the size discrepancy alone shouldn't
       reclassify a PC/Flexnet keepalive as UNKNOWN. */
    if (len >= 2 && data[0] == '2' && data[1] == ' ')
        return CE_FRAME_KEEPALIVE;

    /* A 3-byte "1n\r" is a LINK_TIME carrying a single-digit value, not
       a status frame. Checked before the status block, which would
       otherwise claim it. See g_flexnet_lt3byte_enabled. */
    if (g_flexnet_lt3byte_enabled && len == 3 &&
        data[0] == '1' && data[1] >= '0' && data[1] <= '9' &&
        data[2] == '\r')
        return CE_FRAME_LINK_TIME;

    /* 3-byte status frames */
    if (len == 3)
    {
        if (data[0]=='3' && data[1]=='+' && data[2]=='\r')
            return CE_FRAME_STATUS_POS;
        if (data[0]=='3' && data[1]=='-' && data[2]=='\r')
            return CE_FRAME_STATUS_NEG;
        if (data[0]=='1' && data[1]=='0' && data[2]=='\r')
            return CE_FRAME_STATUS_10;
        /* "1n\r" status family for n=1..9 — sibling of STATUS_10.
           Observed shapes so far: "12\r" from xnet peers. Semantic
           not yet documented; treated as benign status notification.
           See ROADMAP.md GA item #1 and project memory. */
        if (data[0]=='1' && data[1] >= '1' && data[1] <= '9' && data[2]=='\r')
            return CE_FRAME_STATUS_1N;
    }

    /* Init handshake: '0' prefix */
    if (data[0] == '0' && len >= 2)
        return CE_FRAME_INIT;

    /* Link time: '1' prefix, > 3 bytes */
    if (data[0] == '1' && len > 3)
        return CE_FRAME_LINK_TIME;

    /* Token: '4' prefix */
    if (data[0] == '4' && len >= 3)
        return CE_FRAME_TOKEN;

    /* CE type-6 PATH_REQUEST: '6' prefix */
    if (data[0] == '6')
        return CE_FRAME_PATH_REQ;

    /* CE type-7 PATH_REPLY: '7' prefix */
    if (data[0] == '7')
        return CE_FRAME_PATH_REP;

    /* Compact record: '3' prefix (not status) */
    if (data[0] == '3')
        return CE_FRAME_COMPACT;

    return -1;
}

/* Public wrapper around flex_parse_ce_frame for L2Code's PID=F0 bypass.
   Returns the CE_FRAME_* type code if `data` is recognised as a FlexNet
   CE-shaped INFO body, or -1 otherwise.

   Caller passes the INFO bytes only (no AX.25 PID byte), exactly as
   FlexNet_ProcessCE sees them after stripping the leading PID. See
   research/ir2ufv-pcf-v2.1.35-capture-analysis-2026-06-02.md for the
   PCF PID=0xF0 demotion the L2 bypass works around. */
int FlexNet_ClassifyCEShape(unsigned char * data, int len)
{
    return flex_parse_ce_frame(data, len);
}

/* ── Compact Record Parser ───────────────────────────────────────────── */

static int flex_parse_compact_records(unsigned char * data, int len,
    struct FLEXNET_DEST_ENTRY * out, int max_entries)
{
    if (len < 4 || data[0] != '3') return 0;

    /* Work on the payload after '3' prefix */
    char payload[2048];
    int plen = len - 1;
    if (plen >= (int)sizeof(payload)) plen = (int)sizeof(payload) - 1;
    memcpy(payload, data + 1, plen);
    payload[plen] = '\0';

    /* Check for withdrawal: trailing '-\r' */
    int withdrawal = 0;
    char * end = payload + strlen(payload) - 1;
    while (end >= payload && (*end == '\r' || *end == '\n'))
        *end-- = '\0';
    if (end >= payload && *end == '-')
    {
        withdrawal = 1;
        *end-- = '\0';
    }
    while (end >= payload && *end == ' ')
        *end-- = '\0';

    const char * p = payload;
    int count = 0;

    while (*p && count < max_entries)
    {
        while (*p == ' ') p++;
        if (!*p || *p == '\r' || *p == '\n') break;

        /* CALLSIGN: 6 chars */
        if ((int)(strlen(p)) < 8) break;

        char call[FLEXNET_MAX_CALLSIGN];
        int ci = 0;
        for (int i = 0; i < 6; i++)
        {
            if (p[i] != ' ' && p[i] != '\0')
                call[ci++] = p[i];
        }
        call[ci] = '\0';
        p += 6;
        if (ci == 0) break;

        /* SSID_LO: 1 char */
        int ssid_lo = (int)(*p) - FLEXNET_SSID_BASE;
        if (ssid_lo < 0)  ssid_lo = 0;
        if (ssid_lo > 15) ssid_lo = 15;
        p++;

        /* SSID_HI: 1 char */
        int ssid_hi = (int)(*p) - FLEXNET_SSID_BASE;
        if (ssid_hi < 0)  ssid_hi = 0;
        if (ssid_hi > 15) ssid_hi = 15;
        p++;

        /* RTT: digits */
        char rtt_buf[8] = {0};
        int ri = 0;
        while (*p && isdigit((unsigned char)*p) && ri < 6)
            rtt_buf[ri++] = *p++;
        int rtt = ri ? atoi(rtt_buf) : 0;
        if (withdrawal) rtt = FLEXNET_RTT_INFINITY;

        memset(&out[count], 0, sizeof(out[count]));
        strncpy(out[count].callsign, call, FLEXNET_MAX_CALLSIGN - 1);
        out[count].ssid_lo     = ssid_lo;
        out[count].ssid_hi     = ssid_hi;
        out[count].rtt         = rtt;
        out[count].is_infinity = (rtt >= FLEXNET_RTT_INFINITY);
        count++;

        while (*p == ' ') p++;
    }

    return count;
}

/* ── Destination Table Merge ─────────────────────────────────────────── */

/* Resolve neighbor callsign from port number */
static void flex_get_neighbor_call(int port, char * buf, int buflen)
{
    buf[0] = '\0';
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * s = &FlexNetSessions[i];
        if (s->active && s->port == port && s->LINK)
        {
            ConvFromAX25(s->LINK->LINKCALL, buf);
            /* Trim trailing spaces */
            int slen = strlen(buf);
            while (slen > 0 && buf[slen - 1] == ' ')
                buf[--slen] = '\0';
            return;
        }
    }
}

static int flex_find_dest(const char * call, int ssid_lo, int ssid_hi)
{
    for (int i = 0; i < FlexNetDestCount; i++)
    {
        if (strcasecmp(FlexNetDests[i].callsign, call) == 0 &&
            FlexNetDests[i].ssid_lo == ssid_lo &&
            FlexNetDests[i].ssid_hi == ssid_hi)
            return i;
    }
    return -1;
}

static void flex_learned_add(int sess_idx,
                             const struct FLEXNET_DEST_ENTRY * route)
{
    if (sess_idx < 0 || sess_idx >= g_flex_max_sessions) return;
    if (!route || !route->callsign[0]) return;
    /* Withdrawal records (RTT=60000) still go into learned[] so the
       next periodic re-advert can poison-reverse the destination
       downstream. */
    struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[sess_idx];

    /* Find existing entry by (callsign, ssid_lo, ssid_hi) */
    for (int i = 0; i < st->count; i++)
    {
        struct FLEXNET_LEARNED_ROUTE * r = &st->routes[i];
        if (r->ssid_lo == route->ssid_lo && r->ssid_hi == route->ssid_hi &&
            strncmp(r->dest_call, route->callsign,
                    FLEXNET_MAX_CALLSIGN) == 0)
        {
            if (r->rtt_at_neighbour != route->rtt)
            {
                r->rtt_at_neighbour = route->rtt;
                st->dirty = TRUE;
                /* RFC §5.2/§5.3 trigger (a) — the RTT this peer reports
                   moved, so what we'd tell everyone else about this
                   destination moved with it. Split-horizon is inside
                   flex_advertise_check's source walk; the drain call is
                   what lets a change on a quiet link go out at once on
                   accumulated bucket credit. */
                for (int pi = 0; pi < g_flex_max_sessions; pi++)
                {
                    if (pi == sess_idx) continue;
                    if (!FlexNetSessions[pi].active) continue;
                    flex_advertise_check(pi, r->dest_call,
                                         r->ssid_lo, r->ssid_hi, FALSE);
                    flex_advertise_drain(pi);
                }
            }
            r->last_heard = time(NULL);
            return;
        }
    }
    /* New entry — append if there's room */
    if (st->count >= g_flex_max_routes)
    {
        if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: learned[] full for session %d "
                    "— dropping new route %s (%d-%d)",
                    sess_idx, route->callsign,
                    route->ssid_lo, route->ssid_hi);
        return;
    }
    struct FLEXNET_LEARNED_ROUTE * r = &st->routes[st->count++];
    strncpy(r->dest_call, route->callsign, FLEXNET_MAX_CALLSIGN - 1);
    r->dest_call[FLEXNET_MAX_CALLSIGN - 1] = '\0';
    r->ssid_lo = route->ssid_lo;
    r->ssid_hi = route->ssid_hi;
    r->rtt_at_neighbour = route->rtt;
    r->last_heard = time(NULL);
    st->dirty = TRUE;

    /* Trigger (a) for a brand-new destination — a change from nothing. */
    for (int pi = 0; pi < g_flex_max_sessions; pi++)
    {
        if (pi == sess_idx) continue;
        if (!FlexNetSessions[pi].active) continue;
        flex_advertise_check(pi, r->dest_call, r->ssid_lo, r->ssid_hi, FALSE);
        flex_advertise_drain(pi);
    }

    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: learned %s (%d-%d) RTT=%d "
                "from session %d (total learned=%d)",
                r->dest_call, r->ssid_lo, r->ssid_hi,
                r->rtt_at_neighbour, sess_idx, st->count);
}

/* Q/T of session si's link as FL prints it ((own + peer) / 2, rounded
 * half up, at least 1), or -1 while neither side has measured it. */
static int flex_sess_link_qt(int si)
{
    if (si < 0 || si >= g_flex_max_sessions || !FlexNetSessions[si].active)
        return -1;
    const struct FLEXNET_SESSION * sess = &FlexNetSessions[si];
    int own = sess->lt_sample_count ? (int)sess->our_link_time : -1;
    int peer = sess->peer_lt_count
        ? (int)(sess->peer_link_time > 99999 ? 99999 : sess->peer_link_time)
        : -1;
    return flex_fl_qt_avg(own, peer, 1);
}

/* v2.15 — the cost of an offer from session si, as this node chooses
 * routes by it and shows it in D: the offer AS RECEIVED ('+' penalty
 * already in `rtt`). Captures of (X)Net on 2026-12-31 show why nothing
 * is added: (X)Net sends its own T plus its own rtt on the link it sends
 * on (T+0 on links where its rtt is 0, T+2 where it is 2) and lists a
 * received offer unchanged (only '+' adds 2000), so the link between two
 * nodes is in the offer already, put there by the sender.
 * The exception is the neighbour's own row, entered at cost 1 when the
 * link comes up: (X)Net never advertises its own call, so that row costs
 * the link's Q/T (plus the link's '+' penalty, if any). */
static int flex_offer_cost(int rtt, int si, const char * call,
                           int ssid_lo, int ssid_hi)
{
    if (rtt >= FLEXNET_RTT_INFINITY) return FLEXNET_RTT_INFINITY;
    if (!flex_dest_is_session_peer(si, call, ssid_lo, ssid_hi))
        return rtt;
    int qt = flex_sess_link_qt(si);
    if (qt <= 0) return rtt;
    int c = flex_link_opts_cost(flex_sess_link_opts(si), qt);
    return c < FLEXNET_RTT_INFINITY ? c : FLEXNET_RTT_INFINITY - 1;
}

/* B-2: choose a destination's next hop again from what the active
 * sessions offer now (learned[]), by the same rule as flex_dtable_merge()
 * (flex_offer_cost) and keeping the incumbent on a tie (§7.2).
 *
 * Needed whenever the current source goes away or changes its offer.
 * Before v2.6.1 the D table only ever moved when a peer happened to send
 * a better record: a withdrawal from the current next hop set the row to
 * infinity although another neighbour still offered it, and the ghost
 * reaper left rows finite but pointing at no session — on 2026-10-11
 * IW2OHX-13's FL counted 80 of its 213 destinations, and CQ0PPA/N2MH-0
 * stayed "via IW2OHX-14" although -14 no longer had them
 * (research/qa_v2.6.0_2026-10-11/QA_REPORT.md, B-2).
 *
 * Without learned[] (FLEXNETTRANSIT NO) there is nothing to choose from
 * and the row goes to infinity, as FlexNet_CloseSession always did. */
/* The session whose current offer for row idx is cheapest from here,
   or -1; the incumbent keeps a tie (§7.2). *eff_out is the offer with
   its link penalty. Changes nothing. */
static int flex_dest_best_offer(int idx, int * eff_out)
{
    const struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[idx];
    int best_si = -1, best_eff = FLEXNET_RTT_INFINITY;
    int best_here = FLEXNET_RTT_INFINITY;

    for (int si = 0; g_flexnet_transit_enabled && si < g_flex_max_sessions;
         si++)
    {
        if (!FlexNetSessions[si].active) continue;
        const struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[si];
        for (int ri = 0; ri < st->count; ri++)
        {
            const struct FLEXNET_LEARNED_ROUTE * lr = &st->routes[ri];
            if (lr->ssid_lo != d->ssid_lo || lr->ssid_hi != d->ssid_hi)
                continue;
            if (strncmp(lr->dest_call, d->callsign, FLEXNET_MAX_CALLSIGN) != 0)
                continue;
            if (lr->rtt_at_neighbour <= 0 ||
                lr->rtt_at_neighbour >= FLEXNET_RTT_INFINITY)
                break;
            int eff  = flex_link_opts_cost(flex_sess_link_opts(si),
                                           lr->rtt_at_neighbour);
            int here = flex_offer_cost(eff, si, d->callsign,
                                       d->ssid_lo, d->ssid_hi);
            if (here < best_here ||
                (here == best_here && si == d->via_session_idx))
            {
                best_si = si;  best_eff = eff;  best_here = here;
            }
            break;
        }
    }

    *eff_out = best_eff;
    return best_si;
}

static void flex_dest_reelect(int idx)
{
    struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[idx];
    int best_eff = FLEXNET_RTT_INFINITY;
    int best_si = flex_dest_best_offer(idx, &best_eff);

    d->last_updated = time(NULL);
    if (best_si < 0)
    {
        d->rtt             = FLEXNET_RTT_INFINITY;
        d->is_infinity     = 1;
        d->via_session_idx = -1;
        return;
    }
    char via[20] = {0};
    flex_sess_peer_call(&FlexNetSessions[best_si], via, sizeof(via));
    d->rtt             = best_eff;
    d->is_infinity     = 0;
    d->via_session_idx = best_si;
    d->port            = FlexNetSessions[best_si].port;
    if (via[0])
    {
        strncpy(d->via_callsign, via, FLEXNET_MAX_CALLSIGN - 1);
        d->via_callsign[FLEXNET_MAX_CALLSIGN - 1] = '\0';
    }
}

/* Re-choose every row routed through session `si` — call after that
   session has been deactivated, so it no longer counts as a source —
   and every finite row routed through no session at all (orphans left
   by builds before v2.6.1). */
static void flex_dest_reelect_via(int si)
{
    for (int i = 0; i < FlexNetDestCount; i++)
    {
        struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[i];
        if (d->via_session_idx == si ||
            (d->via_session_idx < 0 && d->rtt < FLEXNET_RTT_INFINITY))
        {
            BOOL was_up = d->rtt < FLEXNET_RTT_INFINITY;
            char was_via[FLEXNET_MAX_CALLSIGN];
            snprintf(was_via, sizeof(was_via), "%s", d->via_callsign);
            flex_dest_reelect(i);
            flex_rlog_dest(d, was_up, was_via);
        }
    }
}

/* v2.14.1 — re-choose every finite row's next hop from the current
 * offers, on a timer. A row only moved when a peer sent something, but
 * a neighbour's own row moves with its link's Q/T (flex_offer_cost), and
 * flex_expected_rtt() advertises from those live link times. The two
 * drifted apart on IW2OHX-4 (2026-12-30): IQ2LB 0-3 had gone via
 * IW2OHX-14 (34) while both direct RF links were slow, stayed there
 * for hours once they recovered (17 and 43), and -4 meanwhile offered
 * -14 the direct cost 18 — so -14 sent IQ2LB traffic to -4 and -4
 * sent it back. A row with no finite offer is left alone here: only a
 * withdrawal or a session's end takes a route away. */
static void flex_dest_reelect_all(void)
{
    if (!g_flexnet_transit_enabled) return;
    for (int i = 0; i < FlexNetDestCount; i++)
    {
        struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[i];
        if (d->rtt >= FLEXNET_RTT_INFINITY || d->via_session_idx < 0)
            continue;
        int eff = FLEXNET_RTT_INFINITY;
        int si = flex_dest_best_offer(i, &eff);
        if (si < 0 || (si == d->via_session_idx && eff == d->rtt))
            continue;
        char was_via[FLEXNET_MAX_CALLSIGN];
        snprintf(was_via, sizeof(was_via), "%s", d->via_callsign);
        flex_dest_reelect(i);
        flex_rlog_dest(d, TRUE, was_via);
    }
}

/* Cost 0 is how (X)Net announces that it has lost its route to a
 * destination (PROTOCOL_SPEC §7.4, capture 2026-11-17): one record when
 * the neighbour that was the destination goes away, a whole batch when a
 * neighbour that carried many destinations does. It withdraws the
 * sender's offer; it is not a cost. Skipping it as a "refresh marker"
 * (v2.1-v2.10, after flexnetd v0.7.5) left the destination installed via
 * a path that no longer existed. A destination we do not hold has nothing
 * to withdraw, so that record is dropped. */
#define FLEX_RTT0_NONE      0   /* not a cost-0 record: merge as is   */
#define FLEX_RTT0_WITHDRAW  1   /* rewritten in place to a withdrawal */
#define FLEX_RTT0_DROP      2   /* unknown destination: ignore        */

static int flex_rtt0_rewrite(struct FLEXNET_DEST_ENTRY * rec, BOOL known)
{
    if (rec->rtt != 0 || rec->is_infinity)
        return FLEX_RTT0_NONE;
    if (!known)
        return FLEX_RTT0_DROP;
    rec->rtt         = FLEXNET_RTT_INFINITY;
    rec->is_infinity = 1;
    return FLEX_RTT0_WITHDRAW;
}

static int flex_dtable_merge(struct FLEXNET_DEST_ENTRY * incoming,
                              struct FLEXNET_SESSION * sess)
{
    int  port = sess ? sess->port : 0;
    int  sess_idx = sess ? (int)(sess - FlexNetSessions) : -1;

    /* v2.3 — a local call is ours at rtt=1 by definition. A peer
       advertising it back is echoing us; learning that would give it a
       second, worse route through the peer and hand it to the transit
       advertiser. */
    if (flex_local_covers(incoming->callsign,
                          incoming->ssid_lo, incoming->ssid_hi))
    {
        g_flexnet_local_echo_skips++;
        return 0;
    }

    /* A copy, so the caller's record keeps the cost the peer sent. From
       here on a cost-0 record takes the withdrawal path: failover to the
       next-best neighbour, or infinity and poison onward. */
    struct FLEXNET_DEST_ENTRY lost;
    if (incoming->rtt == 0 && !incoming->is_infinity)
    {
        lost = *incoming;
        BOOL known = flex_find_dest(lost.callsign,
                                    lost.ssid_lo, lost.ssid_hi) >= 0;
        if (flex_rtt0_rewrite(&lost, known) == FLEX_RTT0_DROP)
        {
            g_flexnet_rtt0_skips++;
            return 0;
        }
        g_flexnet_rtt0_withdrawn++;
        FlexNet_Log("RTT0-WITHDRAW: %s (%d-%d) from session %d",
                    lost.callsign, lost.ssid_lo, lost.ssid_hi, sess_idx);
        incoming = &lost;
    }

    /* Resolve neighbour callsign from this session's LINK (informational).
       char[20]: ConvFromAX25 space-fills exactly 10 bytes and writes NO
       terminator, so a 10-byte buffer left strlen() running into the
       stack; on the Windows build that stored "IQ2LB    " as via_callsign
       and the session lookup for the neighbour failed (2026-10-08). */
    char via[20] = {0};
    if (sess && sess->LINK)
    {
        ConvFromAX25(sess->LINK->LINKCALL, via);
        int sl = (int)strlen(via);
        while (sl > 0 && via[sl-1] == ' ') via[--sl] = '\0';
    }

    /* v2.4 '+' — applied as the route is RECEIVED, so it steers our
       own choice between neighbours as well as what we re-advertise.
       learned[] keeps the cost the peer reported: flex_expected_rtt()
       adds the penalty there, and adding it here as well would count
       it twice. */
    int eff_rtt = flex_link_opts_cost(flex_sess_link_opts(sess_idx),
                                      incoming->rtt);

    int idx = flex_find_dest(incoming->callsign,
                             incoming->ssid_lo, incoming->ssid_hi);
    if (idx >= 0)
    {
        /* Multi-neighbour cost-based selection: prefer the lowest-RTT
           announcement across all neighbours. A neighbour can also
           refresh its own entry (same session_idx) and a withdrawn
           route from the current chosen neighbour always wins so the
           entry can fail over. */
        int existing_is_current = (FlexNetDests[idx].via_session_idx == sess_idx);
        BOOL was_up = FlexNetDests[idx].rtt < FLEXNET_RTT_INFINITY;
        char was_via[FLEXNET_MAX_CALLSIGN];
        snprintf(was_via, sizeof(was_via), "%s", FlexNetDests[idx].via_callsign);
        /* v2.15 — compare offers as received (flex_offer_cost): the
           sender has already added its link time to us. A slow RF
           neighbour's routes still cost more, because that neighbour
           adds its rtt on the RF link. rtt itself stays as reported. */
        int new_is_better =
            (flex_offer_cost(eff_rtt, sess_idx, incoming->callsign,
                             incoming->ssid_lo, incoming->ssid_hi) <
             flex_offer_cost(FlexNetDests[idx].rtt,
                             FlexNetDests[idx].via_session_idx,
                             FlexNetDests[idx].callsign,
                             FlexNetDests[idx].ssid_lo,
                             FlexNetDests[idx].ssid_hi));
        int new_is_withdraw_from_current =
            existing_is_current && incoming->is_infinity;

        if (existing_is_current || new_is_better || new_is_withdraw_from_current)
        {
            FlexNetDests[idx].rtt              = eff_rtt;
            FlexNetDests[idx].is_infinity      = incoming->is_infinity;
            FlexNetDests[idx].port             = port;
            FlexNetDests[idx].via_session_idx  = sess_idx;
            FlexNetDests[idx].last_updated     = time(NULL);
            if (via[0])
                strncpy(FlexNetDests[idx].via_callsign, via,
                        FLEXNET_MAX_CALLSIGN - 1);
        }
        /* v2.2 — also record into the per-session learned[] table,
           so the periodic transit re-advertiser can see it. */
        if (g_flexnet_transit_enabled)
        {
            flex_learned_add(sess_idx, incoming);
            /* B-2 — the current next hop changed its offer (worse, or
               withdrawn): another neighbour may now be the cheaper one. */
            if (existing_is_current)
                flex_dest_reelect(idx);
        }
        flex_rlog_dest(&FlexNetDests[idx], was_up, was_via);
        return 2;  /* updated */
    }

    /* New entry */
    if (FlexNetDestCount < g_flex_max_dests)
    {
        memcpy(&FlexNetDests[FlexNetDestCount], incoming,
               sizeof(struct FLEXNET_DEST_ENTRY));
        FlexNetDests[FlexNetDestCount].rtt              = eff_rtt;
        FlexNetDests[FlexNetDestCount].port             = port;
        FlexNetDests[FlexNetDestCount].via_session_idx  = sess_idx;
        FlexNetDests[FlexNetDestCount].last_updated     = time(NULL);
        if (via[0])
            strncpy(FlexNetDests[FlexNetDestCount].via_callsign, via,
                    FLEXNET_MAX_CALLSIGN - 1);
        flex_rlog_dest(&FlexNetDests[FlexNetDestCount], FALSE, "");
        FlexNetDestCount++;
        /* v2.2 — record into per-session learned[] table */
        if (g_flexnet_transit_enabled)
            flex_learned_add(sess_idx, incoming);
        return 1;
    }

    return 0;  /* Table full */
}

/* ── Frame Builders ──────────────────────────────────────────────────── */

/* Emit a CE keepalive that mirrors the peer's last KA shape.
 *
 * Wire observation (2026-05-25, IR2UFV↔IW2OHX-12 24-min capture):
 *   - (X)Net peers emit 241 B: '2' + 240 spaces, no terminator.
 *   - PC/Flexnet peers emit 201 B: '2' + 199 spaces + CR (0x0d).
 * PC/Flexnet silently discards inbound KAs whose final byte isn't CR.
 * That caused IR2UFV's echoed-241-B KAs to be ignored by IW2OHX-12 →
 * link-time decayed to infinity → DISC every ~5 min.
 *
 * Fix: echo the same length & terminator we last accepted from this peer.
 * Before any KA from the peer (initial outbound KA after SABM), or when
 * sess is NULL, fall back to the (X)Net default. The receive-side parser
 * is already permissive (flex_parse_ce_frame: any length, terminator
 * optional), so PC/Flexnet's 201-B-with-CR shape still classifies as KA
 * when fed back here.
 */
static int flex_build_keepalive(unsigned char * buf, int buflen,
                                const struct FLEXNET_SESSION * sess)
{
    if (buflen < FLEXNET_KEEPALIVE_LEN) return -1;

    /* v2.1.13 — universal 241 B + trailing space (no CR), matching
       flexnetd's ce_proto.c:84-86 and PROTOCOL_SPEC.md §2.5. Drops
       v2.1.10's per-session peer_ka shape mirror: empirical evidence
       2026-05-27 showed PCF's link-table saturation isn't caused by
       KA shape, but by negative-delta wrap on rate-limit-violating
       LT replies (see flex_send_link_time below). flexnetd hardcodes
       this single shape regardless of peer flavour and gets correctly
       probed by PCF on IW2OHX-4, so the per-session mirror was
       chasing the wrong variable. (void)sess kept for signature. */
    (void)sess;
    int len            = FLEXNET_KEEPALIVE_LEN;  /* 241 B */
    unsigned char term = ' ';                    /* trailing space, no CR */

    buf[0] = '2';
    memset(buf + 1, ' ', (size_t)(len - 1));
    buf[len - 1] = term;
    return len;
}

static int flex_build_link_time(unsigned char * buf, int buflen, int value)
{
    char tmp[16];
    int len = snprintf(tmp, sizeof(tmp), "1%d\r", value);
    if (len < 0 || len >= buflen) return -1;
    memcpy(buf, tmp, len);
    return len;
}

/* ── Link-time IIR filter (item #5) ──────────────────────────────────── */
/*
 * Samples come from CE LT round-trips: we stamp lt_tx_tick on every LT
 * we send; on the peer's next CE LT (their reply) we fold the delta
 * into lt_smoothed_10ms with the 3:1 IIR flexnetd uses at
 * poll_cycle.c:864-868. Smoothed value, rounded to 100ms wire units
 * and clamped to PCFlexnet's 12-bit cap, becomes our_link_time for
 * subsequent outbound LT frames. Only one outstanding pending LT per
 * session — a fresh TX overwrites an unmatched stamp.
 */

/* Item #3 (v1.3.6) — wire LT value sent on every CE LT frame.
   Matches flexnetd's poll_cycle.c:531 hardcoded 2 and pre-v1.3.4
   linbpq-flexnet behavior. We keep the IIR-smoothed value in
   sess->our_link_time up-to-date for internal logging and future
   use (see flex_link_time_sample), but the CE LT round-trip we
   sample is dominated by the peer's reply scheduling, not network
   latency, so advertising the IIR output on the wire inflates
   xnet's T column display (peers see T=54-65 instead of the
   healthy T=1-3 range) and skews link-quality routing.

   v2.1.28 — wire LT bumped from 2 → 5 to match the v2.1.24 30 s
   KA cadence. PC/Flexnet computes its `link.ts` window from our
   advertised LT value as `(smoothed + 4) * 32` × 100 ms ticks =
   (5+4)*32 = 288 ticks = 28.8 s for LT=5. Our KA at 30 s lands
   ~1.2 s past `link.ts`, so PCF's per-sample measurement
   becomes ~12 ticks instead of the ~100 ticks we observed
   pre-v2.1.28 (which was 30 s − 19.2 s for LT=2's 19.2 s
   `link.ts`). Coupled with the v2.1.24 KA threshold dropped from
   30 → 29 s (see FlexNet_Timer), samples land at the link.ts
   boundary + ~2 ticks → cost row on PCF's L * settles at the
   single-digit value xnet peers display. */
#define FLEXNET_WIRE_LT 5

/* v2.9.1 — the value our type-1 frames carry. (X)Net shows a FlexNet
   link's Q/T as the average of its own link time and the one we report
   (fitted on every F row of a live (X)Net L, 2026-10-25), so a constant
   halves or doubles the cost it assigns us: an RF link we measure at 13 s
   read as 6.7 s at the far end. Report our own smoothed measurement to
   every peer except PC/Flexnet, whose link.ts window is derived from this
   value and tuned to the constant above (v2.1.28), and until the first
   round trip has been measured. The v1.3.x objection to the IIR value
   (T=54-65 on AXUDP) no longer holds: it reads 1-2 there since v2.1.13's
   reply rate limit, the same as the (X)Net peer's own measurement. */
static int flex_wire_lt_value(BOOL pcf, uint32_t samples, int our_lt)
{
    if (pcf || samples == 0) return FLEXNET_WIRE_LT;
    if (our_lt < 1) return 1;
    if (our_lt > 4095) return 4095;
    return our_lt;
}

/* v2.1.13 — LT-reply rate-limit gate.
 * PCFlexnet's internal expected-reply timestamp is:
 *     link.ts = now + (smoothed + 4) * 32         (smoothed < 96, 100 ms ticks)
 *     link.ts = now + 3200                        (otherwise)
 * = 12.8 s to 320 s. A type-1 LT reply that arrives BEFORE link.ts
 * makes PCF compute `delta = now - link.ts < 0`, which wraps and clamps
 * the sample to 4095 (12-bit RTT field cap). That's precisely the
 * IR2UFV ↔ IW2OHX-12 saturation we've been chasing — found in flexnetd's
 * poll_cycle.c:508-522 commentary on 2026-05-27.
 *
 * Rate-limit windows below mirror flexnetd's per-port-flavor defaults:
 *   PCF peers      (peer_ka_term == '\r')  : 320 s
 *   (X)Net + unknown                       :  20 s
 *
 * Initial LT during the session-start handshake is unrestricted —
 * last_lt_tx is zero on first call, so `now - 0 >= interval` is always
 * true. Subsequent replies are dropped silently until the window opens
 * again; the peer's KA cadence is unaffected. */
/* v2.1.31 — revert FLEXNET_LT_INTERVAL_PCF back to 320 s.
   The v2.1.29 reduction to 25 s was based on a wrong model of
   PCF's sample math. Wire study on 2026-05-31 confirmed the
   original v2.1.13 rationale: PCF's link.ts = now + (smoothed+4)*32
   ticks (100 ms). When smoothed is high (e.g. 4095 right after
   a fresh INIT or L2-cycle), link.ts is +21.86 min from each PCF
   LT TX. A reply arriving before link.ts produces a NEGATIVE
   delta that wraps to 4095 and pins smoothed at the cap — the
   wire trace at 23:01-23:04 confirmed PCF reporting `14095\r`
   continuously under v2.1.29's 25 s rate-limit.
   320 s sits at the high end of the link.ts window for any
   reasonable smoothed value (PCF clamps at smoothed=92 → link.ts
   = 320 s exactly), so our LT lands at-or-after link.ts, delta
   is positive small, and PCF's IIR converges downward over a
   few cycles. */
#define FLEXNET_LT_INTERVAL_PCF     320  /* seconds */
#define FLEXNET_LT_INTERVAL_XNET     20  /* seconds */

/* Minimum seconds between two type-1 frames to one peer.
 *
 * @param ka_term  last byte of the peer's keepalives (0 = none seen yet)
 * @param slow     TRUE if the peer is a slow poller (flex_ka_gap_is_slow)
 * @return 0 for a slow poller: it times each poll against our next type-1
 *         and polls only every 300 s, so every poll is answered at once.
 *         320 s for PC/Flexnet, 20 s otherwise.
 */
static int flex_lt_interval(unsigned char ka_term, BOOL slow)
{
    if (slow) return 0;
    return ka_term == '\r' ? FLEXNET_LT_INTERVAL_PCF : FLEXNET_LT_INTERVAL_XNET;
}

static int flex_send_link_time(LINKTABLE * LINK,
                               struct FLEXNET_SESSION * sess)
{
    time_t now      = time(NULL);
    int interval   = sess != NULL
                     ? flex_lt_interval(sess->peer_ka_term, sess->peer_polls_slow)
                     : FLEXNET_LT_INTERVAL_XNET;
    if (sess != NULL && sess->last_lt_tx != 0 &&
        (now - sess->last_lt_tx) < interval)
    {
        /* Within the suppression window — drop silently. The wire-level
           LT cycle should drive against link.ts not against our peer's
           every poke. */
        return 0;
    }

    unsigned char lt[16];
    int value = sess ? flex_wire_lt_value(flex_peer_is_pcf(sess),
                                          sess->lt_sample_count,
                                          sess->our_link_time)
                     : FLEXNET_WIRE_LT;
    int ltlen = flex_build_link_time(lt, sizeof(lt), value);
    if (ltlen <= 0) return -1;

    flex_send_frame(LINK, FLEXNET_PID_CE, lt, ltlen);

    if (sess != NULL)
        sess->last_lt_tx = now;
    sess->lt_tx_tick    = flex_get_ticks_10ms();
    sess->lt_tx_pending = TRUE;
    return ltlen;
}

static void flex_link_time_sample(struct FLEXNET_SESSION * sess)
{
    if (!sess->lt_tx_pending) return;

    uint32_t now    = flex_get_ticks_10ms();
    uint32_t sample = now - sess->lt_tx_tick;   /* wrap-safe uint32 sub */

    /* Discard sample==0 (clock-granularity edge) and >60s (mis-pairing
       or process stall). 6000 ticks = 60s at 10ms granularity. */
    if (sample == 0 || sample > 6000U)
    {
        sess->lt_tx_pending = FALSE;
        return;
    }

    if (sess->lt_sample_count == 0)
        sess->lt_smoothed_10ms = sample;                          /* seed */
    else
        sess->lt_smoothed_10ms =
            (sess->lt_smoothed_10ms * 3U + sample) / 4U;          /* IIR  */
    sess->lt_sample_count++;

    /* 10ms ticks → 100ms wire units, round to nearest, clamp [1, 4095].
       "10\r" on the wire is CE_FRAME_STATUS_10, a different frame type
       — so the floor must be 1, not 0. */
    uint32_t wire = (sess->lt_smoothed_10ms + 5U) / 10U;
    if (wire < 1U)    wire = 1U;
    if (wire > 4095U) wire = 4095U;
    sess->our_link_time = (int)wire;

    sess->lt_tx_pending = FALSE;

    /* Trigger (b) + §15 Q6 dampening. Every route learned from this
       peer is advertised as learned_rtt + our link RTT to it, so a
       real move in that link RTT invalidates what we told the other
       peers. Gated on >= 1 wire tick (100 ms) from the last anchor:
       re-walking 200+ learned routes on each IIR wiggle would be
       pathological, and the per-record jitter floor in
       flex_advertise_check would suppress almost all of it anyway. */
    if (g_flexnet_transit_enabled)
    {
        int lt_idx = (int)(sess - FlexNetSessions);
        if (lt_idx >= 0 && lt_idx < g_flex_max_sessions)
        {
            struct FLEXNET_LEARNED_STATE * lst = &FlexNetLearned[lt_idx];
            int anchor = lst->lt_anchor;
            int moved  = (sess->our_link_time > anchor)
                         ? sess->our_link_time - anchor
                         : anchor - sess->our_link_time;
            if (moved >= FLEXNET_REFRESH_THRESHOLD_ABS && lst->count > 0)
            {
                lst->lt_anchor = sess->our_link_time;
                for (int pi = 0; pi < g_flex_max_sessions; pi++)
                {
                    if (pi == lt_idx) continue;
                    if (!FlexNetSessions[pi].active) continue;
                    for (int ri = 0; ri < lst->count; ri++)
                        flex_advertise_check(pi, lst->routes[ri].dest_call,
                                             lst->routes[ri].ssid_lo,
                                             lst->routes[ri].ssid_hi, FALSE);
                    flex_advertise_drain(pi);
                }
            }
            else if (moved >= FLEXNET_REFRESH_THRESHOLD_ABS)
            {
                lst->lt_anchor = sess->our_link_time;
            }
        }
    }

    if (FLEXNET_DEBUG)
    {
        char nbr[20] = {0};
        ConvFromAX25(sess->LINK->LINKCALL, nbr);
        { int sl = (int)strlen(nbr);
          while (sl > 0 && nbr[sl-1] == ' ') nbr[--sl] = '\0'; }
        FlexNet_Info("FlexNet: lt_sample peer=%s sample=%u smoothed=%u "
                      "wire=%u (n=%u)", nbr,
                      (unsigned)sample,
                      (unsigned)sess->lt_smoothed_10ms,
                      (unsigned)wire,
                      (unsigned)sess->lt_sample_count);
    }
}

static int flex_build_init(unsigned char * buf, int buflen, int max_ssid)
{
    if (buflen < 5) return -1;
    buf[0] = 0x30;                     /* init marker */
    buf[1] = (unsigned char)(0x30 + max_ssid);
    buf[2] = 0x25;                     /* capability flags */
    buf[3] = 0x21;
    buf[4] = 0x0D;                     /* CR terminator */
    return 5;
}

/* One compact record, WITHOUT the '3' frame prefix and without the
 * terminating '\r'. Several of these pack into one frame; see
 * FLEXNET_ADVERT_FRAME_BYTES. Returns bytes written, or -1 if the
 * record does not fit in `buflen`.
 */
static int flex_build_route_rec(unsigned char * buf, int buflen,
    const char * callsign, int ssid_lo, int ssid_hi, int rtt)
{
    char tmp[32];
    /* Backstop: never emit a finite cost a peer cannot represent. See
       FLEXNET_RTT_WIRE_MAX. The withdrawal sentinel passes through
       unchanged — it is a signal, not a measurement. */
    if (rtt > FLEXNET_RTT_WIRE_MAX && rtt < FLEXNET_RTT_INFINITY)
        rtt = FLEXNET_RTT_WIRE_MAX;
    int len = snprintf(tmp, sizeof(tmp), "%-6.6s%c%c%d ",
        callsign,
        (char)(FLEXNET_SSID_BASE + ssid_lo),
        (char)(FLEXNET_SSID_BASE + ssid_hi),
        rtt);
    if (len < 0 || len >= buflen) return -1;
    memcpy(buf, tmp, len);
    return len;
}

/* Our own frame: the node record, then every advertised local call, all
 * at rtt=1, in ONE frame — one '3', N records, one '\r', the shape
 * flex_advertise_drain() packs. See FLEXNET_LOCAL_REC_BYTES for why it
 * must stay one frame. Returns bytes written, or -1 if it does not fit.
 */
static int flex_build_own_frame(unsigned char * buf, int buflen,
    const char * mybase, int ssid_lo, int ssid_hi,
    const struct FLEXNET_LOCAL_CALL * locals, int n_locals)
{
    if (buflen < 3) return -1;
    int pos = 0;
    buf[pos++] = '3';

    /* -1 reserves the terminating '\r'. */
    int rl = flex_build_route_rec(buf + pos, buflen - pos - 1,
                                  mybase, ssid_lo, ssid_hi, 1);
    if (rl < 0) return -1;
    pos += rl;

    for (int i = 0; i < n_locals; i++)
    {
        if (locals[i].state != FLEX_LOCAL_BOUND) continue;
        rl = flex_build_route_rec(buf + pos, buflen - pos - 1,
                                  locals[i].base, locals[i].ssid,
                                  locals[i].ssid, 1);
        if (rl < 0) return -1;
        pos += rl;
    }

    buf[pos++] = '\r';
    return pos;
}

/* ── Send Helpers ────────────────────────────────────────────────────── */

static void flex_send_frame(LINKTABLE * LINK, unsigned char pid,
    unsigned char * data, int len)
{
    /* Allocate a BPQ message buffer and queue it for transmission */
    struct DATAMESSAGE * Msg;

    Msg = (struct DATAMESSAGE *)GetBuff();
    if (!Msg) return;

    Msg->PID = pid;
    memcpy(Msg->L2DATA, data, len);
    Msg->LENGTH = len + MSGHDDRLEN + 1;  /* +1 for PID byte */

    C_Q_ADD(&LINK->TX_Q, (UINT *)Msg);
    LINK->L2ACKREQ = 0;  /* Trigger send */
}

/* The init byte declares the highest SSID this node hosts on its
   callsign; FLEXNETSSIDRANGE widens it so the range we advertise is not
   clamped by the peer to the node SSID. Returns the max SSID declared,
   or -1 if no INIT could be built. */
static int flex_send_init(LINKTABLE * LINK, struct FLEXNET_SESSION * sess)
{
    int node_ssid = (MYCALL[6] >> 1) & 0x0F;
    int init_max  = (g_flexnet_ssid_hi >= 0) ? g_flexnet_ssid_hi : node_ssid;
    unsigned char init[8];
    int ilen = flex_build_init(init, sizeof(init), init_max);
    if (ilen > 0)
    {
        flex_send_frame(LINK, FLEXNET_PID_CE, init, ilen);
        sess->last_init_tx = time(NULL);
        return init_max;
    }
    return -1;
}

/* ── v2.2 rc4 — Event-Driven Route Re-Advertisement (RFC §5) ────────── */
/*
 * The rc1-rc3 model advertised on a clock: every N seconds, push a
 * capped slice of learned[] at each peer and rotate a cursor so the
 * rest went out on later cycles. It failed three times. rc1 had no cap
 * and put 326-403 back-to-back records into PC/Flexnet, which saturated
 * its RTT at 4095 and left it in a broken state that does not
 * self-recover. rc2 capped at 8 records per 120 s, which was clean on
 * the wire but made the cursor take ~480 s to revisit a session —
 * slower than xnet's per-destination ageing window, so routes flapped.
 * rc3 fixed CREQ forwarding but the cursor still starved the stream.
 *
 * The error common to all three was one global emission policy for two
 * peer families with very different ingestion rates. Captures show xnet
 * does not sweep a table at all: it emits compact records as a near-1:1
 * mapping of its own table mutations, and its rate to a PC/Flexnet peer
 * settles around 1 record / 50 s. rc4 replicates that — emission is
 * driven by change events, each peer has its own token bucket sized to
 * its family, and the small stable set of direct neighbours gets a
 * timer-driven refresh so it cannot age out between changes.
 */

/* Our own base callsign, without SSID. Returns the SSID separately.
 * ConvFromAX25 writes more than 10 chars, so buf must be >= 20 —
 * a FLEXNET_MAX_CALLSIGN-sized buffer here was a real overflow.
 */
static void flex_own_base_call(char * buf, int buflen, int * ssid_out)
{
    char raw[20] = {0};
    buf[0] = '\0';
    if (buflen < 20) return;
    ConvFromAX25((unsigned char *)MYCALL, (unsigned char *)raw);
    int slen = (int)strlen(raw);
    while (slen > 0 && raw[slen - 1] == ' ') raw[--slen] = '\0';
    char * dash = strchr(raw, '-');
    if (dash)
    {
        if (ssid_out) *ssid_out = atoi(dash + 1);
        *dash = '\0';
    }
    else if (ssid_out) *ssid_out = 0;
    strncpy(buf, raw, (size_t)buflen - 1);
    buf[buflen - 1] = '\0';
}

/* The SSID range our own record carries: FLEXNETSSIDRANGE widened to
 * include the node's SSID, else the node's SSID alone. */
static void flex_own_ssid_range(int my_ssid, int * lo, int * hi)
{
    *lo = my_ssid;
    *hi = my_ssid;
    if (g_flexnet_ssid_lo >= 0)
    {
        *lo = g_flexnet_ssid_lo;
        *hi = g_flexnet_ssid_hi;
        if (my_ssid < *lo) *lo = my_ssid;
        if (my_ssid > *hi) *hi = my_ssid;
    }
}

/* TRUE when a destination is covered by our own record, so a transit
 * record for it must not be sent. The base call alone is not enough:
 * other nodes share it with distinct SSIDs (IW2OHX-4, -14 next to
 * IW2OHX-12), and matching on the base silenced every one of them — a
 * neighbour whose only link is us became unreachable for the mesh. */
static BOOL flex_record_is_ours(const char * dest_call, int ssid_lo,
                                int ssid_hi, const char * own,
                                int own_lo, int own_hi)
{
    if (!dest_call || !own || !own[0]) return FALSE;
    if (strncmp(dest_call, own, FLEXNET_MAX_CALLSIGN) != 0) return FALSE;
    return ssid_lo <= own_hi && own_lo <= ssid_hi;
}

/* Peer callsign for a session, trimmed. buf must be >= 20 (see above). */
static void flex_sess_peer_call(const struct FLEXNET_SESSION * sess,
                                char * buf, int buflen)
{
    buf[0] = '\0';
    if (!sess || !sess->LINK || buflen < 20) return;
    ConvFromAX25((unsigned char *)sess->LINK->LINKCALL,
                 (unsigned char *)buf);
    int slen = (int)strlen(buf);
    while (slen > 0 && buf[slen - 1] == ' ') buf[--slen] = '\0';
}

/* PC/Flexnet or (X)Net-like?
 *
 * RFC §5.4 keys this off the AXIP MAP `B` flag (PCF = F without B).
 * We use the peer's own keepalive shape instead: PC/Flexnet emits a
 * 201-byte KA terminated with CR, (X)Net a 241-byte KA ending in a
 * space (2026-05-25 IR2UFV↔IW2OHX-12 capture). That is protocol
 * evidence rather than a local config convention — a MAP line edited
 * to add `B` to a PCF peer would silently mis-size its bucket — and it
 * is already what the KA cadence and the old per-emit cap key off.
 * Cost: the family is unknown until the first peer KA arrives, so we
 * answer PCF while unknown, which is the slower and safer bucket.
 * v2.10.1: a slow poller (WAMPES) sends PC/Flexnet's keepalive bytes but
 * is not PC/Flexnet, and gets none of its special treatment.
 */
static BOOL flex_peer_is_pcf(const struct FLEXNET_SESSION * sess)
{
    if (!sess) return TRUE;
    return (sess->peer_ka_term != ' ') && !sess->peer_polls_slow;
}

/* Name of the peer's family as `FL` shows it. */
static const char * flex_peer_family(const struct FLEXNET_SESSION * sess)
{
    if (sess && sess->peer_polls_slow) return "wampes";
    return flex_peer_is_pcf(sess) ? "PCF" : "xnet";
}

/* Cheapest RTT we could advertise to `peer_idx` for one destination,
 * over every OTHER session that has learned it. Split-horizon is
 * structural here: session peer_idx is never considered as a source, so
 * no caller can forget it.
 *
 * Returns FLEXNET_RTT_INFINITY with *src_idx_out = -1 when no session
 * offers a finite path — that is the poison-reverse value, and the
 * caller decides whether this peer has ever been told about the route.
 */
static int flex_expected_rtt(int peer_idx, const char * dest_call,
                             int ssid_lo, int ssid_hi, int * src_idx_out,
                             BOOL * src_is_direct_out, int * src_penalty_out)
{
    int  best        = FLEXNET_RTT_INFINITY;
    int  best_src    = -1;
    BOOL best_direct = FALSE;
    int  best_pen    = 0;

    /* v2.6 — never offer a neighbour a route to itself. Split horizon
       only excludes routes learned FROM it; one learned about it through
       a third neighbour got through, and with FLEXNETCROSSPORT it did
       on the first live test: IR2UFV offered IW2OHX-13 its own call,
       learned from IW2OHX-14 on the other port, and -13 installed it at
       cost 2005. (X)Net never does this — its table sent to IR2UFV
       carries no IR2UFV record (2026-10-08). */
    if (peer_idx >= 0 &&
        flex_dest_is_session_peer(peer_idx, dest_call, ssid_lo, ssid_hi))
    {
        if (src_idx_out)       *src_idx_out       = -1;
        if (src_is_direct_out) *src_is_direct_out = FALSE;
        if (src_penalty_out)   *src_penalty_out   = 0;
        return FLEXNET_RTT_INFINITY;
    }

    for (int si = 0; si < g_flex_max_sessions; si++)
    {
        if (si == peer_idx) continue;                    /* split-horizon */
        if (!FlexNetSessions[si].active) continue;
        /* v2.5 — a neighbour on another port is not a source unless
           cross-port routing is on: without it L2 forwarding digipeats
           out of the port a frame arrived on, so a route offered across
           ports could not be carried. */
        if (!flex_crossport_active() &&
            peer_idx >= 0 && peer_idx < g_flex_max_sessions &&
            FlexNetSessions[si].port != FlexNetSessions[peer_idx].port)
            continue;

        struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[si];
        for (int ri = 0; ri < st->count; ri++)
        {
            struct FLEXNET_LEARNED_ROUTE * lr = &st->routes[ri];
            if (lr->ssid_lo != ssid_lo || lr->ssid_hi != ssid_hi) continue;
            if (strncmp(lr->dest_call, dest_call, FLEXNET_MAX_CALLSIGN) != 0)
                continue;
            /* learned[] is keyed by (call, ssid_lo, ssid_hi), so this
               session has nothing further to offer for this key. */
            if (lr->rtt_at_neighbour <= 0) break;   /* §15 Q5 RTT=0 skip */
            if (lr->rtt_at_neighbour >= FLEXNET_RTT_INFINITY) break;

            /* v2.4 — the source link's options decide whether this
               session may offer the route at all. Removing the source
               here, rather than vetoing the result later, is what lets
               a destination that is ALSO reachable over an unrestricted
               link still be advertised at that link's cost. */
            int opts = flex_sess_link_opts(si);
            BOOL is_nbr = lr->is_direct_neighbour ||
                flex_dest_is_session_peer(si, dest_call, ssid_lo, ssid_hi);
            if (!flex_link_opts_source_allows(opts, is_nbr)) break;

            /* v2.15 — the offer as this node values it (flex_offer_cost:
               as received, a neighbour's own row at the link's Q/T); our
               link time to the RECEIVING neighbour is added below. */
            int raw = lr->rtt_at_neighbour;
            if (is_nbr)
            {
                int qt = flex_sess_link_qt(si);
                if (qt > 0) raw = qt;
            }
            int cand = flex_link_opts_cost(opts, raw);
            if (cand < best)
            {
                best        = cand;
                best_src    = si;
                best_direct = lr->is_direct_neighbour;
                best_pen    = cand - raw;
            }
            break;
        }
    }

    /* v2.15 — plus our own rtt on the link to the neighbour we tell, as
       (X)Net does (captured 2026-12-31: T+0 where its own rtt is 0, T+2
       where it is 2). Until that link is measured nothing is added. */
    if (best_src >= 0 && peer_idx >= 0 && peer_idx < g_flex_max_sessions &&
        FlexNetSessions[peer_idx].active &&
        FlexNetSessions[peer_idx].lt_sample_count > 0)
    {
        best += FlexNetSessions[peer_idx].our_link_time;
        if (best >= FLEXNET_RTT_INFINITY) best = FLEXNET_RTT_INFINITY - 1;
    }

    if (src_idx_out)        *src_idx_out        = best_src;
    if (src_is_direct_out)  *src_is_direct_out  = best_direct;
    if (src_penalty_out)    *src_penalty_out    = best_pen;
    return (best_src < 0) ? FLEXNET_RTT_INFINITY : best;
}

/* Count-to-infinity detector for one (peer, destination) pair.
 *
 * Distance-vector loops raise a cost by a roughly constant factor each
 * lap, so every rung clears the decision rule's 10 % floor and buys a
 * frame. This watches the shape instead of the step.
 *
 * A destination whose cost has risen FLEXNET_CLIMB_MIN_STEPS times
 * consecutively AND reached FLEXNET_CLIMB_RATIO x the cheapest cost we
 * have ever seen for it is a lap counter rather than a path. We
 * withdraw it once, then say NOTHING until its cost is credible again —
 * that is, back under RATIO x the floor.
 *
 * The floor deliberately PERSISTS across a trip. v2.2.1-rc1 reset it,
 * which let the destination re-floor at its inflated cost and the
 * ladder resume: measured over 63 min on IR2UFV -> IW2OHX-12 the
 * climbers were still 28.0 % of our records, against 27.8 % before the
 * guard existed. Punctuating a ladder with a withdrawal is not the
 * same as refusing to climb it.
 *
 * @param rtt_floor   in/out, cheapest cost ever seen; -1 = none yet
 * @param climb_steps in/out, consecutive rises away from the floor
 * @param looping     in/out, latched once declared a loop
 * @param last        last cost advertised, or -1 if never
 * @param expected    cost we are about to advertise
 * @return FLEX_CLIMB_OK to advertise, FLEX_CLIMB_WITHDRAW to poison it
 *         once, FLEX_CLIMB_SUPPRESS to stay silent
 * @note  Infinity is an outcome of this test, never an input.
 */
static int flex_climb_is_loop(int * rtt_floor, int * climb_steps,
                              BOOL * looping, int last, int expected)
{
    if (expected >= FLEXNET_RTT_INFINITY) return FLEX_CLIMB_OK;

    /* Already known to be looping: the only way out is a cost that is
       credible against the floor we still remember. */
    if (*looping)
    {
        if (*rtt_floor > 0 && expected / *rtt_floor >= FLEXNET_CLIMB_RATIO)
            return FLEX_CLIMB_SUPPRESS;
        *looping     = FALSE;
        *climb_steps = 0;
    }

    if (last >= 0 && expected > last)
    {
        (*climb_steps)++;
    }
    else
    {
        /* A fall, or a first sighting, is the route settling. */
        *climb_steps = 0;
        if (*rtt_floor < 0 || expected < *rtt_floor)
            *rtt_floor = expected;
    }

    if (*rtt_floor > 0 &&
        *climb_steps >= FLEXNET_CLIMB_MIN_STEPS &&
        expected / *rtt_floor >= FLEXNET_CLIMB_RATIO)
    {
        *looping     = TRUE;
        *climb_steps = 0;
        return FLEX_CLIMB_WITHDRAW;
    }
    return FLEX_CLIMB_OK;
}

static struct FLEXNET_ADVERTISED_ROUTE *
flex_adv_find(int peer_idx, const char * dest_call,
              int ssid_lo, int ssid_hi, BOOL create)
{
    struct FLEXNET_ADVERTISED_STATE * st = &FlexNetAdvertised[peer_idx];

    for (int i = 0; i < st->count; i++)
    {
        struct FLEXNET_ADVERTISED_ROUTE * a = &st->advs[i];
        if (a->ssid_lo == ssid_lo && a->ssid_hi == ssid_hi &&
            strncmp(a->dest_call, dest_call, FLEXNET_MAX_CALLSIGN) == 0)
            return a;
    }
    if (!create) return NULL;

    /* §15 Q4 — reject on overflow and warn; never silently overwrite,
       which was rc1's failure mode. The operator raises
       FLEXNETMAXROUTES (v2.13) if a real network ever gets here. */
    if (st->count >= g_flex_max_routes)
    {
        if (!st->warned_full)
        {
            st->warned_full = TRUE;
            Consoleprintf("FlexNet: advertised[] full for session %d "
                          "(%d entries) — dropping %s (%d-%d). Raise "
                          "FLEXNETMAXROUTES.",
                          peer_idx, st->count, dest_call, ssid_lo, ssid_hi);
        }
        return NULL;
    }

    struct FLEXNET_ADVERTISED_ROUTE * a = &st->advs[st->count++];
    memset(a, 0, sizeof(*a));
    strncpy(a->dest_call, dest_call, FLEXNET_MAX_CALLSIGN - 1);
    a->dest_call[FLEXNET_MAX_CALLSIGN - 1] = '\0';
    a->ssid_lo = ssid_lo;
    a->ssid_hi = ssid_hi;
    a->last_advertised_rtt = -1;          /* never advertised */
    a->rtt_floor           = -1;          /* no floor observed yet */
    a->looping             = FALSE;
    return a;
}

/* RFC §5.3 — the decision rule. Recompute what we'd tell `peer_idx`
 * about one destination; queue a record only if that has moved far
 * enough from what we last told it to be worth a frame.
 */
/* Is this destination KEY one of our own active peers?
 *
 * Destinations are keyed (base call, ssid_lo, ssid_hi) while a session
 * carries a full "CALL-n" callsign, so comparing the two as strings
 * never matches. Getting that wrong made the direct-neighbour exemption
 * in flex_advertise_check() dead on arrival: IW2OHX-12 is a peer of
 * ours, yet `dest=IW2OHX-12/12` was suppressed to the other two peers,
 * withholding real adjacency information that RFC §5.5 wants refreshed.
 */
static BOOL flex_dest_is_session_peer(int si, const char * dest_call,
                                      int ssid_lo, int ssid_hi)
{
    if (si < 0 || si >= g_flex_max_sessions) return FALSE;
    if (!dest_call || !dest_call[0]) return FALSE;
    if (!FlexNetSessions[si].active || !FlexNetSessions[si].LINK)
        return FALSE;

    char peer[20] = {0};
    flex_sess_peer_call(&FlexNetSessions[si], peer, sizeof(peer));
    if (!peer[0]) return FALSE;

    /* Split "CALL-n" into base and SSID; a bare "CALL" is SSID 0. */
    char base[20] = {0};
    int  ssid = 0;
    char * dash = strrchr(peer, '-');
    if (dash)
    {
        size_t blen = (size_t)(dash - peer);
        if (blen >= sizeof(base)) blen = sizeof(base) - 1;
        memcpy(base, peer, blen);
        base[blen] = '\0';
        ssid = atoi(dash + 1);
    }
    else
    {
        strncpy(base, peer, sizeof(base) - 1);
    }

    if (strcasecmp(base, dest_call) != 0) return FALSE;
    return (ssid >= ssid_lo && ssid <= ssid_hi) ? TRUE : FALSE;
}

static BOOL flex_dest_is_our_peer(const char * dest_call,
                                  int ssid_lo, int ssid_hi)
{
    for (int si = 0; si < g_flex_max_sessions; si++)
        if (flex_dest_is_session_peer(si, dest_call, ssid_lo, ssid_hi))
            return TRUE;
    return FALSE;
}

/* Did this peer itself tell us about this destination?
 *
 * Keyed exactly as learned[] is, on (call, ssid_lo, ssid_hi), so a
 * partial SSID-range overlap is intentionally not a match — those are
 * different routes to FlexNet. */
static BOOL flex_learned_has(int peer_idx, const char * dest_call,
                             int ssid_lo, int ssid_hi)
{
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return FALSE;
    if (!dest_call || !dest_call[0]) return FALSE;

    struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[peer_idx];
    for (int ri = 0; ri < st->count; ri++)
    {
        struct FLEXNET_LEARNED_ROUTE * lr = &st->routes[ri];
        if (lr->ssid_lo != ssid_lo || lr->ssid_hi != ssid_hi) continue;
        if (strncmp(lr->dest_call, dest_call, FLEXNET_MAX_CALLSIGN) == 0)
            return TRUE;
    }
    return FALSE;
}

/* The cost this peer itself reported for the destination (raw, as
 * learned[] keeps it), or -1 when it never reported one. Keyed exactly
 * as flex_learned_has(). */
static int flex_learned_rtt(int peer_idx, const char * dest_call,
                            int ssid_lo, int ssid_hi)
{
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return -1;
    if (!dest_call || !dest_call[0]) return -1;

    const struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[peer_idx];
    for (int ri = 0; ri < st->count; ri++)
    {
        const struct FLEXNET_LEARNED_ROUTE * lr = &st->routes[ri];
        if (lr->ssid_lo != ssid_lo || lr->ssid_hi != ssid_hi) continue;
        if (strncmp(lr->dest_call, dest_call, FLEXNET_MAX_CALLSIGN) == 0)
            return lr->rtt_at_neighbour;
    }
    return -1;
}

/* v2.12.1 — may a destination go back to the peer that taught it?
 *
 * The destination-level split horizon blocks it whenever the peer ever
 * reported the destination, because a third peer echoing the peer's own
 * route is otherwise offered straight back. An echo of the peer's route
 * cannot cost less than the peer's own report, so a route of ours that
 * costs under half of it is a different path, and withholding it strands
 * the peer on its worse one. Observed 2026-12-21: a peer reached a
 * destination only over a penalised backup link (reported 2589) while
 * our route cost 19, and the old rule never let the 19 out.
 *
 * Once we have offered such a route, a withdrawal from the peer keeps it
 * flowing: a distance-vector neighbour that moves its next hop to us
 * stops offering the destination to us, and retracting at that point
 * would send it back to the bad path and start a flap.
 *
 * @param expected     the cost we would offer the peer
 * @param peer_rtt     what the peer reported (flex_learned_rtt), -1 = none
 * @param told_before  we already hold a finite offer to this peer
 * @return TRUE to offer despite split horizon, FALSE to apply it.
 */
static BOOL flex_split_horizon_lets_through(int expected, int peer_rtt,
                                            BOOL told_before)
{
    if (peer_rtt < 0) return FALSE;
    if (expected <= 0 || expected >= FLEXNET_RTT_INFINITY) return FALSE;
    if (peer_rtt >= FLEXNET_RTT_INFINITY) return told_before;
    return 2 * expected < peer_rtt;
}

/* v2.2.2 — may a compact record go to this peer right now?
 *
 * 0 once the peer has closed its '3+' exchange: PC/Flexnet accepts at
 * most two further record frames and then DISCs (30/30 transactions,
 * 2026-09-21 capture). See FLEXNETPCFQUIESCE for the evidence.
 *
 * One predicate for all three emission paths — the queueing check, the
 * bucket drain and the 120 s tick. They were three copies of the same
 * condition, which is how the tick came to be forgotten in the first
 * draft of this fix.
 *
 * @param peer_idx  index into FlexNetSessions[]
 * @return 1 when records may be emitted, 0 while quiesced.
 * @note An out-of-range index returns 0: no session, nothing to send to.
 */
static int flex_records_allowed(int peer_idx)
{
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return 0;
    if (!g_flexnet_pcf_quiesce) return 1;
    return FlexNetSessions[peer_idx].pcf_quiesced ? 0 : 1;
}

static void flex_advertise_check(int peer_idx, const char * dest_call,
                                 int ssid_lo, int ssid_hi, BOOL force)
{
    /* v2.2.2 — this peer has closed its '3+' exchange and will DISC on
       the next unsolicited record. Do not queue one. The value is not
       lost: the walk answering its next '3+' runs with force=TRUE and
       re-sends the whole table from the live learned[] state. */
    if (!flex_records_allowed(peer_idx)) return;

    if (!g_flexnet_transit_enabled) return;
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return;
    if (!FlexNetSessions[peer_idx].active || !FlexNetSessions[peer_idx].LINK)
        return;
    if (!dest_call || !dest_call[0]) return;

    /* Our own record is flex_send_own_routes' job — it carries the
       configured SSID range, which a transit record would flatten. */
    {
        char own[20] = {0};
        int  my_ssid = 0, own_lo = 0, own_hi = 0;
        flex_own_base_call(own, sizeof(own), &my_ssid);
        flex_own_ssid_range(my_ssid, &own_lo, &own_hi);
        if (flex_record_is_ours(dest_call, ssid_lo, ssid_hi,
                                own, own_lo, own_hi))
            return;
    }

    int  src_idx   = -1;
    BOOL src_direct = FALSE;
    int  src_pen   = 0;
    int  expected  = flex_expected_rtt(peer_idx, dest_call, ssid_lo, ssid_hi,
                                       &src_idx, &src_direct, &src_pen);

    struct FLEXNET_ADVERTISED_ROUTE * adv =
        flex_adv_find(peer_idx, dest_call, ssid_lo, ssid_hi, FALSE);

    /* v2.4 '=' — this peer gets our own records and nothing else.
       Same shape as the GA scope gate below: what it was already told
       is withdrawn once, and after that nothing is queued for it. */
    if (flex_sess_link_opts(peer_idx) & FLEX_LOPT_OWN_ONLY)
    {
        BOOL told_before = (adv && adv->last_advertised_rtt >= 0 &&
                            adv->last_advertised_rtt < FLEXNET_RTT_INFINITY);
        if (!told_before)
        {
            if (adv) adv->pending = FALSE;
            return;
        }
        expected = FLEXNET_RTT_INFINITY;
        src_pen  = 0;
    }

    /* Split horizon at DESTINATION level.
     *
     * flex_expected_rtt() already refuses peer_idx as a SOURCE, and
     * that is not enough. When a third peer echoes this peer's own
     * routes back to us, the destination IS reachable "via someone
     * else", so we advertised it straight back to the peer that taught
     * it to us. Measured 2026-09-18: 184 records pushed at IW2OHX-14,
     * every one a route -14 had taught us, of which -14 installed 2.
     * quad-watch flagged it 88 times as A3.
     *
     * It is also how count-to-infinity closes here: while -14's session
     * is down, -4's echo of -14's routes becomes our only source, we
     * advertise them back to -14, and -14 has a route to its own
     * destinations via us.
     *
     * Exception: a destination that is one of OUR OWN direct peers.
     * That is our adjacency, not a relayed route, and RFC §5.5 wants
     * neighbours refreshed on a timer — suppressing those would stop us
     * telling -14 that we can reach -12, which is real information.
     *
     * Retract once if we already advertised it, then stop for good;
     * leaving a stale finite route behind would be the loop we are
     * closing. Same shape as the GA scope gate below.
     *
     * Exception (v2.12.1): a route of ours far cheaper than the peer's
     * own report is not an echo — flex_split_horizon_lets_through().
     */
    if (flex_learned_has(peer_idx, dest_call, ssid_lo, ssid_hi) &&
        !flex_dest_is_our_peer(dest_call, ssid_lo, ssid_hi) &&
        !flex_split_horizon_lets_through(
            expected,
            flex_learned_rtt(peer_idx, dest_call, ssid_lo, ssid_hi),
            adv && adv->last_advertised_rtt >= 0 &&
            adv->last_advertised_rtt < FLEXNET_RTT_INFINITY))
    {
        BOOL told_before = (adv && adv->last_advertised_rtt >= 0 &&
                            adv->last_advertised_rtt < FLEXNET_RTT_INFINITY);
        if (!told_before)
        {
            if (FLEXNET_DEBUG)
            {
                char speer[20] = {0};
                flex_sess_peer_call(&FlexNetSessions[peer_idx],
                                    speer, sizeof(speer));
                FlexNet_Trace("FlexNet: SPLIT-HORIZON peer=%s dest=%s-%d/%d "
                              "— it taught us this route, not advertising "
                              "it back", speer, dest_call, ssid_lo, ssid_hi);
            }
            return;
        }
        {
            char speer[20] = {0};
            flex_sess_peer_call(&FlexNetSessions[peer_idx],
                                speer, sizeof(speer));
            /* Operator-visible: this corrects something we should never
               have advertised. */
            FlexNet_Info("FlexNet: SPLIT-RETRACT peer=%s dest=%s-%d/%d "
                         "last=%d — withdrawing, it is that peer's own "
                         "route", speer, dest_call, ssid_lo, ssid_hi,
                         adv->last_advertised_rtt);
        }
        expected = FLEXNET_RTT_INFINITY;
    }

    /* GA scope gate — see FLEXNET_ADVERTISE_DIRECT_ONLY. Placed here,
       in the one decision point, so every trigger site inherits it and
       none can forget: the walkers may still sweep the whole learned
       table and this is what makes that safe.
       A destination we have ALREADY told this peer about is deliberately
       let through with expected forced to infinity, so enabling this
       retracts whatever a previous build advertised instead of stranding
       it. After that single withdrawal last_advertised_rtt is infinity
       and the entry stops here for good. */
    if (flex_advertise_direct_only() && !src_direct)
    {
        BOOL told_before = (adv && adv->last_advertised_rtt >= 0 &&
                            adv->last_advertised_rtt < FLEXNET_RTT_INFINITY);
        if (!told_before)
        {
            if (FLEXNET_DEBUG)
            {
                char gpeer[20] = {0};
                flex_sess_peer_call(&FlexNetSessions[peer_idx],
                                    gpeer, sizeof(gpeer));
                FlexNet_Trace("FlexNet: NOT-DIRECT peer=%s dest=%s-%d/%d "
                              "exp=%d — not advertised (GA scope: we "
                              "cannot carry multi-hop)",
                              gpeer, dest_call, ssid_lo, ssid_hi, expected);
            }
            return;
        }
        {
            char rpeer[20] = {0};
            flex_sess_peer_call(&FlexNetSessions[peer_idx],
                                rpeer, sizeof(rpeer));
            /* Not FLEXNET_DEBUG-gated: a retraction is an operator-
               visible correction of something we should not have
               advertised. */
            FlexNet_Info("FlexNet: RETRACT peer=%s dest=%s-%d/%d last=%d "
                         "— withdrawing, not a direct neighbour",
                         rpeer, dest_call, ssid_lo, ssid_hi,
                         adv->last_advertised_rtt);
        }
        expected = FLEXNET_RTT_INFINITY;
    }

    /* Poison hold-down. We told this peer the destination was gone;
       do not contradict that on the strength of a finite path that
       reappeared within seconds — through the mesh, that is our own
       withdrawal coming back to us. `force` does not bypass this: the
       120 s neighbour refresh must not resurrect a poisoned route
       either. A direct neighbour IS exempt, because its return is
       proven by our own session re-establishing rather than by
       hearsay, and delaying a real neighbour's recovery by up to
       FLEXNET_POISON_HOLDDOWN would be a worse trade. */
    if (adv && !src_direct &&
        adv->last_advertised_rtt >= FLEXNET_RTT_INFINITY &&
        expected < FLEXNET_RTT_INFINITY)
    {
        time_t held = time(NULL) - adv->last_advertised_at;
        if (held < FLEXNET_POISON_HOLDDOWN)
        {
            if (FLEXNET_DEBUG)
            {
                char hpeer[20] = {0};
                flex_sess_peer_call(&FlexNetSessions[peer_idx],
                                    hpeer, sizeof(hpeer));
                FlexNet_Trace("FlexNet: HOLDDOWN peer=%s dest=%s-%d/%d "
                              "exp=%d held=%lds of %ds — suppressed",
                              hpeer, dest_call, ssid_lo, ssid_hi, expected,
                              (long)held, FLEXNET_POISON_HOLDDOWN);
            }
            /* Drop any queued finite value for the same reason. */
            adv->pending = FALSE;
            return;
        }
    }

    /* Poison only what this peer was actually told about. Otherwise a
       session-down walk announces RTT=60000 for destinations the peer
       never heard from us, which is noise it has to age out. */
    if (src_idx < 0)
    {
        if (!adv || adv->last_advertised_rtt < 0 ||
            adv->last_advertised_rtt >= FLEXNET_RTT_INFINITY)
            return;
    }

    if (!adv)
    {
        adv = flex_adv_find(peer_idx, dest_call, ssid_lo, ssid_hi, TRUE);
        if (!adv) return;                          /* advs[] full — warned */
    }

    int  last  = adv->last_advertised_rtt;

    /* Count-to-infinity containment — see flex_climb_is_loop().
       A DIRECT neighbour is exempt, on the same reasoning the poison
       hold-down below uses: our adjacency to it is proven by our own
       session being up, not by hearsay, so a rising cost there is a
       degrading link and not a lap counter. Without this a neighbour
       whose RTT walked 1-2-4-8 would be withdrawn from every other
       peer while we were still talking to it. */
    if (!src_direct)
    {
        /* v2.4 — judged on costs WITHOUT the '+' penalty. A failover
           onto a penalised link is one honest re-route that multiplies
           the cost by hundreds; against a floor taken on the
           unpenalised path it would read as a lap counter after the
           next two IIR wiggles and stay withdrawn for good. */
        int last_c = (last < 0 || last >= FLEXNET_RTT_INFINITY)
                         ? last : last - adv->last_pen;
        int exp_c  = (expected >= FLEXNET_RTT_INFINITY)
                         ? expected : expected - src_pen;
        int verdict = flex_climb_is_loop(&adv->rtt_floor,
                                         &adv->climb_steps,
                                         &adv->looping, last_c, exp_c);
        if (verdict == FLEX_CLIMB_SUPPRESS && force)
        {
            /* A '3+' walk must answer for EVERY destination or the
               table the peer gets back is incomplete — which is the
               very fault force=TRUE is here to fix. Say "withdrawn"
               explicitly rather than silently omitting it. */
            verdict  = FLEX_CLIMB_WITHDRAW;
            expected = FLEXNET_RTT_INFINITY;
        }
        if (verdict == FLEX_CLIMB_SUPPRESS)
        {
            /* Already withdrawn and still inflated. Drop any queued
               finite value for the same reason the hold-down does. */
            if (FLEXNET_DEBUG)
            {
                char spr[20] = {0};
                flex_sess_peer_call(&FlexNetSessions[peer_idx],
                                    spr, sizeof(spr));
                FlexNet_Trace("FlexNet: CLIMB-SUPPRESS peer=%s "
                              "dest=%s-%d/%d exp=%d floor=%d — still "
                              "looping, staying silent",
                              spr, dest_call, ssid_lo, ssid_hi,
                              expected, adv->rtt_floor);
            }
            adv->pending = FALSE;
            return;
        }
        if (verdict == FLEX_CLIMB_WITHDRAW && expected < FLEXNET_RTT_INFINITY)
        {
            char cpeer[20] = {0};
            flex_sess_peer_call(&FlexNetSessions[peer_idx],
                                cpeer, sizeof(cpeer));
            /* Operator-visible: this is us declining to feed a loop,
               not an ordinary suppression. */
            FlexNet_Info("FlexNet: CLIMB-WITHDRAW peer=%s dest=%s-%d/%d "
                         "exp=%d floor=%d — cost climbing, withdrawing "
                         "and going quiet",
                         cpeer, dest_call, ssid_lo, ssid_hi,
                         expected, adv->rtt_floor);
            expected = FLEXNET_RTT_INFINITY;
        }
    }

    int  delta = (last < 0) ? expected
                            : (expected > last ? expected - last
                                               : last - expected);
    BOOL fired = TRUE;

    if (last >= 0 && !force)
    {
        /* 10 % relative with a 1-tick absolute floor. RTTs live in
           100 ms wire units and are typically single-digit, so the
           floor is what actually gates most of the traffic: it drops
           the sub-tick IIR wiggle that would otherwise put a frame on
           the wire for no routing change. */
        int thresh = (last * FLEXNET_REFRESH_THRESHOLD_PCT) / 100;
        if (thresh < FLEXNET_REFRESH_THRESHOLD_ABS)
            thresh = FLEXNET_REFRESH_THRESHOLD_ABS;
        if (delta < thresh) fired = FALSE;
    }

    if (FLEXNET_DEBUG)
    {
        char peer[20] = {0};
        flex_sess_peer_call(&FlexNetSessions[peer_idx], peer, sizeof(peer));
        FlexNet_Trace("FlexNet: ADVERT-CHECK peer=%s dest=%s-%d/%d exp=%d "
                     "last=%d delta=%d %s%s",
                     peer, dest_call, ssid_lo, ssid_hi, expected, last, delta,
                     fired ? "FIRED" : "SUPPRESSED",
                     force ? " (force)" : "");
    }

    if (expected >= FLEXNET_RTT_INFINITY) src_pen = 0;

    if (!fired)
    {
        /* Already queued behind a dry bucket: keep the slot but carry
           the freshest value, so what finally goes out is current. */
        if (adv->pending)
        {
            adv->pending_rtt = expected;
            adv->pending_pen = src_pen;
        }
        return;
    }

    adv->pending     = TRUE;
    adv->pending_rtt = expected;
    adv->pending_pen = src_pen;
}

/* RFC §5.4 — drain one peer's queue through its token bucket. Called
 * every timer tick and again right after a check queues, so a change
 * arriving on a quiet link goes out immediately on accumulated credit.
 */
static void flex_advertise_drain(int peer_idx)
{
    if (!g_flexnet_transit_enabled) return;
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return;

    struct FLEXNET_SESSION * sess = &FlexNetSessions[peer_idx];
    if (!sess->active || !sess->LINK) return;

    struct FLEXNET_ADVERTISED_STATE * st = &FlexNetAdvertised[peer_idx];

    int queued = 0;
    for (int i = 0; i < st->count; i++)
        if (st->advs[i].pending) queued++;
    if (queued == 0 && !st->eob_pending) return;

    BOOL   is_pcf     = flex_peer_is_pcf(sess);
    int    refill_s   = is_pcf ? FLEXNET_BUCKET_REFILL_PCF_S
                               : FLEXNET_BUCKET_REFILL_XNET_S;
    double bucket_max = is_pcf ? (double)FLEXNET_BUCKET_SIZE_PCF
                               : (double)FLEXNET_BUCKET_SIZE_XNET;

    time_t now = time(NULL);
    if (st->last_tokens_refill == 0)
    {
        /* First use: start full, so the init burst isn't held back. */
        st->tokens             = bucket_max;
        st->last_tokens_refill = now;
    }
    else if (now > st->last_tokens_refill)
    {
        st->tokens += (double)(now - st->last_tokens_refill)
                      / (double)refill_s;
        if (st->tokens > bucket_max) st->tokens = bucket_max;
        st->last_tokens_refill = now;
    }

    /* One token buys one FRAME, packed with as many queued records as
       the byte budget allows. See FLEXNET_ADVERT_FRAME_BYTES: this
       leaves the I-frame rate to the peer exactly where the bucket put
       it, and only stops wasting 94 % of every frame. */
    int max_recs = is_pcf ? FLEXNET_ADVERT_RECS_PCF
                          : FLEXNET_ADVERT_RECS_XNET;
    int emitted = 0;                     /* records on the wire */
    int frames  = 0;                     /* I-frames used for them */

    /* v2.2.2 — records queued before the quiesce armed must not drain
       onto the wire either; the '3-' block below still runs, so an EOB
       already owed is still delivered. */
    BOOL quiesced = !flex_records_allowed(peer_idx);

    while (!quiesced && st->tokens >= 1.0)
    {
        unsigned char frame[FLEXNET_ADVERT_FRAME_BYTES];
        int flen     = 0;
        int in_frame = 0;

        frame[flen++] = '3';

        while (in_frame < max_recs)
        {
            struct FLEXNET_ADVERTISED_ROUTE * pick = NULL;
            for (int i = 0; i < st->count; i++)
                if (st->advs[i].pending) { pick = &st->advs[i]; break; }
            if (!pick) break;

            /* -1 reserves the terminating '\r'. */
            int rl = flex_build_route_rec(frame + flen,
                                          (int)sizeof(frame) - flen - 1,
                                          pick->dest_call, pick->ssid_lo,
                                          pick->ssid_hi, pick->pending_rtt);
            if (rl < 0)
            {
                /* Out of room. Send what we have and let the next token
                   carry this one; do NOT clear pending, or the record is
                   silently lost. */
                if (in_frame == 0) pick->pending = FALSE;  /* unencodable */
                break;
            }

            flen += rl;
            /* §5.3 step 4 — commit on emission, not on queueing, so
               repeated changes while the bucket is dry collapse into
               one record carrying the final value. */
            pick->last_advertised_rtt = pick->pending_rtt;
            pick->last_pen            = pick->pending_pen;
            pick->last_advertised_at  = now;
            pick->pending             = FALSE;
            in_frame++;
            emitted++;
        }

        if (in_frame == 0) break;        /* nothing left to send */

        frame[flen++] = '\r';
        flex_send_frame(sess->LINK, FLEXNET_PID_CE, frame, flen);
        frames++;
        st->tokens -= 1.0;
    }

    /* The '3-' owed after a `3+` walk goes out once the records it
       queued have all drained — end-of-batch has to mean it, and an
       empty queue on its own does not. The queue is shared with
       ordinary change-driven advertisements and drains in bucket-sized
       bites, so it reads empty between refills while the response is
       still in flight. Require it to STAY empty; any record queued in
       the meantime restarts the clock. */
    if (st->eob_pending)
    {
        BOOL still_queued = FALSE;
        for (int i = 0; i < st->count; i++)
            if (st->advs[i].pending) { still_queued = TRUE; break; }

        if (still_queued || frames > 0)
        {
            /* Not quiet — either something is waiting, or we just put
               records on the wire in this very pass. */
            st->eob_empty_since = 0;
        }
        else if (st->eob_empty_since == 0)
        {
            st->eob_empty_since = now;
        }
        else if (now - st->eob_empty_since >=
                 (time_t)(refill_s * FLEXNET_EOB_QUIET_REFILLS))
        {
            unsigned char rel[3] = { '3', '-', '\r' };
            flex_send_frame(sess->LINK, FLEXNET_PID_CE, rel, 3);
            st->eob_pending     = FALSE;
            st->eob_empty_since = 0;

            /* v2.2.2 — the answer is complete and closed. PC/Flexnet
               accepts at most two more record frames before it DISCs
               (30/30 transactions, 2026-09-21 capture), so stop until
               it asks again. See FLEXNETPCFQUIESCE. */
            if (g_flexnet_pcf_quiesce && is_pcf && !sess->pcf_quiesced)
            {
                char qpeer[20] = {0};
                sess->pcf_quiesced   = TRUE;
                sess->quiesced_since = now;
                flex_sess_peer_call(sess, qpeer, sizeof(qpeer));
                FlexNet_Log("PCF-QUIESCE: armed for %s after 3+ answer", qpeer);
            }
        }
    }

    /* Log only when a record actually went out. FlexNet_Timer ticks
       several times a second, so logging a non-empty queue would emit
       three lines a second per peer for the whole of a cold-start
       drain — which on a ~190-destination table is ~16 minutes to a
       PCF peer. The queue depth is still in the line, and `FL` shows
       it live. */
    if (FLEXNET_DEBUG && emitted > 0)
    {
        char peer[20] = {0};
        flex_sess_peer_call(sess, peer, sizeof(peer));
        FlexNet_Trace("FlexNet: BUCKET peer=%s tokens=%.2f queue=%d "
                     "emit=%d frames=%d family=%s",
                     peer, st->tokens, queued, emitted, frames,
                     is_pcf ? "PCF" : "xnet");
    }
}

/* Walk every route learned from OTHER sessions through the decision
 * rule for `peer_idx`. `direct_only` restricts the walk to direct
 * neighbours (the §5.5 keepalive); otherwise it is the full view (the
 * §5.6 `3+` response).
 */
static void flex_advertise_walk_for_peer(int peer_idx, BOOL direct_only,
                                         BOOL force, int * walked,
                                         int * queued)
{
    int n_walked = 0, n_queued = 0;

    for (int si = 0; si < g_flex_max_sessions; si++)
    {
        if (si == peer_idx) continue;                    /* split-horizon */
        if (!FlexNetSessions[si].active) continue;

        struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[si];
        for (int ri = 0; ri < st->count; ri++)
        {
            struct FLEXNET_LEARNED_ROUTE * lr = &st->routes[ri];
            if (!lr->dest_call[0]) continue;
            if (direct_only && !lr->is_direct_neighbour) continue;

            struct FLEXNET_ADVERTISED_ROUTE * before =
                flex_adv_find(peer_idx, lr->dest_call,
                              lr->ssid_lo, lr->ssid_hi, FALSE);
            BOOL was_pending = (before && before->pending);

            n_walked++;
            flex_advertise_check(peer_idx, lr->dest_call,
                                 lr->ssid_lo, lr->ssid_hi, force);

            struct FLEXNET_ADVERTISED_ROUTE * after =
                flex_adv_find(peer_idx, lr->dest_call,
                              lr->ssid_lo, lr->ssid_hi, FALSE);
            if (after && after->pending && !was_pending) n_queued++;
        }
    }

    if (walked) *walked = n_walked;
    if (queued) *queued = n_queued;
}

/* RFC §5.7 — poison-reverse for a session that has just gone away.
 *
 * For everything we learned from the dead peer, ask whether any
 * surviving session still offers it. If one does, stay quiet: that
 * session's next change event re-advertises the better path naturally.
 * If none does, flex_advertise_check now computes RTT=60000 and queues
 * the withdrawal to every other peer, which is what stops them
 * black-holing traffic through us.
 *
 * The dead peer's OWN entry is included, though §5.7 step 1 says to
 * skip direct neighbours: it is advertised to the others as
 * learned_rtt + link_rtt like any destination, so leaving it out would
 * leave them routing to a dead node through us.
 *
 * THE CALLER MUST HAVE CLEARED sess->active FIRST. flex_expected_rtt
 * only counts active sessions as sources, and that is exactly what
 * makes the alternate-path check below see the network as it is now
 * rather than as it was.
 *
 * Called from both paths a session can die on, which is not obvious
 * and is why this is a function: FlexNet_CloseSession (an explicit
 * DISC) and FlexNet_Timer's ghost reaper. On the live network the
 * reaper is the common one by a wide margin — a 25-minute IR2UFV
 * window on 2026-09-17 saw IW2OHX-4 cycle with no CloseSession call at
 * all, so hooking only CloseSession left G4 as dead code.
 */
static void flex_advertise_poison_session(int dead_idx, const char * dead_call)
{
    if (!g_flexnet_transit_enabled) return;
    if (dead_idx < 0 || dead_idx >= g_flex_max_sessions) return;

    struct FLEXNET_LEARNED_STATE * dst = &FlexNetLearned[dead_idx];
    int poisoned = 0, covered = 0;

    for (int ri = 0; ri < dst->count; ri++)
    {
        struct FLEXNET_LEARNED_ROUTE * lr = &dst->routes[ri];
        if (!lr->dest_call[0]) continue;

        int alt_idx = -1;
        (void)flex_expected_rtt(-1, lr->dest_call, lr->ssid_lo,
                                lr->ssid_hi, &alt_idx, NULL, NULL);
        if (alt_idx >= 0) covered++; else poisoned++;

        if (FLEXNET_DEBUG)
        {
            char alt_call[20] = {0};
            if (alt_idx >= 0)
                flex_sess_peer_call(&FlexNetSessions[alt_idx],
                                    alt_call, sizeof(alt_call));
            FlexNet_Trace("FlexNet: POISON peer-down=%s dest=%s-%d/%d alt=%s",
                          dead_call && dead_call[0] ? dead_call : "?",
                          lr->dest_call, lr->ssid_lo, lr->ssid_hi,
                          alt_idx >= 0 ? alt_call : "(none, poisoning)");
        }

        for (int pi = 0; pi < g_flex_max_sessions; pi++)
        {
            if (pi == dead_idx) continue;
            if (!FlexNetSessions[pi].active) continue;
            flex_advertise_check(pi, lr->dest_call,
                                 lr->ssid_lo, lr->ssid_hi, FALSE);
        }
    }

    for (int pi = 0; pi < g_flex_max_sessions; pi++)
        if (FlexNetSessions[pi].active) flex_advertise_drain(pi);

    if (dst->count > 0)
        FlexNet_Info("FlexNet: peer %s down — %d learned routes, "
                     "%d withdrawn, %d covered by another peer",
                     dead_call && dead_call[0] ? dead_call : "?",
                     dst->count, poisoned, covered);

    /* advertised[] is cleared so that if the peer comes back we
       re-advertise from scratch rather than assuming it still remembers
       what we told it.
     *
     * learned[] is deliberately KEPT. Clearing it here is what made
     * flex_learned_adopt() unreachable: this function runs on both
     * death paths, so by the time a returning peer reached InitSession
     * there was never anything left to adopt, and every reconnect
     * rebuilt the table and re-advertised it. The adoption diagnostic
     * showed it plainly — the fresh slot was absent from the dump
     * because its table was already zeroed.
     *
     * Keeping it is safe: flex_expected_rtt() only counts ACTIVE
     * sessions as sources, so a dead peer's routes cannot be used for
     * routing or advertised onward; the array is fixed-size so nothing grows; and a DIFFERENT
     * peer landing in this slot gets a clean table, because adoption
     * matches on peer_call and InitSession memsets when it fails.
     *
     * died_at is stamped here too. Both callers already do it, but this
     * is the one point both of them pass through, so a future third
     * caller cannot forget. */
    dst->died_at = time(NULL);
    flex_adv_clear(dead_idx);
}

/* Seed a peer that has just come up with our full transit view.
 *
 * Not in the §5 text, and it is not optional. Trigger (a) fires on
 * *change*, so a peer that joins a node whose table has already
 * converged sees nothing: on IR2UFV 2026-09-17 the PCF peer came up
 * after the two xnet sessions had populated ~190 destinations and its
 * advertised[] sat at 2 — the two direct neighbours — while the other
 * peers had 119 and 126. A peer that never sends `3+` (PC/Flexnet does
 * not) would stay at that forever, so transit toward it would be
 * silently dead. Test B2 only reads as "self + direct neighbours"
 * because it assumes a cold start, where the full view IS the direct
 * set.
 *
 * force=FALSE deliberately: a fresh session's advertised[] is empty, so
 * every entry fires on the never-advertised sentinel anyway, and
 * leaving the jitter rule in play keeps one decision path. The queue
 * drains at the peer's family rate — ~16 min for a 190-entry table to
 * a PCF peer — which is the bucket doing its job, not a burst.
 */
static void flex_advertise_seed_peer(int peer_idx)
{
    if (!g_flexnet_transit_enabled) return;
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return;

    int walked = 0, queued = 0;
    flex_advertise_walk_for_peer(peer_idx, FALSE, FALSE, &walked, &queued);
    if (queued > 0) flex_advertise_drain(peer_idx);

    /* Anchor the 120 s timer — this walk covered the direct set too. */
    FlexNetLearned[peer_idx].last_advert = time(NULL);

    if (FLEXNET_DEBUG)
    {
        char peer[20] = {0};
        flex_sess_peer_call(&FlexNetSessions[peer_idx], peer, sizeof(peer));
        FlexNet_Trace("FlexNet: SEED peer=%s entries=%d queued=%d",
                     peer, walked, queued);
    }
}

/* Re-offer the direct-neighbour set to one peer (RFC §5.5 / test B2).
 * Used both for a peer that has just come up — which otherwise learns
 * nothing from us until something changes — and for the 120 s
 * keepalive that stops xnet ageing those entries out between changes.
 * force=TRUE bypasses only the jitter floor; the records still ride
 * the peer's token bucket, so this cannot burst however often it runs.
 */
static void flex_advertise_neighbours(int peer_idx)
{
    if (!g_flexnet_transit_enabled) return;
    if (peer_idx < 0 || peer_idx >= g_flex_max_sessions) return;

    int walked = 0, queued = 0;
    flex_advertise_walk_for_peer(peer_idx, TRUE, TRUE, &walked, &queued);
    if (walked > 0) flex_advertise_drain(peer_idx);

    /* Anchor the 120 s timer here, not only in FlexNet_Timer. Every
       path that refreshes the direct set has now done so, and
       last_advert starting at the epoch would otherwise make the
       timer's first tick fire a duplicate refresh seconds after the
       session-init one — observed on IR2UFV 2026-09-17. (rc2 kept
       this assignment inside flex_send_own_routes for the same
       reason; it went with the cap+cursor block.) */
    FlexNetLearned[peer_idx].last_advert = time(NULL);

    if (FLEXNET_DEBUG && walked > 0)
    {
        char peer[20] = {0};
        flex_sess_peer_call(&FlexNetSessions[peer_idx], peer, sizeof(peer));
        FlexNet_Trace("FlexNet: NBR-REFRESH peer=%s direct=%d queued=%d",
                     peer, walked, queued);
    }
}

static void flex_send_own_routes(LINKTABLE * LINK, BOOL defer_eob)
{
    /* v2.1.6: removed the leading "3+\r" emit. Per the protocol
       spec §2.6 and confirmed by direct observation of the
       xnet-14 ↔ IW2OHX-12 (PC/Flexnet) link, "3+\r" means
       "PLEASE SEND ME YOUR ROUTES" — a REQUEST sent to the peer.
       Sending it as a preamble to our OWN record stream is a
       protocol violation: we're asking the peer for routes while
       immediately dumping ours, which PC/Flexnet treats as a
       malformed exchange and DISCs the session. xnet emits
       compact records spontaneously (no leading token) and replies
       with "3-\r" only when the peer's "3+\r" request arrives.
       The trailing "3-\r" below is kept — it correctly signals
       "end of OUR batch" per the spec. */

    /* Use the NODE callsign (MYCALL) as our FlexNet identity */
    char mycall[20] = {0};
    int my_ssid = 0;

    ConvFromAX25(MYCALL, mycall);

    /* Trim trailing spaces */
    int slen = strlen(mycall);
    while (slen > 0 && mycall[slen - 1] == ' ')
        mycall[--slen] = '\0';

    /* Parse SSID from "IW2OHX-13" */
    char * dash = strchr(mycall, '-');
    if (dash)
    {
        my_ssid = atoi(dash + 1);
        *dash = '\0';  /* base call only for route record */
    }

    /* v1.10.0: advertise the configured SSID range if set, otherwise
       fall back to the node's own SSID only (pre-v1.10.0 behaviour).
       The range must include `my_ssid` so the node itself remains
       reachable on the FlexNet cloud — clamp accordingly if the
       operator's config left it out. */
    int ssid_lo = my_ssid, ssid_hi = my_ssid;
    flex_own_ssid_range(my_ssid, &ssid_lo, &ssid_hi);

    /* Single compact record carrying the configured (ssid_lo,ssid_hi)
       range. xnet and other FlexNet implementations display the
       range as e.g. "IR2UFV 0-8" when the wire record encodes both
       SSID bytes distinctly. */
    if (mycall[0])
    {
        /* v2.3 — the local calls ride in the same frame. */
        unsigned char route[FLEXNET_ADVERT_FRAME_BYTES];
        int rlen = flex_build_own_frame(route, sizeof(route),
                                        mycall, ssid_lo, ssid_hi,
                                        FlexNetLocalCalls, FlexNetLocalCount);
        if (rlen > 0)
        {
            /* Debug: log the exact bytes we're about to put on the
               wire so we can compare with what xnet actually parses. */
            char hex[3*32+1] = {0};
            char asc[32+1]   = {0};
            int n = rlen > 32 ? 32 : rlen;
            for (int i = 0; i < n; i++) {
                snprintf(&hex[i*3], 4, "%02X ", route[i]);
                asc[i] = (route[i] >= 0x20 && route[i] < 0x7F) ? route[i] : '.';
            }
            FlexNet_Log("ROUTE-TX: len=%d hex=[%s] ascii=[%s]", rlen, hex, asc);
            flex_send_frame(LINK, FLEXNET_PID_CE, route, rlen);
        }
    }

    /* v2.2 rc4 — transit re-advertisement no longer happens here.
       This function emits our OWN record only; learned routes are
       emitted by flex_advertise_check/flex_advertise_drain as table
       mutations happen (RFC §5). The cap + rotating-cursor block that
       used to sit here is what rc1-rc3 failed on three times: see
       RFC §16/§17 before re-introducing anything clock-driven. */

    /* Release token. Deferred for a `3+` response — there the '3-'
       is queued behind the transit records, so end-of-batch actually
       means it (see flex_advertise_drain). */
    if (!defer_eob)
    {
        unsigned char rel[] = { '3', '-', '\r' };
        flex_send_frame(LINK, FLEXNET_PID_CE, rel, 3);
    }

    /* Decode neighbor for logging */
    char nbr[20] = {0};
    ConvFromAX25(LINK->LINKCALL, nbr);
    slen = strlen(nbr);
    while (slen > 0 && nbr[slen - 1] == ' ') nbr[--slen] = '\0';

    int n_local = 0;
    for (int i = 0; i < FlexNetLocalCount; i++)
        if (FlexNetLocalCalls[i].state == FLEX_LOCAL_BOUND) n_local++;
    FlexNet_Info("FlexNet: advertising %s (%d-%d) + %d local call(s) "
                 "RTT=1 to %s", mycall, ssid_lo, ssid_hi, n_local, nbr);
}

/* ── FlexNet L2 forwarding (post-GA milestone) ───────────────────────── */
/*
 * Symmetric digi-chain rewriting: what the real routers do, captured on
 * PC/Flexnet IW2OHX-12 on 2026-09-17 while it forwarded a user session
 * from IW2OHX-4 to IGATE two hops beyond it —
 *
 *   in   IW7EAS-2->IGATE   IW2OHX-4* IW2OHX-12                SABM
 *   out  IW7EAS-2->IGATE   IW2OHX-4* IW2OHX-12* IW2OHX-14     SABM
 *   in   IGATE->IW7EAS-2   IW2OHX-14* IW2OHX-12 IW2OHX-4      UA
 *   out  IGATE->IW7EAS-2   IW2OHX-12* IW2OHX-4                UA
 *
 * Forward: set our H-bit, APPEND the next hop as a new unrepeated digi.
 * Reverse: REMOVE the entry we appended, set our H-bit. The originator
 * only ever sees the chain it sent, so AX.25 V2's "the UA's digi list is
 * the reverse of the SABM's" invariant holds.
 *
 * PROTOCOL_SPEC §5.1 used to call this illegal, which is why it was
 * never built: extension alone does break V2, and v1.9.4 did only the
 * extension. Contraction is the other half. See §5.2 and
 * research/l2_forwarding_2026-09-17/.
 *
 * The reverse path is the dangerous part. "The digi I appended" and "a
 * digi the originator supplied" are indistinguishable by inspection, so
 * removing one on a guess would corrupt a stranger's session rather than
 * ours. Hence FlexNetL2Transit[] below: we only ever remove a hop we
 * recorded appending, for that exact (user, dest, port) triple.
 */

/* FLEXNET_L2_MAX_DIGIS is defined with the path-cache constants near the
   top: the PATH_REQ answer needs the same ceiling, and one definition
   cannot drift from the other. */
/* A circuit slot has three horizons, because "idle" means different
   things for a connection that is still open and one that is over:
     LINGER  kept this long after the teardown completes (UA to a DISC,
             or a DM), so a retransmitted DISC or UA — the originator
             retries until it sees one — is still contracted instead of
             delivered with our hop left in it;
     EVICT   an open circuit silent this long may be reclaimed, oldest
             first, but ONLY when the table is full;
     IDLE    an open circuit silent this long is dropped regardless.
   Up to v2.2.3 every slot went at 900 s idle, so a circuit whose ends
   poll less often than that (T3 off, or over 15 min) lost its
   contraction while the session was still up. */
#define FLEXNET_L2_TRANSIT_LINGER  120
#define FLEXNET_L2_TRANSIT_EVICT   900
#define FLEXNET_L2_TRANSIT_IDLE   7200
/* Frame bytes from DEST onward that we are willing to grow into. The
   buffer is BUFFLEN with the trailing bookkeeping fields at the end, so
   this stays well clear rather than computing to the byte. */
#define FLEXNET_L2_MAX_FRAME      330

/* AX.25 control-field classes the circuit lifecycle cares about. */
#define FLEX_L2K_OTHER  0       /* I, S, UI, FRMR, XID, TEST */
#define FLEX_L2K_SABM   1       /* SABM or SABME */
#define FLEX_L2K_DISC   2
#define FLEX_L2K_UA     3
#define FLEX_L2K_DM     4

/* flex_l2_slot_state() results. */
#define FLEX_L2S_LIVE       0
#define FLEX_L2S_EVICTABLE  1
#define FLEX_L2S_EXPIRED    2

struct FLEXNET_L2_TRANSIT
{
    BOOL    active;
    UCHAR   user[7];          /* ORIGIN of the forward frame */
    UCHAR   dest[7];          /* DEST of the forward frame   */
    UCHAR   appended[7];      /* the next hop PINNED for this circuit */
    UCHAR   prev_appended[7]; /* the pin it replaced; still contracted */
    int     port;             /* where forward frames arrive (user side) */
    int     out_port;         /* where they leave; 0 = `port` (pre-v2.6) */
    int     prev_out_port;    /* out_port of prev_appended */
    BOOL    closing;          /* DISC seen, not yet acknowledged */
    time_t  closed_at;        /* 0 = open, else when teardown completed */
    time_t  last_used;
};

static struct FLEXNET_L2_TRANSIT * flex_circuits_calloc(size_t n)
{
    return calloc(n, sizeof(struct FLEXNET_L2_TRANSIT));
}


/* Classify an AX.25 control byte. I and S frames are OTHER: they carry
   a live connection and change nothing about its lifecycle. */
static int flex_l2_ctl_kind(unsigned int ctl)
{
    if ((ctl & 0x01u) == 0)    return FLEX_L2K_OTHER;     /* I frame */
    if ((ctl & 0x03u) == 0x01) return FLEX_L2K_OTHER;     /* S frame */
    switch (ctl & 0xEFu)                                  /* drop P/F */
    {
    case 0x2F: case 0x6F: return FLEX_L2K_SABM;
    case 0x43:            return FLEX_L2K_DISC;
    case 0x63:            return FLEX_L2K_UA;
    case 0x0F:            return FLEX_L2K_DM;
    default:              return FLEX_L2K_OTHER;
    }
}

/* Where a slot stands at `now`. A closed circuit is evictable at once
   and expires after LINGER; an open one after EVICT / IDLE silence. */
static int flex_l2_slot_state(time_t now, time_t last_used, time_t closed_at)
{
    if (closed_at && now - closed_at > FLEXNET_L2_TRANSIT_LINGER)
        return FLEX_L2S_EXPIRED;
    if (now - last_used > FLEXNET_L2_TRANSIT_IDLE)
        return FLEX_L2S_EXPIRED;
    if (closed_at || now - last_used > FLEXNET_L2_TRANSIT_EVICT)
        return FLEX_L2S_EVICTABLE;
    return FLEX_L2S_LIVE;
}

/* Must a forward frame on a known circuit resolve a fresh next hop, or
   keep the pinned one? Up to v2.2.3 every frame re-resolved and
   overwrote `appended`, so after a route change the frames still coming
   back over the old hop were no longer recognised as ours and reached
   the originator carrying a digi it never sent — a stranger's session
   broken by us. Re-pin only when the pinned hop cannot carry the circuit
   any more, or when a SABM follows a completed teardown, which is a new
   connection. */
static int flex_l2_must_repin(int closed, int kind, int pinned_live)
{
    if (!pinned_live) return 1;
    if (closed && kind == FLEX_L2K_SABM) return 1;
    return 0;
}


/* Compare two AX.25 addresses ignoring the H (repeated) and E (end)
   bits, which change as a frame travels. */
static BOOL flex_l2_same_call(const UCHAR * a, const UCHAR * b)
{
    if (memcmp(a, b, 6) != 0) return FALSE;
    return ((a[6] & 0x1E) == (b[6] & 0x1E));
}

/* Last address entry (the one with the E bit set), or NULL if the
   address field is malformed. */
static UCHAR * flex_l2_addr_last(MESSAGE * Buffer)
{
    UCHAR * a = (UCHAR *)Buffer->DEST;
    for (int n = 0; n < 2 + FLEXNET_L2_MAX_DIGIS; n++)
    {
        if (a[6] & 0x01) return a;
        a += 7;
    }
    return NULL;
}

static int flex_l2_digi_count(MESSAGE * Buffer)
{
    UCHAR * base = (UCHAR *)Buffer->DEST;
    if (base[13] & 0x01) return 0;          /* E bit on ORIGIN: no digis */
    UCHAR * d = base + 14;
    int n = 0;
    while (n < FLEXNET_L2_MAX_DIGIS)
    {
        n++;
        if (d[6] & 0x01) break;
        d += 7;
    }
    return n;
}

static BOOL flex_l2_call_in_chain(MESSAGE * Buffer, const UCHAR * call)
{
    UCHAR * base = (UCHAR *)Buffer->DEST;
    if (flex_l2_same_call(base, call) || flex_l2_same_call(base + 7, call))
        return TRUE;
    if (base[13] & 0x01) return FALSE;
    UCHAR * d = base + 14;
    for (int n = 0; n < FLEXNET_L2_MAX_DIGIS; n++)
    {
        if (flex_l2_same_call(d, call)) return TRUE;
        if (d[6] & 0x01) break;
        d += 7;
    }
    return FALSE;
}

/* Insert `call` as a new final digi: unrepeated, E bit set. The tail
   (control, PID, info) shifts up by 7. */
static BOOL flex_l2_append_digi(MESSAGE * Buffer, const UCHAR * call)
{
    UCHAR * base = (UCHAR *)Buffer->DEST;
    UCHAR * last = flex_l2_addr_last(Buffer);
    if (!last) return FALSE;

    int flen     = (int)Buffer->LENGTH - MSGHDDRLEN;   /* DEST onward */
    int addr_len = (int)(last + 7 - base);
    if (flen < addr_len || flen + 7 > FLEXNET_L2_MAX_FRAME) return FALSE;

    memmove(base + addr_len + 7, base + addr_len,
            (size_t)(flen - addr_len));
    last[6] &= (UCHAR)~0x01;                       /* no longer the end */
    memcpy(base + addr_len, call, 6);
    /* Keep SSID and the two reserved bits, clear H, set E. */
    base[addr_len + 6] = (UCHAR)((call[6] & 0x7E) | 0x01);
    Buffer->LENGTH = (USHORT)(Buffer->LENGTH + 7);
    return TRUE;
}

/* Remove one digi entry; the tail shifts down by 7. */
static BOOL flex_l2_remove_digi(MESSAGE * Buffer, UCHAR * ent)
{
    UCHAR * base = (UCHAR *)Buffer->DEST;
    int flen = (int)Buffer->LENGTH - MSGHDDRLEN;
    int off  = (int)(ent - base);

    if (off < 14 || off + 7 > flen) return FALSE;
    BOOL was_last = (ent[6] & 0x01) != 0;

    memmove(ent, ent + 7, (size_t)(flen - off - 7));
    Buffer->LENGTH = (USHORT)(Buffer->LENGTH - 7);

    if (was_last && off >= 21)          /* a digi still precedes it */
        ent[-1] |= 0x01;                /* byte 6 of the previous entry */
    else if (was_last)
        base[13] |= 0x01;               /* no digis left: end on ORIGIN */
    return TRUE;
}


/* Map a normalised neighbour callsign to an active session index, or -1.
 *
 * A destination restored from the on-disk cache — or simply not yet
 * refreshed by a CE compact batch — carries via_session_idx = -1 while
 * its via_callsign is perfectly good. L2 forwarding used to decline
 * those outright, so transit was unavailable for the whole
 * post-restart window: 55 `no live session` declines landed during the
 * 21:14 DB0ALG failure on 2026-09-17, alongside the over-long path
 * reply. Two independent causes, one symptom, and fixing only the
 * visible one would have left this in place.
 *
 * Resolving by callsign lets the index heal itself on first use. */
static int flex_session_for_call(const char * call)
{
    if (!call || !call[0]) return -1;

    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        if (!FlexNetSessions[i].active) continue;
        if (!FlexNetSessions[i].peer_callsign[0]) continue;

        /* char[20]: ConvFromAX25 writes more than 10 bytes, and sizing
           this by FLEXNET_MAX_CALLSIGN has overflowed here before. */
        char peer[20] = {0};
        ConvFromAX25((unsigned char *)FlexNetSessions[i].peer_callsign,
                     (unsigned char *)peer);
        int sl = (int)strlen(peer);
        while (sl > 0 && peer[sl - 1] == ' ') peer[--sl] = '\0';

        if (strcasecmp(peer, call) == 0) return i;
    }
    return -1;
}

/* Is `prev` — the digi just before ours in a returning frame — a hop we
   appended for this circuit? Only then may it be removed. The current
   pin and the one it replaced both qualify, so a re-pin does not strand
   frames already in flight on the old path. */
static int flex_l2_is_our_hop(const struct FLEXNET_L2_TRANSIT * e,
                              const UCHAR * prev)
{
    if (!(prev[6] & 0x80)) return 0;             /* must be repeated */
    if (e->appended[0] && flex_l2_same_call(prev, e->appended))
        return 1;
    if (e->prev_appended[0] && flex_l2_same_call(prev, e->prev_appended))
        return 1;
    return 0;
}

/* Advance a circuit's lifecycle by the frame just carried. A DISC opens
   the teardown, its UA (or any DM) completes it; a SABM reopens. */
static void flex_l2_note_ctl(struct FLEXNET_L2_TRANSIT * e, int kind,
                             time_t now)
{
    switch (kind)
    {
    case FLEX_L2K_SABM:
        e->closing = FALSE;
        e->closed_at = 0;
        break;
    case FLEX_L2K_DISC:
        e->closing = TRUE;
        break;
    case FLEX_L2K_UA:
        if (e->closing && !e->closed_at) e->closed_at = now;
        break;
    case FLEX_L2K_DM:
        if (!e->closed_at) e->closed_at = now;
        break;
    default:
        break;
    }
}

/* Has this frame already been through us — our own call repeated in the
   chain before the entry we are now processing? */
static BOOL flex_l2_self_repeated(MESSAGE * Buffer, const UCHAR * ourdigi)
{
    UCHAR * d = (UCHAR *)Buffer->DEST + 14;
    for (; d < ourdigi; d += 7)
        if ((d[6] & 0x80) && flex_l2_same_call(d, ourdigi)) return TRUE;
    return FALSE;
}

static int flex_l2_active_circuits(void)
{
    int n = 0;
    time_t now = time(NULL);
    for (int i = 0; i < g_flex_max_circuits; i++)
    {
        struct FLEXNET_L2_TRANSIT * e = &FlexNetL2Transit[i];
        if (e->active && flex_l2_slot_state(now, e->last_used, e->closed_at)
                             != FLEX_L2S_EXPIRED)
            n++;
    }
    return n;
}

/* Look up the circuit (user, dest, port); with `create`, allocate one.
   When the table is full an evictable slot is reclaimed — a closed
   circuit first, else the longest-silent open one. A live circuit is
   never evicted: declining a new circuit costs one connect attempt,
   losing a live one's contraction corrupts it. */
static struct FLEXNET_L2_TRANSIT *
flex_l2_find(const UCHAR * user, const UCHAR * dest, int port, BOOL create)
{
    struct FLEXNET_L2_TRANSIT * spare = NULL, * closed = NULL, * oldest = NULL;
    time_t now = time(NULL);

    for (int i = 0; i < g_flex_max_circuits; i++)
    {
        struct FLEXNET_L2_TRANSIT * e = &FlexNetL2Transit[i];
        int st = e->active
               ? flex_l2_slot_state(now, e->last_used, e->closed_at)
               : FLEX_L2S_EXPIRED;
        if (e->active && st == FLEX_L2S_EXPIRED)
            e->active = FALSE;
        if (e->active && e->port == port &&
            flex_l2_same_call(e->user, user) &&
            flex_l2_same_call(e->dest, dest))
            return e;
        if (!e->active)
        {
            if (!spare) spare = e;
            continue;
        }
        if (st != FLEX_L2S_EVICTABLE) continue;
        if (e->closed_at)
        {
            if (!closed || e->closed_at < closed->closed_at) closed = e;
        }
        else if (!oldest || e->last_used < oldest->last_used)
            oldest = e;
    }
    if (!create) return NULL;
    if (!spare)
    {
        spare = closed ? closed : oldest;
        if (!spare) return NULL;
        g_l2_fwd_evicted++;
        FlexNet_Log("L2FWD-EVICT: reclaimed a %s circuit, idle %lds",
                    spare->closed_at ? "closed" : "silent",
                    (long)(now - spare->last_used));
    }

    memset(spare, 0, sizeof(*spare));
    spare->active = TRUE;
    memcpy(spare->user, user, 7);
    memcpy(spare->dest, dest, 7);
    spare->port = port;
    spare->last_used = now;
    return spare;
}

/* Port a circuit's forward frames leave on. */
static int flex_l2_out_eff(const struct FLEXNET_L2_TRANSIT * e)
{
    return e->out_port ? e->out_port : e->port;
}

/* The circuit a RETURNING frame belongs to: forward circuit (user, dest)
   whose frames leave on `port`, by its current pin or the one that pin
   replaced. Returning frames arrive where forward ones left, which on a
   cross-port circuit is not the circuit's own port. */
static struct FLEXNET_L2_TRANSIT *
flex_l2_find_rev(const UCHAR * user, const UCHAR * dest, int port)
{
    time_t now = time(NULL);
    for (int i = 0; i < g_flex_max_circuits; i++)
    {
        struct FLEXNET_L2_TRANSIT * e = &FlexNetL2Transit[i];
        if (!e->active ||
            flex_l2_slot_state(now, e->last_used, e->closed_at)
                == FLEX_L2S_EXPIRED)
            continue;
        if (!flex_l2_same_call(e->user, user) ||
            !flex_l2_same_call(e->dest, dest))
            continue;
        if (flex_l2_out_eff(e) == port) return e;
        if (e->prev_appended[0] && e->prev_out_port == port) return e;
    }
    return NULL;
}

/* Port a frame we digipeat leaves on, from what is known about it, most
   authoritative first: the circuit it returns on (back to where the
   forward frames came from), the forward circuit it belongs to (its
   pinned out-port), a FLEXNETEXTERNAL station or a FlexNet neighbour as
   the next hop. 0 = not known; with nothing known the frame stays on the
   port it arrived on, as stock digipeating does. */
static int flex_l2_out_port(int arrive, int rev_port, int fwd_out,
                            int ext_port, int peer_port)
{
    if (rev_port)  return rev_port;
    if (fwd_out)   return fwd_out;
    if (ext_port)  return ext_port;
    if (peer_port) return peer_port;
    return arrive;
}

/* Resolve the next hop toward DEST from the routing table.
 * Returns 0 with `nexthop` filled, 1 when DEST is our own neighbour (plain
 * digipeat is correct, nothing to append), -1 when we decline. On 0 and 1
 * `*hop_port` is the port the next hop is on. Every decline says why: a
 * silent one is indistinguishable from the hook not running at all, which
 * cost a test cycle to work out the first time. */
static int flex_l2_resolve_hop(const UCHAR * dest_ax, const char * user_s,
                               const char * dest_s, UCHAR * nexthop,
                               int * hop_port)
{
    /* v2.6 — a FLEXNETEXTERNAL station is adjacent by configuration. */
    int ext = flex_external_port(dest_s);
    if (ext)
    {
        *hop_port = ext;
        FlexNet_Log("L2FWD-EXTERNAL: %s->%s external station on port %d",
                    user_s, dest_s, ext);
        return 1;
    }

    int di = flex_find_dest_for_target(dest_s);
    if (di < 0)
    {
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s dest not in our table",
                    user_s, dest_s);
        return -1;
    }

    int via = FlexNetDests[di].via_session_idx;
    if (via < 0 || via >= g_flex_max_sessions ||
        !FlexNetSessions[via].active)
    {
        /* Heal an unresolved index from via_callsign instead of
           declining — see flex_session_for_call(). */
        int healed = flex_session_for_call(FlexNetDests[di].via_callsign);
        if (healed >= 0)
        {
            FlexNetDests[di].via_session_idx = healed;
            FlexNet_Log("L2FWD-HEAL: %s->%s via_session_idx %d -> %d "
                        "(resolved from via=%s)", user_s, dest_s, via,
                        healed, FlexNetDests[di].via_callsign);
            via = healed;
        }
    }
    if (via < 0 || via >= g_flex_max_sessions ||
        !FlexNetSessions[via].active)
    {
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s no live session for it "
                    "(via_session_idx=%d via=%s)", user_s, dest_s, via,
                    FlexNetDests[di].via_callsign[0]
                        ? FlexNetDests[di].via_callsign : "?");
        return -1;
    }

    const UCHAR * nh = (const UCHAR *)FlexNetSessions[via].peer_callsign;
    if (!nh[0])
    {
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s session %d has no stashed "
                    "peer callsign", user_s, dest_s, via);
        return -1;
    }
    /* Adjacent: the next hop IS the destination, so there is nothing to
       add and stock digipeating delivers it. */
    *hop_port = FlexNetSessions[via].port;
    if (flex_l2_same_call(nh, dest_ax))
    {
        FlexNet_Log("L2FWD-ADJACENT: %s->%s is our own neighbour on port "
                    "%d — plain digipeat is correct here", user_s, dest_s,
                    *hop_port);
        return 1;
    }
    memcpy(nexthop, nh, 7);
    return 0;
}

/* Reverse path: remove the hop we appended, if — and only if — our own
   circuit table says we put it there. An originator-supplied digi looks
   identical here, and removing one of those would break a session that
   is nothing to do with us. Returns our (moved) entry, or NULL when the
   frame is not ours to contract. */
static UCHAR * flex_l2_contract(struct PORTCONTROL * PORT, MESSAGE * Buffer,
                                UCHAR * ourdigi, int kind,
                                const char * user_s, const char * dest_s)
{
    UCHAR * base = (UCHAR *)Buffer->DEST;
    UCHAR * prev = ourdigi - 7;
    struct FLEXNET_L2_TRANSIT * e =
        flex_l2_find_rev(base, base + 7, PORT->PORTNUMBER);
    if (!e || !flex_l2_is_our_hop(e, prev)) return NULL;

    BOOL old_path = !flex_l2_same_call(prev, e->appended);
    if (!flex_l2_remove_digi(Buffer, prev)) return NULL;

    time_t now = time(NULL);
    e->last_used = now;
    flex_l2_note_ctl(e, kind, now);
    g_l2_fwd_contracted++;
    FlexNet_Log("L2FWD-CONTRACT: %s->%s removed %s hop (port %d, digis now "
                "%d)%s", user_s, dest_s, old_path ? "previous" : "pinned",
                PORT->PORTNUMBER, flex_l2_digi_count(Buffer),
                e->closed_at ? ", circuit closed" : "");
    return ourdigi - 7;
}

/* Forward path, part 1: the pinned hop if it still holds, else a fresh
   one from the routing table. Returns 0 with `nexthop` filled (`*pinned`
   says which), 1 adjacent, -1 declined. */
static int flex_l2_pick_hop(struct FLEXNET_L2_TRANSIT * e, int kind,
                            const UCHAR * dest_ax, const char * user_s,
                            const char * dest_s, UCHAR * nexthop,
                            BOOL * pinned, int * hop_port)
{
    *pinned = FALSE;
    if (e && e->appended[0])
    {
        char pin_s[20] = {0};
        flex_normalize_callsign(e->appended, pin_s, sizeof(pin_s));
        int live = flex_session_for_call(pin_s) >= 0;
        if (!flex_l2_must_repin(e->closed_at != 0, kind, live))
        {
            memcpy(nexthop, e->appended, 7);
            *pinned = TRUE;
            *hop_port = flex_l2_out_eff(e);
            return 0;
        }
        FlexNet_Log("L2FWD-REPIN: %s->%s pinned hop %s %s", user_s, dest_s,
                    pin_s, live ? "(new connection after teardown)"
                                : "has no live session");
    }
    return flex_l2_resolve_hop(dest_ax, user_s, dest_s, nexthop, hop_port);
}

/* Forward path, part 2: append `nexthop` and record it on the circuit. */
static BOOL flex_l2_extend(struct PORTCONTROL * PORT, MESSAGE * Buffer,
                           struct FLEXNET_L2_TRANSIT * e, const UCHAR * nexthop,
                           BOOL pinned, int hop_port, int kind,
                           const char * user_s, const char * dest_s)
{
    UCHAR * base = (UCHAR *)Buffer->DEST;
    BOOL fresh = (e == NULL);

    if (!e) e = flex_l2_find(base + 7, base, PORT->PORTNUMBER, TRUE);
    if (!e)
    {
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s transit table full, every "
                    "circuit live", user_s, dest_s);
        return FALSE;
    }
    if (!e->appended[0]) fresh = TRUE;

    if (!flex_l2_append_digi(Buffer, nexthop))
    {
        if (fresh) e->active = FALSE;
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s append failed (len %d)",
                    user_s, dest_s, (int)Buffer->LENGTH);
        return FALSE;
    }

    char nh_s[20] = {0};
    flex_normalize_callsign(nexthop, nh_s, sizeof(nh_s));
    if (!pinned && !fresh && !flex_l2_same_call(e->appended, nexthop))
    {
        char old_s[20] = {0};
        flex_normalize_callsign(e->appended, old_s, sizeof(old_s));
        memcpy(e->prev_appended, e->appended, 7);
        e->prev_out_port = flex_l2_out_eff(e);
        g_l2_fwd_repinned++;
        FlexNet_Info("FlexNet: L2FWD-REPIN %s->%s %s -> %s (old hop still "
                     "contracted)", user_s, dest_s, old_s, nh_s);
    }
    if (!pinned)
    {
        memcpy(e->appended, nexthop, 7);
        e->out_port = hop_port;
    }

    time_t now = time(NULL);
    e->last_used = now;
    flex_l2_note_ctl(e, kind, now);
    g_l2_fwd_extended++;

    /* v2.11.1 — per-circuit chatter: console only in debug builds. */
    if (!pinned)
    {
        if (FLEXNET_DEBUG)
            FlexNet_Info("FlexNet: L2FWD %s->%s via %s (pinned, digis now %d)",
                     user_s, dest_s, nh_s, flex_l2_digi_count(Buffer));
    }
    else
        FlexNet_Log("L2FWD %s->%s via %s (pinned hop, digis now %d)",
                    user_s, dest_s, nh_s, flex_l2_digi_count(Buffer));
    return TRUE;
}

/* Is the AX.25 call `ax` one of our FLEXNETEXTERNAL stations? Its port,
   or 0. */
static int flex_l2_external_port(const UCHAR * ax)
{
    char call[20] = {0};
    flex_normalize_callsign(ax, call, sizeof(call));
    return flex_external_port(call);
}

/* Port of the FlexNet neighbour `ax`, 0 if it is not one. A neighbour can
   hold sessions on several ports (two RF links to the same node): the
   arrival port wins if it is among them — no reason to leave it — else
   the one with the cheapest link. */
static int flex_l2_peer_port(const UCHAR * ax, int arrive)
{
    int best = 0, best_lt = 0;
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        const struct FLEXNET_SESSION * s = &FlexNetSessions[i];
        if (!s->active || !s->peer_callsign[0]) continue;
        if (!flex_l2_same_call((const UCHAR *)s->peer_callsign, ax)) continue;
        if (s->port == arrive) return arrive;
        int lt = s->our_link_time > 0 ? s->our_link_time : FLEXNET_RTT_INFINITY;
        if (!best || lt < best_lt)
        {
            best    = s->port;
            best_lt = lt;
        }
    }
    return best;
}

/* Does `port` carry FlexNet at all — a FLEXNET=YES KISS port, or any port
   with a live FlexNet session (AXUDP with F-flagged MAP entries)? */
static BOOL flex_port_carries_flexnet(int port)
{
    if (flex_port_is_flexnet(port)) return TRUE;
    for (int i = 0; i < g_flex_max_sessions; i++)
        if (FlexNetSessions[i].active && FlexNetSessions[i].port == port)
            return TRUE;
    return FALSE;
}

/* v2.6 — remember that a frame to an adjacent destination left on another
   port, so its replies find their way back even when the user is not a
   FlexNet neighbour we could look up (an RF user digipeating through us). */
static void flex_l2_note_adjacent(int arrive, MESSAGE * Buffer,
                                  struct FLEXNET_L2_TRANSIT * e, int hop_port,
                                  int kind, const char * user_s,
                                  const char * dest_s)
{
    UCHAR * base = (UCHAR *)Buffer->DEST;
    if (!e) e = flex_l2_find(base + 7, base, arrive, TRUE);
    if (!e)
    {
        FlexNet_Log("L2FWD-XPORT: %s->%s transit table full, replies rely "
                    "on the neighbour lookup", user_s, dest_s);
        return;
    }
    e->out_port = hop_port;
    time_t now = time(NULL);
    e->last_used = now;
    flex_l2_note_ctl(e, kind, now);
}

/* Which port the frame leaves on: 0 = the arrival port (stock digipeat).
   Port switching is allowed with FLEXNETCROSSPORT, or when a
   FLEXNETEXTERNAL station is one end of the frame or its next hop — the
   sysop named that station's port explicitly. */
static int flex_l2_choose_port(struct PORTCONTROL * PORT, MESSAGE * Buffer,
                               UCHAR * ourdigi, const char * user_s,
                               const char * dest_s)
{
    int     arrive = PORT->PORTNUMBER;
    UCHAR * base   = (UCHAR *)Buffer->DEST;
    UCHAR * next   = (ourdigi[6] & 0x01) ? base : ourdigi + 7;

    int ext_next = flex_l2_external_port(next);
    BOOL allowed = flex_crossport_active() || ext_next ||
                   flex_l2_external_port(base) ||
                   flex_l2_external_port(base + 7);
    if (!allowed) return 0;

    /* A returning frame has DEST and ORIGIN swapped relative to its
       circuit's forward direction. */
    struct FLEXNET_L2_TRANSIT * rev = flex_l2_find_rev(base, base + 7, arrive);
    struct FLEXNET_L2_TRANSIT * fwd = flex_l2_find(base + 7, base, arrive,
                                                   FALSE);
    int out = flex_l2_out_port(arrive,
                               rev ? rev->port : 0,
                               fwd ? flex_l2_out_eff(fwd) : 0,
                               ext_next,
                               flex_l2_peer_port(next, arrive));
    if (out == arrive) return 0;

    /* Digipeat() skips its DIGIFLAG test when given a target port; a port
       that does not digipeat must not start doing so through us. */
    if (PORT->DIGIFLAG == 0 || !GetPortTableEntryFromPortNum(out))
        return 0;

    g_l2_fwd_crossport++;
    FlexNet_Log("L2FWD-XPORT: %s->%s port %d -> %d (%s)", user_s, dest_s,
                arrive, out, rev ? "returning" : fwd ? "circuit"
                : ext_next ? "external" : "neighbour");
    return out;
}

/*
 * Rewrite the digi chain of a frame that lists us as the next digi, so a
 * destination which is NOT adjacent to us can still be reached.
 *
 * Returns the (possibly moved) pointer to our own digi entry, which the
 * caller passes to Digipeat() — Digipeat sets the H bit and transmits.
 * Returns the pointer unchanged when we decline, so the caller's normal
 * digipeat behaviour is preserved and the 1-hop case is untouched.
 * Returns NULL only when the frame must be dropped: it has looped back
 * to us on a circuit we forwarded.
 *
 * `*to_port` is the port to send on, or 0 for the arrival port. It is
 * non-zero only with FLEXNETCROSSPORT, or for a FLEXNETEXTERNAL station.
 *
 * The next hop is pinned per circuit (user, dest, port) on the first
 * frame and kept for the circuit's life; see flex_l2_must_repin().
 */
/* Largest info field an I-frame on LINK may carry so the whole frame
   stays within FLEXNETL2FRAMELEN. 0 = no cap needed (cap off, or the
   limit leaves room for a full 256-byte info field). The digi count is
   the one SETUPADDRESSES() writes: DIGIS[] entries up to the first empty
   one, at most 8. */
int FlexNet_L2InfoCap(const struct _LINKTABLE * LINK)
{
    if (!LINK || g_flexnet_l2_framelen <= 0) return 0;
    int ndigis = 0;
    while (ndigis < 8 && LINK->DIGIS[ndigis * 7] != 0) ndigis++;
    int cap = g_flexnet_l2_framelen - (14 + 7 * ndigis + 2);
    if (cap >= 256) return 0;
    if (cap < FLEXNET_L2_INFO_FLOOR) cap = FLEXNET_L2_INFO_FLOOR;
    return cap;
}

/* Count one I-frame split by the FLEXNETL2FRAMELEN cap (for FL). */
void FlexNet_NoteL2FrameSplit(void)
{
    g_l2_framelen_splits++;
}

UCHAR * FlexNet_L2Transit(struct PORTCONTROL * PORT, MESSAGE * Buffer,
                          UCHAR * ourdigi, int * to_port)
{
    if (to_port) *to_port = 0;
    if (!g_flexnet_transit_enabled || !g_flexnet_l2_transit_enabled)
        return ourdigi;
    if (!PORT || !Buffer || !ourdigi || !to_port) return ourdigi;

    UCHAR * base = (UCHAR *)Buffer->DEST;
    int our_off  = (int)(ourdigi - base);
    if (our_off < 14 || ((our_off - 14) % 7) != 0) return ourdigi;
    int arrive = PORT->PORTNUMBER;

    /* Only ever on a port carrying FlexNet peers — or, from v2.6, for a
       FLEXNETEXTERNAL station at either end, and for any station on a
       FlexNet port once FLEXNETCROSSPORT is on: an RF user digipeating
       "via NODE" to a FlexNet destination is routed, as PC/Flexnet does. */
    if (!FlexNet_IsPeerFlexNetMapped(Buffer->ORIGIN, arrive) &&
        flex_l2_digi_count(Buffer) < 2 &&
        !flex_l2_external_port(base) && !flex_l2_external_port(base + 7) &&
        !(flex_crossport_active() && flex_port_carries_flexnet(arrive)))
        return ourdigi;

    /* The control byte follows the last address entry; without one there
       is no lifecycle to track and nothing safe to rewrite. */
    UCHAR * last = flex_l2_addr_last(Buffer);
    if (!last || (int)(last + 8 - base) > (int)Buffer->LENGTH - MSGHDDRLEN)
        return ourdigi;
    int kind = flex_l2_ctl_kind(last[7]);

    char dest_s[20] = {0}, user_s[20] = {0};
    flex_normalize_callsign(base,     dest_s, sizeof(dest_s));
    flex_normalize_callsign(base + 7, user_s, sizeof(user_s));

    /* ── reverse path ── the hop we appended comes back as the digi just
       BEFORE us, already repeated. Not ours ⇒ fall through: a plain
       digipeat is correct when the originator built the chain itself. */
    if (our_off >= 21)
    {
        UCHAR * moved = flex_l2_contract(PORT, Buffer, ourdigi, kind,
                                         user_s, dest_s);
        if (moved)
        {
            *to_port = flex_l2_choose_port(PORT, Buffer, moved, user_s,
                                           dest_s);
            return moved;
        }
    }

    /* ── forward path ── only when we are the last digi, i.e. DEST may be
       beyond us. */
    if (!(ourdigi[6] & 0x01))
    {
        *to_port = flex_l2_choose_port(PORT, Buffer, ourdigi, user_s, dest_s);
        return ourdigi;
    }

    struct FLEXNET_L2_TRANSIT * e = flex_l2_find(base + 7, base, arrive,
                                                 FALSE);

    /* A frame on a circuit we forward that already carries our call as a
       repeated digi has gone round a loop. The 8-digi ceiling would end
       it eventually; ending it here keeps it off the links. */
    if (e && flex_l2_self_repeated(Buffer, ourdigi))
    {
        g_l2_fwd_looped++;
        FlexNet_Info("FlexNet: L2FWD-LOOP %s->%s came back to us — dropped",
                     user_s, dest_s);
        return NULL;
    }

    UCHAR nexthop[7];
    BOOL  pinned   = FALSE;
    int   hop_port = 0;
    int   rc = flex_l2_pick_hop(e, kind, base, user_s, dest_s, nexthop,
                                &pinned, &hop_port);
    if (rc == 1 && hop_port && hop_port != arrive &&
        (flex_crossport_active() || flex_l2_external_port(base)))
        flex_l2_note_adjacent(arrive, Buffer, e, hop_port, kind, user_s,
                              dest_s);
    if (rc != 0)                           /* adjacent, or declined */
    {
        *to_port = flex_l2_choose_port(PORT, Buffer, ourdigi, user_s, dest_s);
        return ourdigi;
    }

    /* Loop guard, and it doubles as split-horizon: if the next hop is
       already in the chain the frame has been there. */
    if (flex_l2_call_in_chain(Buffer, nexthop))
    {
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s next hop already in chain%s",
                    user_s, dest_s, pinned ? " (pinned)" : "");
        return ourdigi;
    }

    /* Without cross-port routing a next hop on another port cannot be
       carried: stock digipeating would send it out of the wrong port. */
    if (hop_port != arrive && !flex_crossport_active())
    {
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s next hop is on port %d, arrived "
                    "on %d, FLEXNETCROSSPORT off", user_s, dest_s, hop_port,
                    arrive);
        return ourdigi;
    }

    int ndigis = flex_l2_digi_count(Buffer);
    int cap = PORT->PORTMAXDIGIS ? PORT->PORTMAXDIGIS : FLEXNET_L2_MAX_DIGIS;
    if (cap > FLEXNET_L2_MAX_DIGIS) cap = FLEXNET_L2_MAX_DIGIS;
    if (ndigis >= cap)
    {
        g_l2_fwd_declined++;
        FlexNet_Log("L2FWD-DECLINE: %s->%s digi chain full (%d/%d) — "
                    "this is FlexNet's hop limit, AX.25 has no TTL",
                    user_s, dest_s, ndigis, cap);
        return ourdigi;
    }

    if (flex_l2_extend(PORT, Buffer, e, nexthop, pinned, hop_port, kind,
                       user_s, dest_s))
        *to_port = flex_l2_choose_port(PORT, Buffer, ourdigi, user_s, dest_s);
    return ourdigi;
}

/* ── PCF L2-Cycle Adoption Hook ──────────────────────────────────────── */
/*
 * v2.1.25 — adopt an existing FlexNet session onto a new LINKTABLE
 * pointer on the SABM-accept path.
 *
 * Wire evidence (pcap on iw2ohx-gw, 2026-05-29/30) shows PC/Flexnet
 * IW2OHX-12 actively DISC's the L2 link on a ~2 h interval, then
 * immediately re-SABMs with a fresh CID. The DISC causes BPQ to
 * CLEAROUTLINK the LINKTABLE entry; the SABM then triggers BPQ to
 * allocate a fresh LINKTABLE slot, hit the L2Code.c FlexNet
 * SABM-accept hook, and call FlexNet_InitSession() which sends a
 * fresh CE-INIT. PC/Flexnet treats every received INIT as "this
 * is a new peer, reseed the link-cost ring" — and we get the
 * `600 4095 …` outliers in PCF's L * row that v2.1.13 takes ~5
 * min to converge back.
 *
 * This function lets the SABM-accept hook recognise the cycle and
 * just MIGRATE the existing FlexNetSessions[] entry to the new
 * LINK pointer, preserving `got_peer_init` / `sent_routes` /
 * `peer_ka_term` / `peer_max_ssid`. No fresh INIT means PC/Flexnet
 * doesn't reseed.
 *
 * Returns TRUE if a session was adopted (caller should skip
 * FlexNet_InitSession), FALSE if no matching session exists and
 * the caller should fall through to the normal new-session path.
 */
BOOL FlexNet_TryAdoptSession(struct _LINKTABLE * new_link, int bpq_port)
{
    if (!new_link) return FALSE;
    if (new_link->LINKCALL[0] == 0) return FALSE;

    /* v2.5 — adoption exists for PC/Flexnet's AXIP link cycle. A SABM
       from a FLEXNETLINK neighbour is a new L2 session — the neighbour
       restarted or reset the link — and a restarted neighbour needs our
       INIT and keepalive: adopted silently, it was left classifying us
       as PC/Flexnet until our next keepalive. Close the old session
       (withdrawing its routes) so the caller starts a fresh one. */
    if (flex_port_link_find(new_link->LINKCALL, bpq_port))
    {
        for (int i = 0; i < g_flex_max_sessions; i++)
        {
            struct FLEXNET_SESSION * old = &FlexNetSessions[i];
            if (!old->active || old->port != bpq_port || !old->LINK) continue;
            if (!flex_l2_same_call(old->peer_callsign, new_link->LINKCALL))
                continue;
            FlexNet_Info("FlexNet: port %d: new link from a FLEXNETLINK "
                         "neighbour - fresh session", bpq_port);
            FlexNet_CloseSession(old->LINK);
        }
        return FALSE;
    }

    char new_call_str[12];
    flex_normalize_callsign(new_link->LINKCALL, new_call_str,
                            sizeof(new_call_str));
    if (new_call_str[0] == 0) return FALSE;

    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (!sess->active) continue;
        if (sess->port != bpq_port) continue;
        if (sess->peer_callsign[0] == 0) continue;
        /* v2.1.26 — do NOT skip when sess->LINK == new_link. BPQ's
           CLEAROUTLINK zeroes the LINKTABLE entry in place but does not
           free the memory slot, so the next SABM often re-allocates the
           SAME slot (same pointer). Our session is the right one to
           adopt — the migrate code below is a no-op in the same-pointer
           case (FlexNetLink toggles FALSE→TRUE; peer_callsign overwrite
           is harmless) — and skipping it forced new-slot path + fresh
           INIT, which is exactly the cost-ring reseed we're fixing. */

        char existing_str[12];
        flex_normalize_callsign(sess->peer_callsign, existing_str,
                                sizeof(existing_str));
        if (existing_str[0] == 0) continue;
        if (strcmp(existing_str, new_call_str) != 0) continue;

        /* Match. Migrate the session to the new LINK pointer without
           re-INITing. Demote the old LINK's FlexNetLink flag only if
           it's a different LINKTABLE entry — otherwise we'd clobber
           the flag the SABM-accept caller just set. */
        if (sess->LINK && sess->LINK != new_link)
            sess->LINK->FlexNetLink = FALSE;
        BOOL same_slot = (sess->LINK == new_link);
        sess->LINK = new_link;
        new_link->FlexNetLink = TRUE;
        g_reap_bad_since[sess - FlexNetSessions] = 0;
        memcpy(sess->peer_callsign, new_link->LINKCALL, 7);

        FlexNet_Info("FlexNet: adopted existing session slot %d for %s "
                      "on port %d (PCF L2-cycle continuation, %s, no fresh INIT)",
                      i, new_call_str, bpq_port,
                      same_slot ? "BPQ reused LINKTABLE slot"
                                : "new LINKTABLE slot");
        return TRUE;
    }

    return FALSE;
}

/* ── Local Calls at L2 (v2.3) ────────────────────────────────────────── */
/*
 * Our type-7 answer for a local call is [asker, us, LOCAL] — the same
 * one-hop-beyond shape as a direct peer — so the asker's SABM arrives as
 * `user>LOCAL via MYCALL`, with us as the last unrepeated digi. Stock
 * L2Code would repeat that back out. FlexNet_IsLocalCall() lets it mark
 * our H-bit and fall through to the APPLICATION matching instead.
 *
 * The replies then need `via MYCALL*`: BPQ reverses a received digi list
 * with every H-bit cleared (L2SWAPADDRESSES, SETUPNEWL2SESSION), which
 * would send `LOCAL>user via MYCALL` unrepeated — a frame the asker
 * reads as still owed to us. The outbound connect already keeps MYCALL
 * with its H-bit set in LINK->DIGIS (Cmd.c, v2.1.8), and PC/Flexnet
 * forwarding captures show a repeated digi on every reply, so that is
 * the wire image this restores.
 */
/* B-6 — is `call` ("CALL" or "CALL-n") one of the SSIDs our own record
 * advertises, other than the node call itself? Peers reach those exactly
 * as they reach a local call: `user>CALL-n via ... MYCALL`, with us as the
 * last unrepeated digi. v2.6.0 repeated such a frame instead of
 * delivering it: on 2026-10-11 `C IR2UFV-8` (the BBS) from IW2OHX-4 came
 * in as `IW7EAS-2>IR2UFV-8 via IW2OHX-4* IW2OHX-12* IR2UFV`, was declined
 * by L2 forwarding, digipeated, and sent to IW2OHX-14 for want of an AXUDP
 * mapping for IR2UFV-8 - link failure, 3 of 3. It had been hidden while
 * peers held IR2UFV as 0-0 and fell back to NET/ROM (QA B-3/B-6). The node
 * call itself is left to the stock path. */
static BOOL flex_call_in_own_range(const char * call, const char * own_base,
                                   int my_ssid, int own_lo, int own_hi)
{
    if (!call || !call[0] || !own_base || !own_base[0]) return FALSE;
    char base[20] = {0};
    int  ssid = 0;
    strncpy(base, call, sizeof(base) - 1);
    char * dash = strchr(base, '-');
    if (dash)
    {
        ssid = atoi(dash + 1);
        *dash = '\0';
    }
    if (strcasecmp(base, own_base) != 0) return FALSE;
    if (ssid == my_ssid) return FALSE;
    return ssid >= own_lo && ssid <= own_hi;
}

BOOL FlexNet_IsLocalCall(unsigned char * axcall)
{
    if (!axcall) return FALSE;
    char call[20] = {0};
    flex_normalize_callsign(axcall, call, sizeof(call));

    if (FlexNetLocalCount > 0)
    {
        int i = flex_local_find(call);
        /* An external station is forwarded, not delivered here. */
        if (i >= 0)
            return FlexNetLocalCalls[i].ext_port == 0;
    }

    char own[20] = {0};
    int  my_ssid = 0, lo = 0, hi = 0;
    flex_own_base_call(own, sizeof(own), &my_ssid);
    flex_own_ssid_range(my_ssid, &lo, &hi);
    return flex_call_in_own_range(call, own, my_ssid, lo, hi);
}

/* `digi` is the first entry of an outgoing digi list (nearest us), `ourcall`
   the frame's source. Sets the H-bit whenever that first digi is our node
   call: we are the one transmitting, so MYCALL has been repeated, and an
   unrepeated MYCALL in first position is a frame no neighbour will take.
   v2.11.2 (QA B-1, 2026-11-21): up to v2.11.1 this was limited to local
   calls. A node user's FlexNet connect goes out `USER>DEST via MYCALL*
   NBR`; its I frames keep the mark (LINK->DIGIS), but a reply built from
   a received frame (UA to DISC, DM, FRMR via L2SWAPADDRESSES) went out
   `USER>DEST via MYCALL NBR`, was not relayed, and the far end retried
   its DISC N2 times. Frames sent as MYCALL itself are left as built. */
void FlexNet_MarkLocalDigi(unsigned char * ourcall, unsigned char * digi)
{
    if (!ourcall || !digi || !digi[0]) return;
    if (!CompareCalls(digi, (UCHAR *)MYCALL)) return;
    if (CompareCalls(ourcall, (UCHAR *)MYCALL)) return;
    digi[6] |= 0x80;
}

/* ── v2.10 range relay ──────────────────────────────────────────────── */
/*
 * A peer that holds our range record addresses an SSID inside it as one of
 * ours: observed on the live network 2026-11-03, (X)Net sends
 * `USER -> NODEA-5 via PEER*` straight to us, no path query and no digi
 * slot for us. For a COVERED external there is nothing here to answer it,
 * so we relay. Going out, the station's leg carries ONE digi, NODECALL,
 * repeated: `USER -> NODEA-5 via NODEA*`. The originator's chain (PEER*, ...)
 * is kept in the circuit, not sent: a plain AX.25 application host sees the
 * simplest shape there is, an L2 connect from one neighbour. Coming back the
 * station answers `NODEA-5 -> USER via NODEA`; we take our entry out, put the
 * kept chain back reversed, and send on the port the circuit arrived on, so
 * the peer sees the reply it expects, `NODEA-5 -> USER via PEER`.
 * A circuit is (user, covered call); only a reply whose single digi is us,
 * on a circuit we opened, is rewritten — when the originator put us in the
 * chain it gets the plain digipeat back, as for any external.
 * v2.10.0-rc2: the single-digi leg. rc1 appended us to the full chain; a
 * stock BPQ32 application host crashed (c0000005 in bpq32.dll 6.0.25.38)
 * minutes after accepting such two-digi relayed connects on an AXUDP port.
 */
#define FLEX_RELAY_MAX       32
#define FLEX_RELAY_IDLE_S    1800

struct FLEX_RELAY_CIRCUIT
{
    UCHAR  user[7];
    UCHAR  covered[7];
    int    in_port;
    time_t last_used;
    int    n_saved;                              /* originator's chain, */
    UCHAR  saved[FLEXNET_L2_MAX_DIGIS][7];       /* forward order       */
};

static struct FLEX_RELAY_CIRCUIT g_relay[FLEX_RELAY_MAX];

static struct FLEX_RELAY_CIRCUIT * flex_relay_find(const UCHAR * user,
                                                   const UCHAR * covered,
                                                   BOOL create)
{
    time_t now = time(NULL);
    struct FLEX_RELAY_CIRCUIT * free_slot = NULL;
    struct FLEX_RELAY_CIRCUIT * oldest = &g_relay[0];
    for (int i = 0; i < FLEX_RELAY_MAX; i++)
    {
        struct FLEX_RELAY_CIRCUIT * c = &g_relay[i];
        BOOL live = c->in_port && now - c->last_used < FLEX_RELAY_IDLE_S;
        if (live && flex_l2_same_call(c->user, user) &&
            flex_l2_same_call(c->covered, covered))
            return c;
        if (!live && !free_slot) free_slot = c;
        if (c->last_used < oldest->last_used) oldest = c;
    }
    if (!create) return NULL;
    struct FLEX_RELAY_CIRCUIT * c = free_slot ? free_slot : oldest;
    memset(c, 0, sizeof(*c));
    memcpy(c->user, user, 7);
    memcpy(c->covered, covered, 7);
    return c;
}

static int flex_relay_live(void)
{
    time_t now = time(NULL);
    int n = 0;
    for (int i = 0; i < FLEX_RELAY_MAX; i++)
        if (g_relay[i].in_port &&
            now - g_relay[i].last_used < FLEX_RELAY_IDLE_S)
            n++;
    return n;
}

/* Port of the COVERED external `ax`, 0 when it is not one. */
static int flex_relay_covered_port(const UCHAR * ax)
{
    char call[20] = {0};
    flex_normalize_callsign(ax, call, sizeof(call));
    int i = flex_local_find(call);
    if (i < 0 || FlexNetLocalCalls[i].state != FLEX_LOCAL_COVERED) return 0;
    return FlexNetLocalCalls[i].ext_port;
}

static void flex_relay_send(MESSAGE * Buffer, int port)
{
    struct PORTCONTROL * dst = GetPortTableEntryFromPortNum(port);
    if (!dst)
    {
        ReleaseBuffer(Buffer);
        return;
    }
    Buffer->PORT = (UCHAR)port;
    PUT_ON_PORT_Q(dst, Buffer);
}

/* Forward half. Called once every digi has been actioned. Returns TRUE
   when the frame was taken (sent or released). */
BOOL FlexNet_RangeRelayOut(struct PORTCONTROL * PORT, MESSAGE * Buffer)
{
    if (!PORT || !Buffer) return FALSE;
    int ext = flex_relay_covered_port(Buffer->DEST);
    /* The external's port may be the arrival port too (one AXUDP port for
       every peer); the MYCALL-in-chain test below is the loop guard. */
    if (!ext || PORT->DIGIFLAG == 0) return FALSE;

    char dest_s[20] = {0}, user_s[20] = {0};
    flex_normalize_callsign(Buffer->DEST, dest_s, sizeof(dest_s));
    flex_normalize_callsign(Buffer->ORIGIN, user_s, sizeof(user_s));

    int n = flex_l2_digi_count(Buffer);
    if (n > FLEXNET_L2_MAX_DIGIS ||
        flex_l2_call_in_chain(Buffer, (UCHAR *)MYCALL))
    {
        g_relay_drop++;
        FlexNet_Log("RANGE-RELAY-DROP: %s->%s already via us or chain too long",
                    user_s, dest_s);
        ReleaseBuffer(Buffer);
        return TRUE;
    }

    struct FLEX_RELAY_CIRCUIT * c = flex_relay_find(Buffer->ORIGIN,
                                                    Buffer->DEST, TRUE);
    UCHAR * base = (UCHAR *)Buffer->DEST;
    c->n_saved = n;
    for (int i = 0; i < n; i++)
        memcpy(c->saved[i], base + 14 + 7 * i, 7);
    while (flex_l2_digi_count(Buffer) > 0)
        if (!flex_l2_remove_digi(Buffer, base + 14))
            break;

    if (flex_l2_digi_count(Buffer) != 0 ||
        !flex_l2_append_digi(Buffer, (UCHAR *)MYCALL))
    {
        g_relay_drop++;
        FlexNet_Log("RANGE-RELAY-DROP: %s->%s cannot rewrite the chain",
                    user_s, dest_s);
        c->in_port = 0;
        ReleaseBuffer(Buffer);
        return TRUE;
    }
    UCHAR * last = flex_l2_addr_last(Buffer);
    if (last) last[6] |= 0x80;

    c->in_port   = PORT->PORTNUMBER;
    c->last_used = time(NULL);

    g_relay_out++;
    FlexNet_Log("RANGE-RELAY-OUT: %s->%s port %d -> %d (kept %d digi%s)",
                user_s, dest_s, PORT->PORTNUMBER, ext, n, n == 1 ? "" : "s");
    flex_relay_send(Buffer, ext);
    return TRUE;
}

/* Return half. `ourdigi` is our own entry, the frame's next unrepeated
   digi. Returns TRUE when the frame was taken. */
BOOL FlexNet_RangeRelayBack(struct PORTCONTROL * PORT, MESSAGE * Buffer,
                            UCHAR * ourdigi)
{
    if (!PORT || !Buffer || !ourdigi) return FALSE;
    int ext = flex_relay_covered_port(Buffer->ORIGIN);
    if (!ext || ext != PORT->PORTNUMBER) return FALSE;

    /* Only the shape our leg produces: we are the one and only digi. */
    if ((UCHAR *)ourdigi != (UCHAR *)Buffer->DEST + 14 ||
        flex_l2_digi_count(Buffer) != 1)
        return FALSE;

    struct FLEX_RELAY_CIRCUIT * c = flex_relay_find(Buffer->DEST,
                                                    Buffer->ORIGIN, FALSE);
    if (!c) return FALSE;

    if (!flex_l2_remove_digi(Buffer, ourdigi))
    {
        g_relay_drop++;
        ReleaseBuffer(Buffer);
        return TRUE;
    }
    /* The originator's chain, reversed and unrepeated: the reply path. */
    for (int i = c->n_saved - 1; i >= 0; i--)
        if (!flex_l2_append_digi(Buffer, c->saved[i]))
        {
            g_relay_drop++;
            ReleaseBuffer(Buffer);
            return TRUE;
        }
    c->last_used = time(NULL);

    char dest_s[20] = {0}, user_s[20] = {0};
    flex_normalize_callsign(Buffer->ORIGIN, dest_s, sizeof(dest_s));
    flex_normalize_callsign(Buffer->DEST, user_s, sizeof(user_s));
    g_relay_back++;
    FlexNet_Log("RANGE-RELAY-BACK: %s->%s port %d -> %d", dest_s, user_s,
                PORT->PORTNUMBER, c->in_port);
    flex_relay_send(Buffer, c->in_port);
    return TRUE;
}

/* ── Incoming Connection Check ──────────────────────────────────────── */
/*
 * Called from L2Code.c NOTFORUS path when a SABM doesn't match any
 * configured callsign. Accepts the connection if addressed to MYCALL.
 * This handles the case where the port has PORTL3FLAG set (L3-only),
 * which skips the normal MYCALL check at line 426.
 */

BOOL FlexNet_CheckIncoming(PPORTCONTROL PORT, unsigned char * dest)
{
    /* Accept any SABM addressed to our node callsign */
    if (memcmp(dest, MYCALL, 7) != 0)
        return FALSE;

    char caller[20] = {0};
    ConvFromAX25(dest, caller);
    { int sl = strlen(caller); while (sl > 0 && caller[sl-1] == ' ') caller[--sl] = '\0'; }
    if (FLEXNET_DEBUG)
        FlexNet_Info("FlexNet: accepting incoming L2 to %s on port %d",
                  caller, PORT->PORTNUMBER);
    return TRUE;
}

/* ── Outgoing Connection Route Lookup ───────────────────────────────── */
/*
 * Called from Cmd.c connect handler when no NET/ROM route is found.
 * Searches FlexNet destination table for the callsign. Returns the
 * port number of the FlexNet session that can reach it, or 0 if
 * not found.
 */

int FlexNet_FindRoute(unsigned char * axcall)
{
    /* Decode the target callsign from AX.25 format */
    char target[20] = {0};
    ConvFromAX25(axcall, target);
    { int sl = strlen(target); while (sl > 0 && target[sl-1] == ' ') target[--sl] = '\0'; }

    /* Parse callsign and SSID */
    char target_base[FLEXNET_MAX_CALLSIGN] = {0};
    int target_ssid = -1;
    strncpy(target_base, target, FLEXNET_MAX_CALLSIGN - 1);
    char * dash = strchr(target_base, '-');
    if (dash)
    {
        target_ssid = atoi(dash + 1);
        *dash = '\0';
    }

    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: FindRoute called for '%s' base='%s' "
                  "ssid=%d (table has %d entries)",
                  target, target_base, target_ssid, FlexNetDestCount);

    /* v2.6 — a FLEXNETEXTERNAL station is connected directly on its port;
       GetNeighborCall then names the station itself, which makes Cmd.c
       send the single-digi "via MYCALL*" connect it uses for a neighbour. */
    g_findroute_last_ext = -1;
    int ext_port = flex_external_port(target);
    if (ext_port)
    {
        g_findroute_last_ext = flex_local_find(target);
        g_findroute_last_dest = -1;
        if (FLEXNET_DEBUG)
            FlexNet_Info("FlexNet: routing C %s to external station on port %d",
                     target, ext_port);
        return ext_port;
    }

    /* B-4 — cheapest covering row, see flex_find_dest_for_target(). */
    int best = flex_find_dest_for_target(target);

    if (best >= 0)
    {
        struct FLEXNET_DEST_ENTRY * e = &FlexNetDests[best];
        /* Cache the chosen dest so FlexNet_GetNeighborCall can pick the
           right session even when multiple FlexNet neighbours share the
           same BPQ port. The caller (Cmd.c) invokes FindRoute then
           GetNeighborCall back-to-back, so the cache is single-shot. */
        g_findroute_last_dest = best;
        /* v2.11.1 — one line per user connect flooded the console
           (user report); the route chosen is visible in D anyway. */
        if (FLEXNET_DEBUG)
            FlexNet_Info("FlexNet: routing C %s via FlexNet port %d "
                      "(RTT=%d, via session %d)",
                      target, e->port, e->rtt, e->via_session_idx);
        return e->port;
    }

    if (FLEXNET_DEBUG) FlexNet_Info("FlexNet: FindRoute — '%s' not found in dest table",
                  target_base);
    g_findroute_last_dest = -1;
    return 0;  /* not a FlexNet destination */
}

/* Cost from here of the FlexNet route a connect to axcall would take,
 * without touching FlexNet_FindRoute's single-shot cache.
 *
 * @param axcall the target, AX.25 format
 * @return cost in 100 ms units, 1 for a FLEXNETEXTERNAL station (heard
 *         directly), -1 when FlexNet has no route
 */
int FlexNet_RouteCost(unsigned char * axcall)
{
    char target[20] = {0};
    ConvFromAX25(axcall, (unsigned char *)target);
    {
        int sl = (int)strlen(target);
        while (sl > 0 && target[sl - 1] == ' ') target[--sl] = '\0';
    }
    if (target[0] == '\0')
        return -1;
    if (flex_external_port(target))
        return 1;
    int best = flex_find_dest_for_target(target);
    if (best < 0)
        return -1;
    int c = flex_dest_shown_cost(&FlexNetDests[best]);
    return c < FLEXNET_RTT_INFINITY ? c : -1;
}

/* ── Node registry: snapshot, worker thread, schedule (v2.14) ───────── */

extern char LOCATOR[];
extern char MYALIASLOPPED[10];
SOCKET OpenHTTPSock(char * Host);

/* Hand-over between FlexNet_Timer and the worker. The timer fills host and
   body and sets busy before starting the thread; neither changes until the
   worker publishes its result under the node Semaphore and sets done. */
static struct
{
    volatile BOOL busy;
    volatile BOOL done;
    char host[FLEX_REG_HOST_MAX + 1];
    char body[FLEX_REG_BODY_MAX];
    int  status;
    char latest[16];
    char err[48];
} g_reg;

static time_t g_reg_next;
static time_t g_reg_latest_said;

/* The report, taken on the main thread: the tables are not locked for
   the worker. */
static void flex_registry_snapshot(struct FlexRegReport * r)
{
    memset(r, 0, sizeof(*r));

    char nc[20] = {0};
    snprintf(nc, sizeof(nc), "%.10s", (const char *)MYNODECALL);
    for (int i = 0; nc[i]; i++)
        if (nc[i] == ' ') { nc[i] = '\0'; break; }
    snprintf(r->callsign, sizeof(r->callsign), "%.11s", nc);
    snprintf(r->alias, sizeof(r->alias), "%s", MYALIASLOPPED);
    {
        size_t n = strlen(r->alias);
        while (n > 0 && r->alias[n - 1] == ' ') r->alias[--n] = '\0';
    }
    snprintf(r->flexnet_version, sizeof(r->flexnet_version), "%s",
             FLEXNET_VERSION_STR[0] == 'v' ? FLEXNET_VERSION_STR + 1
                                           : FLEXNET_VERSION_STR);
    snprintf(r->linbpq_version, sizeof(r->linbpq_version), "%s", VersionString);
#ifdef WIN32
    r->os = "windows";
#else
    r->os = "linux";
#endif
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        const struct FLEXNET_SESSION * s = &FlexNetSessions[i];
        if (!s->active || !flex_l2_connected(s->LINK)) continue;
        if (flex_flink_is_kiss(s->port)) r->links_kiss++;
        else r->links_axudp++;
    }
    r->transit   = g_flexnet_transit_enabled;
    r->l2transit = g_flexnet_l2_transit_enabled;
    r->crossport = g_flexnet_crossport_enabled;
    for (int i = 0; i < FlexNetDestCount; i++)
        if (FlexNetDests[i].rtt < FLEXNET_RTT_INFINITY) r->destinations++;
    flex_registry_locator(LOCATOR, r->locator, sizeof(r->locator));
    snprintf(r->info, sizeof(r->info), "%s", g_flexnet_register_info);
}

static void flex_registry_publish(int status, const char * latest,
                                  const char * err)
{
    GetSemaphore(&Semaphore, 61);
    g_reg.status = status;
    snprintf(g_reg.latest, sizeof(g_reg.latest), "%s", latest);
    snprintf(g_reg.err, sizeof(g_reg.err), "%s", err);
    g_reg.done = TRUE;
    FreeSemaphore(&Semaphore);
}

static void flex_registry_thread(void * arg)
{
    (void)arg;  /* _beginthread signature; everything is in g_reg */
    char header[320];
    char reply[FLEX_REG_REPLY_MAX];
    char latest[16];
    int  rlen = 0;

    SOCKET sock = OpenHTTPSock(g_reg.host);
    if (sock == 0 || sock == INVALID_SOCKET)
    {
        flex_registry_publish(-1, "", "no connection");
        return;
    }

#ifdef WIN32
    DWORD tmo = 15000;
#else
    struct timeval tmo = { 15, 0 };
#endif
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof(tmo));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof(tmo));

    int blen = (int)strlen(g_reg.body);
    int hlen = snprintf(header, sizeof(header),
        "POST " FLEX_REG_PATH " HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %d\r\n"
        "User-Agent: linbpq-flexnet/%s\r\n"
        "Connection: close\r\n\r\n",
        g_reg.host, blen, FLEXNET_VERSION_STR);

    if (hlen <= 0 || hlen >= (int)sizeof(header) ||
        send(sock, header, hlen, 0) != hlen ||
        send(sock, g_reg.body, blen, 0) != blen)
    {
        closesocket(sock);
        flex_registry_publish(-1, "", "send failed");
        return;
    }

    for (;;)
    {
        int got = recv(sock, reply + rlen, (int)sizeof(reply) - 1 - rlen, 0);
        if (got <= 0) break;
        rlen += got;
        if (rlen >= (int)sizeof(reply) - 1) break;
    }
    closesocket(sock);
    reply[rlen] = '\0';

    int status = flex_registry_parse_reply(reply, latest, sizeof(latest));
    if (status < 0)
        flex_registry_publish(-1, "", rlen ? "not an HTTP reply" : "no reply");
    else
        flex_registry_publish(status, latest, "");
}

/* Called from FlexNet_Timer. Collects the worker's result, and starts the
   next report when one is due. One console line per failed report and at
   most one "available" line a day; nothing on success. */
static void flex_registry_poll(time_t now)
{
    if (g_reg.done)
    {
        if (g_reg.status == 200)
        {
            FlexNet_Log("REGISTRY: report to %s accepted latest=%s",
                        g_reg.host, g_reg.latest);
            if (g_reg.latest[0] &&
                flex_version_cmp(g_reg.latest, FLEXNET_VERSION_STR) > 0 &&
                now - g_reg_latest_said >= FLEX_REG_PERIOD)
            {
                Consoleprintf("linbpq-flexnet %s is available (this node runs %s)",
                              g_reg.latest, FLEXNET_VERSION_STR);
                g_reg_latest_said = now;
            }
        }
        else if (g_reg.status == 429)
            FlexNet_Log("REGISTRY: %s says too many reports (429)", g_reg.host);
        else
        {
            if (g_reg.status > 0)
                Consoleprintf("FlexNet registry: report to %s failed: HTTP %d",
                              g_reg.host, g_reg.status);
            else
                Consoleprintf("FlexNet registry: report to %s failed: %s",
                              g_reg.host, g_reg.err);
            if (g_reg_next - now > FLEX_REG_RETRY)
                g_reg_next = now + FLEX_REG_RETRY;
        }
        g_reg.done = FALSE;
        g_reg.busy = FALSE;
    }

    if (!g_flexnet_register || g_reg.busy)
        return;
    if (g_reg_next == 0)
    {
        g_reg_next = now + FLEX_REG_FIRST_DELAY;
        return;
    }
    if (now < g_reg_next)
        return;

    /* Offset from the node call, not rand(): unseeded, rand() would give
       every node restarted together the same "random" hour. */
    unsigned int h = (unsigned int)now;
    for (const UCHAR * c = MYNODECALL; *c && *c != ' '; c++)
        h = h * 31u + *c;
    g_reg_next = now + FLEX_REG_PERIOD + (time_t)(h % FLEX_REG_JITTER);

    struct FlexRegReport r;
    flex_registry_snapshot(&r);
    if (flex_registry_json(&r, g_reg.body, sizeof(g_reg.body)) < 0)
    {
        Consoleprintf("FlexNet registry: report too long - not sent");
        return;
    }
    snprintf(g_reg.host, sizeof(g_reg.host), "%s", g_flexnet_register_host);
    g_reg.busy = TRUE;
    _beginthread(flex_registry_thread, 0, NULL);
}

/* ── Get FlexNet Neighbor AX.25 Callsign ────────────────────────────── */
/*
 * Returns the AX.25-encoded callsign (7 bytes) of the FlexNet neighbour
 * that owns the most-recent successful FlexNet_FindRoute. Falls back to
 * the first active session on `port` if no recent FindRoute is on
 * record (e.g. caller used the routing table directly).
 */

BOOL FlexNet_GetNeighborCall(int port, unsigned char * axcall_out)
{
    if (g_findroute_last_ext >= 0 && g_findroute_last_ext < FlexNetLocalCount)
    {
        char call[16];
        flex_local_format(g_findroute_last_ext, call, sizeof(call));
        g_findroute_last_ext = -1;                       /* consume */
        if (ConvToAX25((unsigned char *)call, axcall_out)) return TRUE;
    }

    /* Preferred path: use the session chosen by the last FindRoute */
    if (g_findroute_last_dest >= 0 &&
        g_findroute_last_dest < FlexNetDestCount)
    {
        struct FLEXNET_DEST_ENTRY * e =
            &FlexNetDests[g_findroute_last_dest];
        int vidx = e->via_session_idx;
        if (vidx >= 0 && vidx < g_flex_max_sessions &&
            FlexNetSessions[vidx].active &&
            FlexNetSessions[vidx].LINK &&
            FlexNetSessions[vidx].port == port)
        {
            memcpy(axcall_out,
                   FlexNetSessions[vidx].LINK->LINKCALL, 7);
            g_findroute_last_dest = -1;  /* consume */
            return TRUE;
        }
    }
    /* Fallback: first active session on this port */
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        struct FLEXNET_SESSION * sess = &FlexNetSessions[i];
        if (sess->active && sess->port == port && sess->LINK)
        {
            memcpy(axcall_out, sess->LINK->LINKCALL, 7);
            return TRUE;
        }
    }
    return FALSE;
}

/* ── FLSTAT command (v2.11) ──────────────────────────────────────────── */

static void flex_stat_when(time_t t, char * buf, size_t buflen)
{
    struct tm * tmv = t ? localtime(&t) : NULL;
    if (!tmv || strftime(buf, buflen, "%d %H:%M:%S", tmv) == 0)
        snprintf(buf, buflen, "-");
}

static char * flex_stat_gauge_row(TRANSPORTENTRY * Session, char * Bufferptr,
                                  const char * name,
                                  const struct FLEX_STAT_GAUGE * g, int limit)
{
    char when[16];
    flex_stat_when(g->seen ? g->max_at : 0, when, sizeof(when));
    if (g->seen)
        return Cmdprintf(Session, Bufferptr,
            "%-16s %5d %5d %5d  %-11s  %5d\r",
            name, g->now, g->min, g->max, when, limit);
    return Cmdprintf(Session, Bufferptr,
        "%-16s %5d %5s %5s  %-11s  %5d\r", name, g->now, "-", "-", when, limit);
}

/* FLSTAT: what the node has carried since start, how close it runs to its
 * table limits, and how often each neighbour's FlexNet session came and
 * went — (X)Net's `Stat` for this node's FlexNet side. */
void FlexNet_CmdStat(TRANSPORTENTRY * Session, char * Bufferptr,
                     char * CmdTail, struct CMDX * CMD)
{
    (void)CmdTail;  /* no arguments */
    (void)CMD;
    time_t now = time(NULL);
    flex_stat_sample(now);

    char since[16], up[24];
    flex_stat_when(g_stat_since, since, sizeof(since));
    flex_format_uptime(g_stat_since ? now - g_stat_since : 0, up, sizeof(up));
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "FlexNet statistics since %s (%s)\r", since, up);
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "                   now   min   max  max at       limit\r");
    Bufferptr = flex_stat_gauge_row(Session, Bufferptr, "Destinations",
                                    &g_stat_dests, g_flex_max_dests);
    Bufferptr = flex_stat_gauge_row(Session, Bufferptr, "FlexNet links",
                                    &g_stat_links, g_flex_max_sessions);
    Bufferptr = flex_stat_gauge_row(Session, Bufferptr, "Transit circuits",
                                    &g_stat_circuits, g_flex_max_circuits);

    int learned_max = 0, adv_max = 0;
    char learned_who[20] = "-";
    for (int i = 0; i < g_flex_max_sessions; i++)
    {
        if (!FlexNetSessions[i].active) continue;
        if (FlexNetLearned[i].count > learned_max)
        {
            learned_max = FlexNetLearned[i].count;
            flex_sess_peer_call(&FlexNetSessions[i], learned_who,
                                sizeof(learned_who));
        }
        if (FlexNetAdvertised[i].count > adv_max)
            adv_max = FlexNetAdvertised[i].count;
    }
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "Tables: destination rows %d/%d, learned %d/%d (%s), "
        "advertised %d/%d, local calls %d/%d\r",
        FlexNetDestCount, g_flex_max_dests,
        learned_max, g_flex_max_routes, learned_who,
        adv_max, g_flex_max_routes,
        FlexNetLocalCount, FLEXNET_MAX_LOCAL_CALLS);
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "Sessions: started=%lu closed=%lu reaped=%lu\r",
        g_sess_started, g_sess_closed, g_sess_reaped);

    BOOL sysop = (Session->Secure_Session ||
                  Session->PASSWORD == 0xFFFF ||
                  (Session->L4CIRCUITTYPE & BPQHOST)) ? TRUE : FALSE;
    int rows = 0;
    for (int i = 0; i < FLEX_STAT_NBRS; i++)
    {
        const struct FLEX_STAT_NBR * r = &g_stat_nbrs[i];
        if (!r->call[0]) continue;
        if (!sysop)
        {
            BOOL hidden = FALSE;
            for (int s = 0; s < g_flex_max_sessions; s++)
            {
                char pc[20] = {0};
                if (!FlexNetSessions[s].active) continue;
                flex_sess_peer_call(&FlexNetSessions[s], pc, sizeof(pc));
                if (strcasecmp(pc, r->call) == 0 &&
                    (flex_sess_link_opts(s) & FLEX_LOPT_HIDDEN))
                    hidden = TRUE;
            }
            if (hidden) continue;
        }
        if (!rows++)
            Bufferptr = Cmdprintf(Session, Bufferptr,
                "\rNeighbour      Ups  Downs  State  Last up      Last down\r");
        char lu[16], ld[16];
        flex_stat_when(r->last_up, lu, sizeof(lu));
        flex_stat_when(r->last_down, ld, sizeof(ld));
        Bufferptr = Cmdprintf(Session, Bufferptr,
            "%-12s %5lu  %5lu  %-5s  %-11s  %s\r",
            r->call, r->ups, r->downs, r->up ? "up" : "down", lu, ld);
    }

    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* ── FLOG command (v2.11, sysop) ─────────────────────────────────────── */

#define FLEX_RLOG_DEFAULT 20

/* FLOG [n] [call]: the newest n route events (default 20), oldest first
 * so it reads as a timeline, optionally only those naming `call` as the
 * destination or neighbour. Sysop-only by its place in Cmd.c. */
void FlexNet_CmdLog(TRANSPORTENTRY * Session, char * Bufferptr,
                    char * CmdTail, struct CMDX * CMD)
{
    (void)CMD;
    int  want = FLEX_RLOG_DEFAULT;
    char filt[12] = {0};

    while (CmdTail && *CmdTail && *CmdTail != '\r' && *CmdTail != '\n')
    {
        while (*CmdTail == ' ') CmdTail++;
        char tok[sizeof(filt)] = {0};
        int  ti = 0;
        while (*CmdTail && *CmdTail != ' ' && *CmdTail != '\r' &&
               *CmdTail != '\n' && ti < (int)sizeof(tok) - 1)
            tok[ti++] = (char)toupper((unsigned char)*CmdTail++);
        while (*CmdTail && *CmdTail != ' ' && *CmdTail != '\r' &&
               *CmdTail != '\n')
            CmdTail++;
        if (!ti) continue;
        if (isdigit((unsigned char)tok[0]))
        {
            int v = atoi(tok);
            want = v < 1 ? 1 : (v > FLEX_RLOG_SIZE ? FLEX_RLOG_SIZE : v);
        }
        else
            snprintf(filt, sizeof(filt), "%s", tok);
    }

    /* Newest-first walk to pick the events, printed oldest-first. */
    unsigned long pick[FLEX_RLOG_SIZE];
    int n = 0;
    for (unsigned long k = 0; n < want; k++)
    {
        const struct FLEX_ROUTE_EVENT * e = flex_rlog_nth(&g_rlog, k);
        if (!e) break;
        if (flex_rlog_match(e, filt)) pick[n++] = k;
    }

    unsigned long kept = g_rlog.total < FLEX_RLOG_SIZE ? g_rlog.total
                                                      : FLEX_RLOG_SIZE;
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "FlexNet route events: %lu since start, last %lu kept%s%s\r",
        g_rlog.total, kept, filt[0] ? ", matching " : "", filt);
    if (!n)
        Bufferptr = Cmdprintf(Session, Bufferptr, "(none)\r");
    for (int i = n - 1; i >= 0; i--)
    {
        const struct FLEX_ROUTE_EVENT * e = flex_rlog_nth(&g_rlog, pick[i]);
        char when[16], line[96];
        flex_stat_when(e->t, when, sizeof(when));
        flex_rlog_line(e, line, sizeof(line));
        Bufferptr = Cmdprintf(Session, Bufferptr, "%s  %s\r", when, line);
    }
    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* ── Local destinations, LOCALS command, direct APPLICATION connects
      (v2.11.3) ───────────────────────────────────────────────────────── */

BOOL CompareAliases(UCHAR * c1, UCHAR * c2);

/* How FlexNet reaches local call `call`: "range" when our own record
   carries it (NODECALL's base, an SSID of the range other than the node's
   own), "advertised" when it has a record of its own, "-" when FlexNet
   does not reach it. `local_state` is its FlexNetLocalCalls[] state, -1
   when it is not listed there. The range is checked first: an
   APPLICATION on NODECALL's base is never listed as advertised, the range
   record is what carries it. */
static const char * flex_local_reach(const char * call, int local_state,
                                     const char * mybase, int my_ssid,
                                     int own_lo, int own_hi)
{
    char base[FLEXNET_LOCAL_BASE_MAX + 1];
    int  ssid = 0;
    if (!call || flex_split_call(call, base, sizeof(base), &ssid) < 0)
        return "-";
    if (mybase && strcasecmp(base, mybase) == 0 && ssid != my_ssid &&
        ssid >= own_lo && ssid <= own_hi)
        return "range";
    if (local_state == FLEX_LOCAL_BOUND)   return "advertised";
    if (local_state == FLEX_LOCAL_COVERED) return "range";
    return "-";
}

/* The FlexNetLocalCalls[] state of `call` whatever it is, -1 if absent.
   flex_local_find() only sees advertised entries. */
static int flex_local_state_of(const char * call)
{
    char base[FLEXNET_LOCAL_BASE_MAX + 1];
    int  ssid = 0;
    if (!call || flex_split_call(call, base, sizeof(base), &ssid) < 0)
        return -1;
    for (int i = 0; i < FlexNetLocalCount; i++)
        if (FlexNetLocalCalls[i].ssid == ssid &&
            strcmp(FlexNetLocalCalls[i].base, base) == 0)
            return FlexNetLocalCalls[i].state;
    return -1;
}

/* Trim a space-padded BPQ text field into `out`. */
static void flex_trim_field(const char * in, size_t inlen, char * out,
                            size_t outlen)
{
    size_t n = 0;
    while (n < inlen && n + 1 < outlen && in[n] && in[n] != ' ')
    {
        out[n] = in[n];
        n++;
    }
    out[n] = '\0';
}

/* One APPLICATION that answers a call of its own, as LOCALS and FL show it. */
struct FLEX_LOCAL_APP
{
    char call[FLEXNET_MAX_CALLSIGN];
    char alias[8];      /* NET/ROM alias, "" if none */
    char cmd[14];       /* the node command that reaches it */
    int  qual;          /* APPLQUAL: > 0 = in our NODES broadcast */
    int  num;           /* APPLICATION number, 1-based */
};

/* Every APPLICATION with a call of its own, in APPLICATION order. */
static int flex_local_apps(struct FLEX_LOCAL_APP * out, int max)
{
    int n = 0;
    for (int i = 0; i < NumberofAppls && n < max; i++)
    {
        const APPLCALLS * a = &APPLCALLTABLE[i];
        /* L2Code.c's own test for "this APPLICATION has a call". */
        if (a->APPLCALL[0] <= 0x40) continue;
        struct FLEX_LOCAL_APP * e = &out[n];
        memset(e, 0, sizeof(*e));
        flex_normalize_callsign(a->APPLCALL, e->call, sizeof(e->call));
        if (!e->call[0]) continue;
        flex_trim_field(a->APPLALIAS_TEXT, sizeof(a->APPLALIAS_TEXT),
                        e->alias, sizeof(e->alias));
        flex_trim_field(a->APPLCMD, sizeof(a->APPLCMD), e->cmd,
                        sizeof(e->cmd));
        e->qual = a->APPLQUAL;
        e->num  = i + 1;
        n++;
    }
    return n;
}

/* Node base call, SSID and the SSID range our own record carries. */
static void flex_local_own(char * mybase, int baselen, int * my_ssid,
                           int * lo, int * hi)
{
    *my_ssid = 0;
    flex_own_base_call(mybase, baselen, my_ssid);
    flex_own_ssid_range(*my_ssid, lo, hi);
}

/* APPLICATION calls the range record carries (flex_local_reach "range")
   that have no FlexNetLocalCalls[] entry: call + node command, APPLICATION
   order. */
static int flex_local_range_apps(char out[][FLEXNET_MAX_CALLSIGN],
                                 char cmd[][14], int max)
{
    char mybase[20];
    int  my_ssid, lo, hi;
    flex_local_own(mybase, sizeof(mybase), &my_ssid, &lo, &hi);
    static struct FLEX_LOCAL_APP apps[NumberofAppls];
    int n_apps = flex_local_apps(apps, NumberofAppls);
    int n = 0;
    for (int i = 0; i < n_apps && n < max; i++)
    {
        if (flex_local_state_of(apps[i].call) >= 0) continue;
        if (strcmp(flex_local_reach(apps[i].call, -1, mybase, my_ssid, lo, hi),
                   "range") != 0)
            continue;
        snprintf(out[n], FLEXNET_MAX_CALLSIGN, "%s", apps[i].call);
        snprintf(cmd[n], 14, "%s", apps[i].cmd);
        n++;
    }
    return n;
}

/* TRUE when an APPLICATION alias (`C 2 !IQ2LB-6`, space padded, at most
   `len` bytes, not necessarily NUL-terminated) connects to `call`: one of
   its words after the first, with a leading `!` dropped, is `call`
   (case-insensitive, `CALL` = `CALL-0`). */
static BOOL flex_alias_targets(const char * alias, size_t len,
                               const char * call)
{
    if (!alias || !call || !call[0]) return FALSE;
    char want[FLEXNET_LOCAL_BASE_MAX + 1];
    int  wssid = 0;
    if (flex_split_call(call, want, sizeof(want), &wssid) < 0) return FALSE;
    size_t i = 0;
    int word = 0;
    while (i < len && alias[i])
    {
        while (i < len && (alias[i] == ' ' || alias[i] == '\t')) i++;
        size_t w = i;
        while (i < len && alias[i] && alias[i] != ' ' && alias[i] != '\t' &&
               alias[i] != '\r' && alias[i] != '\n')
            i++;
        if (i == w) { if (i < len && alias[i]) i++; continue; }
        if (word++ == 0) continue;           /* the verb: C, CONNECT, ATTACH */
        if (alias[w] == '!') w++;
        char tok[16];
        size_t tl = i - w;
        if (tl == 0 || tl >= sizeof(tok)) continue;
        memcpy(tok, alias + w, tl);
        tok[tl] = '\0';
        char base[FLEXNET_LOCAL_BASE_MAX + 1];
        int  ssid = 0;
        if (flex_split_call(tok, base, sizeof(base), &ssid) == 0 &&
            ssid == wssid && strcmp(base, want) == 0)
            return TRUE;
    }
    return FALSE;
}

/* The node command of the first APPLICATION whose alias connects to `call`
   into `cmd` ("" if none). */
static void flex_local_cmd_for(const char * call, char * cmd, size_t cmdlen)
{
    cmd[0] = '\0';
    for (int i = 0; i < NumberofAppls; i++)
    {
        const APPLCALLS * a = &APPLCALLTABLE[i];
        if (!flex_alias_targets(a->APPLALIASVAL, sizeof(a->APPLALIASVAL), call))
            continue;
        flex_trim_field(a->APPLCMD, sizeof(a->APPLCMD), cmd, cmdlen);
        if (cmd[0]) return;
    }
}

/* LOCALS: every destination this node answers or forwards for itself —
   the node, its APPLICATION calls and its FLEXNETEXTERNAL stations — and
   how FlexNet and NET/ROM reach each one. (X)Net's `LOcals`. */
void FlexNet_CmdLocals(TRANSPORTENTRY * Session, char * Bufferptr,
                       char * CmdTail, struct CMDX * CMD)
{
    (void)CmdTail;  /* no arguments */
    (void)CMD;
    FlexNet_Init();  /* lazy: resolves the local set on a node with no link */

    char mybase[20];
    int  my_ssid, lo, hi;
    flex_local_own(mybase, sizeof(mybase), &my_ssid, &lo, &hi);

    char node[FLEXNET_MAX_CALLSIGN], nalias[8], range[12];
    flex_normalize_callsign((unsigned char *)MYCALL, node, sizeof(node));
    flex_trim_field(MYALIASTEXT, 6, nalias, sizeof(nalias));
    if (lo == hi) snprintf(range, sizeof(range), "%d", lo);
    else          snprintf(range, sizeof(range), "%d-%d", lo, hi);

    Bufferptr = Cmdprintf(Session, Bufferptr,
        "Local destinations\r"
        "Call       Alias   Service           FlexNet     NET/ROM\r");
    Bufferptr = Cmdprintf(Session, Bufferptr,
        "%-10s %-7s %-17s %-11s %s\r", node, nalias, "node", range, "node");
    int shown = 1;

    static struct FLEX_LOCAL_APP apps[NumberofAppls];
    int n_apps = flex_local_apps(apps, NumberofAppls);
    for (int i = 0; i < n_apps; i++)
    {
        const struct FLEX_LOCAL_APP * a = &apps[i];
        if (strcasecmp(a->call, node) == 0) continue;
        char svc[24], nr[16];
        snprintf(svc, sizeof(svc), "%s (appl %d)", a->cmd, a->num);
        if (a->qual > 0 && a->alias[0]) snprintf(nr, sizeof(nr), "qual %d", a->qual);
        else                            snprintf(nr, sizeof(nr), "-");
        Bufferptr = Cmdprintf(Session, Bufferptr, "%-10s %-7s %-17s %-11s %s\r",
            a->call, a->alias, svc,
            flex_local_reach(a->call, flex_local_state_of(a->call), mybase,
                             my_ssid, lo, hi),
            nr);
        shown++;
    }

    for (int i = 0; i < FlexNetLocalCount; i++)
    {
        const struct FLEXNET_LOCAL_CALL * e = &FlexNetLocalCalls[i];
        if (!e->ext_port) continue;
        char call[16], svc[32];
        flex_local_format(i, call, sizeof(call));
        char ecmd[14];
        flex_local_cmd_for(call, ecmd, sizeof(ecmd));
        snprintf(svc, sizeof(svc), "%s (ext pt %d)", ecmd[0] ? ecmd : "-",
                 e->ext_port);
        Bufferptr = Cmdprintf(Session, Bufferptr, "%-10s %-7s %-17s %-11s %s\r",
            call, "", svc,
            flex_local_reach(call, e->state, mybase, my_ssid, lo, hi), "-");
        shown++;
    }

    Bufferptr = Cmdprintf(Session, Bufferptr, "%d local destinations\r",
                          shown);
    SendCommandReply(Session, REPLYBUFFER,
        (int)(Bufferptr - (char *)REPLYBUFFER));
}

/* TRUE when Session is a caller that connected at L2 straight to an
   APPLICATION's call or alias instead of the node. Mirrors the matching
   L2Code.c does when it routes such a SABM to the application. */
BOOL FlexNet_SessionIsDirectAppl(TRANSPORTENTRY * Session)
{
    if (!Session || Session->L4CIRCUITTYPE != (L2LINK | UPLINK)) return FALSE;
    struct _LINKTABLE * LINK = Session->L4TARGET.LINK;
    if (!LINK) return FALSE;
    if (CompareCalls(LINK->OURCALL, (UCHAR *)MYCALL) ||
        CompareAliases(LINK->OURCALL, MYALIAS))
        return FALSE;
    for (int i = 0; i < NumberofAppls; i++)
    {
        APPLCALLS * a = &APPLCALLTABLE[i];
        if (a->APPLCALL[0] <= 0x40) continue;
        if (CompareCalls(LINK->OURCALL, a->APPLCALL)) return TRUE;
        if (a->APPLALIAS[0] > 0x40 && CompareAliases(LINK->OURCALL, a->APPLALIAS))
            return TRUE;
        if (a->L2ALIAS[0] > 0x40 && CompareAliases(LINK->OURCALL, a->L2ALIAS))
            return TRUE;
    }
    return FALSE;
}

/* Drop every stand-alone `S` (stay) token after the first word of a
   connect tail ("HOST 1 S K" -> "HOST 1 K"), in place. A caller that
   connected straight to an application has no node prompt to return to:
   with S it was handed this node's prompt under the application's call
   when the application ended, instead of being disconnected. */
void FlexNet_StripStayFlag(char * tail)
{
    if (!tail) return;
    char * o = tail;
    const char * p = tail;
    int word = 0;
    while (*p)
    {
        if (strchr(" \t\r\n", *p))
        {
            *o++ = *p++;
            continue;
        }
        const char * w = p;
        while (*p && !strchr(" \t\r\n", *p)) p++;
        if (word++ > 0 && p - w == 1 && (w[0] == 'S' || w[0] == 's'))
        {
            while (*p == ' ') p++;   /* and the blanks after it */
            continue;
        }
        while (w < p) *o++ = *w++;
    }
    *o = '\0';
}
