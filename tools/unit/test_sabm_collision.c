/* v2.12: a neighbour's SABM that crosses our own on a FlexNet link the
 * link keeper is opening is taken as the connection. Stock L2 answers it
 * with UA and stays in state 2, which left a link half-open for 83 s
 * after a neighbour restart (QA v2.6.0).
 *
 * Every other case must keep stock behaviour: a user's downlink connect
 * (a circuit is waiting on the link), a non-FlexNet station, and every
 * L2 state but 2. The L2 states are LinBPQ's: 1 XID sent, 2 SABM sent,
 * 3 FRMR, 4 DISC sent, 5/6 connected.
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <stdio.h>

typedef int BOOL;
#define TRUE  1
#define FALSE 0

#include "extracted_sabm_collision.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}

int main(void)
{
    ok(FlexNet_AcceptSabmCollision(2, FALSE, TRUE),
       "keeper link in state 2, FlexNet neighbour: accept");

    ok(!FlexNet_AcceptSabmCollision(2, TRUE, TRUE),
       "user downlink waiting on the link: stock");
    ok(!FlexNet_AcceptSabmCollision(2, FALSE, FALSE),
       "not a FlexNet neighbour: stock");

    for (int st = 0; st <= 6; st++)
    {
        if (st == 2) continue;
        char what[48];
        snprintf(what, sizeof(what), "state %d: stock", st);
        ok(!FlexNet_AcceptSabmCollision(st, FALSE, TRUE), what);
    }

    printf("test_sabm_collision: %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
