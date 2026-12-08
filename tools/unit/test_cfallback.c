/* v2.12 FLEXNETCFALLBACK: when is a NET/ROM connect that retried out
 * tried again over FlexNet?
 *
 * Only a plain `C <call>` from a waiting user, to a call FlexNet routes,
 * with the switch on. A NET/ROM-X service connect (`C 12@NODE`) names an
 * application FlexNet cannot address, and a spy connect (`Z`) changes the
 * calling callsign, so both keep stock behaviour.
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <stdio.h>

typedef int BOOL;
#define TRUE  1
#define FALSE 0

#include "extracted_cfallback.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}

int main(void)
{
    ok(FlexNet_CFallbackWanted(TRUE, -1, FALSE, TRUE, 3),
       "plain connect, FlexNet route on port 3: retry");
    ok(FlexNet_CFallbackWanted(TRUE, -1, FALSE, TRUE, 1),
       "port 1 is a route");

    ok(!FlexNet_CFallbackWanted(FALSE, -1, FALSE, TRUE, 3), "switched off");
    ok(!FlexNet_CFallbackWanted(TRUE, 0, FALSE, TRUE, 3), "service 0");
    ok(!FlexNet_CFallbackWanted(TRUE, 12, FALSE, TRUE, 3), "service 12");
    ok(!FlexNet_CFallbackWanted(TRUE, -1, TRUE, TRUE, 3), "spy connect");
    ok(!FlexNet_CFallbackWanted(TRUE, -1, FALSE, FALSE, 3),
       "no user waiting (partner moved on)");
    ok(!FlexNet_CFallbackWanted(TRUE, -1, FALSE, TRUE, 0),
       "no FlexNet route");
    ok(!FlexNet_CFallbackWanted(TRUE, -1, FALSE, TRUE, -1),
       "FindRoute error");

    printf("test_cfallback: %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
