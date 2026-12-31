/* B-4 (v2.6.1): `C <call>` and `D <call>` use the cheapest D-table row
 * that covers the target, counted from here — not the first row in table
 * order. Overlapping rows for one callsign are normal: (X)Net itself
 * advertises IQ2LB 0-0 and IQ2LB 0-5.
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <time.h>

#define FLEXNET_MAX_CALLSIGN   10
#define FLEXNET_RTT_INFINITY   60000
#define FLEXNET_MAX_SESSIONS   8
static int g_flex_max_sessions = FLEXNET_MAX_SESSIONS;
#define FLEXNET_MAX_PATH_HOPS  8

typedef int BOOL;
#define TRUE  1
#define FALSE 0

struct FLEXNET_SESSION
{
    BOOL active;
    int  our_link_time, lt_sample_count, peer_link_time, peer_lt_count;
};
static struct FLEXNET_SESSION FlexNetSessions[FLEXNET_MAX_SESSIONS];

/* Rows named NBR1 / NBR2 are the own rows of the neighbours on sessions
   1 / 2 (flex_offer_cost prices those at the link's Q/T). */
static BOOL flex_dest_is_session_peer(int si, const char * call, int lo, int hi)
{
    (void)lo; (void)hi;
    return (si == 1 && strcmp(call, "NBR1") == 0) ||
           (si == 2 && strcmp(call, "NBR2") == 0);
}
static int flex_sess_link_opts(int si) { (void)si; return 0; }
static int flex_link_opts_cost(int opts, int rtt) { (void)opts; return rtt; }

#include "extracted_best_dest.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}

static int row(const char * call, int lo, int hi, int rtt, int via)
{
    struct FLEXNET_DEST_ENTRY * d = &FlexNetDests[FlexNetDestCount];
    memset(d, 0, sizeof(*d));
    snprintf(d->callsign, sizeof(d->callsign), "%s", call);
    d->ssid_lo = lo;
    d->ssid_hi = hi;
    d->rtt = rtt;
    d->via_session_idx = via;
    return FlexNetDestCount++;
}

static void reset(void)
{
    memset(FlexNetSessions, 0, sizeof(FlexNetSessions));
    FlexNetDestCount = 0;
    FlexNetSessions[1].active = TRUE;  FlexNetSessions[1].our_link_time = 2;
    FlexNetSessions[2].active = TRUE;  FlexNetSessions[2].our_link_time = 2;
}

static void test_cheapest_overlapping_row(void)
{
    reset();
    row("IQ2LB", 0, 5, 2254, 1);               /* arrived first */
    int cheap = row("IQ2LB", 0, 0, 19, 1);
    ok(flex_find_dest_for_target("IQ2LB") == cheap, "IQ2LB: 0-0 at 19, not 0-5");
    ok(flex_find_dest_for_target("IQ2LB-0") == cheap, "IQ2LB-0 likewise");
    ok(flex_find_best_dest("IQ2LB", 3) == 0, "IQ2LB-3: only 0-5 covers it");
}

static void test_ssid_and_infinity(void)
{
    reset();
    row("IR2UFV", 0, 0, 1, 1);
    int wide = row("IR2UFV", 0, 8, 4, 2);
    row("IR2UFV", 0, 8, FLEXNET_RTT_INFINITY, 1);
    ok(flex_find_dest_for_target("IR2UFV-8") == wide, "SSID 8: only 0-8 covers");
    ok(flex_find_dest_for_target("IR2UFV-9") == -1, "SSID 9: no row covers");
    ok(flex_find_dest_for_target("NOSUCH") == -1, "unknown call");
    ok(flex_find_dest_for_target("") == -1, "empty target");
}

/* v2.14.1 — a bare call is SSID 0 (ConvFromAX25 never writes "-0").
   IW2OHX-13 2026-12-30: IQ2LB 6-6 at 2 (an external) beside 0-3 at 33;
   C IQ2LB went to 6-6 and C BY COST saw cost 2 against NET/ROM. */
static void test_bare_call_is_ssid0(void)
{
    reset();
    row("IQ2LB", 6, 6, 2, 1);
    row("IQ2LB", 4, 5, 52, 1);
    int base = row("IQ2LB", 0, 3, 33, 1);
    ok(flex_find_dest_for_target("IQ2LB") == base, "IQ2LB: 0-3, not 6-6");
    ok(flex_find_dest_for_target("IQ2LB-0") == base, "IQ2LB-0: 0-3");
    ok(flex_find_dest_for_target("IQ2LB-6") == 0, "IQ2LB-6: the 6-6 row");
    reset();
    row("NODEX", 2, 2, 5, 1);
    ok(flex_find_dest_for_target("NODEX") == -1, "no row covers SSID 0");
    ok(flex_find_best_dest("NODEX", -1) == 0, "ssid -1 still = any (D fallback)");
}

/* v2.15 — rows compare as received; the slow link to NODEB is already
   in NODEB's offer. Only a neighbour's own row is priced at its link. */
static void test_offer_as_received(void)
{
    reset();
    FlexNetSessions[1].our_link_time = 50;      /* slow RF neighbour */
    int first = row("DEST", 0, 15, 10, 1);
    row("DEST", 0, 15, 20, 2);
    ok(flex_find_dest_for_target("DEST") == first, "10 beats 20, as received");

    FlexNetSessions[1].lt_sample_count = 1;
    FlexNetSessions[1].peer_link_time = 50;
    FlexNetSessions[1].peer_lt_count = 1;
    row("NBR1", 0, 15, 1, 1);                   /* own row: Q/T 50 */
    int via2 = row("NBR1", 0, 15, 20, 2);
    ok(flex_find_dest_for_target("NBR1") == via2,
       "neighbour's own row costs its link Q/T (50) and loses to 20");
}

static void test_tie_keeps_table_order(void)
{
    reset();
    int first = row("DEST", 0, 15, 10, 1);
    row("DEST", 0, 15, 10, 2);
    ok(flex_find_dest_for_target("DEST") == first, "tie: first row kept");
}

int main(void)
{
    test_cheapest_overlapping_row();
    test_ssid_and_infinity();
    test_bare_call_is_ssid0();
    test_offer_as_received();
    test_tie_keeps_table_order();
    printf("test_best_dest: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
