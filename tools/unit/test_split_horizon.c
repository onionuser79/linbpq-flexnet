/* v2.12.1: when may a destination go back to the peer that taught it?
 *
 * flex_split_horizon_lets_through() is the exception to the
 * destination-level split horizon in flex_advertise_check(): an echo of
 * the peer's own route cannot cost less than the peer's report, so only
 * a route under half of that report is offered back.
 *
 * The live case (2026-12-21): the peer reported 2589 over a penalised
 * backup link, our route cost 19, and the old rule never offered it.
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#define FLEXNET_MAX_CALLSIGN          10
#define FLEXNET_RTT_INFINITY          60000
#define FLEXNET_MAX_SESSIONS          4
#define FLEXNET_MAX_LEARNED_PER_NEIGHBOUR 4

typedef int BOOL;
#define TRUE  1
#define FALSE 0

#include "extracted_split_horizon_types.inc"

struct FLEXNET_LEARNED_STATE FlexNetLearned[FLEXNET_MAX_SESSIONS];
#include "unit_learned_store.h"

#include "extracted_split_horizon.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}

static void learn(int peer, const char * call, int lo, int hi, int rtt)
{
    struct FLEXNET_LEARNED_STATE * st = &FlexNetLearned[peer];
    struct FLEXNET_LEARNED_ROUTE * r = &st->routes[st->count++];
    memset(r, 0, sizeof(*r));
    snprintf(r->dest_call, sizeof(r->dest_call), "%s", call);
    r->ssid_lo = lo;
    r->ssid_hi = hi;
    r->rtt_at_neighbour = rtt;
}

static void test_live_case_offered(void)
{
    ok(flex_split_horizon_lets_through(19, 2589, FALSE),
       "19 vs peer 2589: offered");
    ok(flex_split_horizon_lets_through(19, 2589, TRUE),
       "19 vs peer 2589, already told: still offered");
}

static void test_echo_never_offered(void)
{
    /* An echo through a third peer costs at least the peer's report. */
    ok(!flex_split_horizon_lets_through(30, 30, FALSE), "equal: blocked");
    ok(!flex_split_horizon_lets_through(45, 30, FALSE), "worse: blocked");
    ok(!flex_split_horizon_lets_through(45, 30, TRUE),
       "worse, told before: blocked (caller retracts)");
}

static void test_half_boundary(void)
{
    ok(!flex_split_horizon_lets_through(50, 100, FALSE), "exactly half: blocked");
    ok(flex_split_horizon_lets_through(49, 100, FALSE), "under half: offered");
    ok(!flex_split_horizon_lets_through(1, 2, FALSE), "1 vs 2: blocked");
    ok(!flex_split_horizon_lets_through(0, 1, FALSE),
       "our cost 0 (a withdrawal on the wire): blocked");
    ok(flex_split_horizon_lets_through(1000, 2001, FALSE), "1000 vs 2001: offered");
    ok(!flex_split_horizon_lets_through(29999, 59998, FALSE),
       "large exact half: blocked, no overflow");
    ok(flex_split_horizon_lets_through(1, 3, FALSE), "1 vs 3: offered");
}

static void test_peer_withdrawal(void)
{
    ok(!flex_split_horizon_lets_through(19, FLEXNET_RTT_INFINITY, FALSE),
       "peer withdrew, never told: blocked (no new offer on a withdrawal)");
    ok(flex_split_horizon_lets_through(19, FLEXNET_RTT_INFINITY, TRUE),
       "peer withdrew after moving to us: keep offering (no flap)");
}

static void test_our_route_unusable(void)
{
    ok(!flex_split_horizon_lets_through(FLEXNET_RTT_INFINITY, 2589, TRUE),
       "our route infinite: blocked");
    ok(!flex_split_horizon_lets_through(FLEXNET_RTT_INFINITY,
                                        FLEXNET_RTT_INFINITY, TRUE),
       "both infinite: blocked");
    ok(!flex_split_horizon_lets_through(-1, 2589, FALSE),
       "no route (-1): blocked");
}

static void test_peer_never_reported(void)
{
    ok(!flex_split_horizon_lets_through(19, -1, FALSE), "peer silent: blocked");
    ok(!flex_split_horizon_lets_through(19, -1, TRUE),
       "peer silent, told before: blocked");
}

static void test_learned_rtt_lookup(void)
{
    memset(FlexNetLearned, 0, sizeof(FlexNetLearned));
    unit_bind_learned();
    learn(1, "IQ2LB", 4, 5, 2589);
    learn(1, "IQ2LB", 0, 3, 12);
    learn(2, "IQ2LB", 4, 5, 19);
    ok(flex_learned_rtt(1, "IQ2LB", 4, 5) == 2589, "peer 1 range 4-5");
    ok(flex_learned_rtt(1, "IQ2LB", 0, 3) == 12, "peer 1 range 0-3");
    ok(flex_learned_rtt(2, "IQ2LB", 4, 5) == 19, "peer 2 own table");
    ok(flex_learned_rtt(1, "IQ2LB", 0, 5) == -1,
       "overlapping range is a different route");
    ok(flex_learned_rtt(1, "IQ2LB", 4, 4) == -1, "sub-range: no match");
    ok(flex_learned_rtt(1, "IQ2LC", 4, 5) == -1, "other call: no match");
    ok(flex_learned_rtt(0, "IQ2LB", 4, 5) == -1, "peer with empty table");
    ok(flex_learned_rtt(-1, "IQ2LB", 4, 5) == -1, "negative index");
    ok(flex_learned_rtt(FLEXNET_MAX_SESSIONS, "IQ2LB", 4, 5) == -1,
       "index past the end");
    ok(flex_learned_rtt(1, "", 4, 5) == -1, "empty call");
    ok(flex_learned_rtt(1, NULL, 4, 5) == -1, "NULL call");
    learn(3, "IQ2LB", 4, 5, FLEXNET_RTT_INFINITY);
    ok(flex_learned_rtt(3, "IQ2LB", 4, 5) == FLEXNET_RTT_INFINITY,
       "withdrawal record returned as infinity");
}

int main(void)
{
    test_live_case_offered();
    test_echo_never_offered();
    test_half_boundary();
    test_peer_withdrawal();
    test_our_route_unusable();
    test_peer_never_reported();
    test_learned_rtt_lookup();
    printf("test_split_horizon: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
