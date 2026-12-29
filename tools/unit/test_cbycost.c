/* v2.14 FLEXNETCBYCOST: which way does `C <call>` go when the call is in
 * both the NET/ROM and the FlexNet table?
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <stdio.h>

typedef int BOOL;
#define TRUE  1
#define FALSE 0

#include "extracted_cbycost.inc"

static int failures = 0, checks = 0;
static void eq(int got, int want, const char * what)
{
    checks++;
    if (got != want)
    {
        failures++;
        printf("  FAIL: %s: got %d, want %d\n", what, got, want);
    }
}

int main(void)
{
    /* Hop estimate from quality: neighbour's own quality is one hop,
       each further hop x192/256, nearest step wins. */
    eq(FlexNet_NetromQualityCost(192, 192, 10), 10, "q=Qn: 1 hop");
    eq(FlexNet_NetromQualityCost(200, 192, 10), 10, "q>Qn: 1 hop");
    eq(FlexNet_NetromQualityCost(192, 255, 10), 20, "AXIP 255 -> 192: 2 hops");
    eq(FlexNet_NetromQualityCost(144, 192, 10), 20, "192 -> 144: 2 hops");
    eq(FlexNet_NetromQualityCost(100, 192, 10), 30, "192 -> 100: 3 hops");
    eq(FlexNet_NetromQualityCost(150, 192, 10), 20, "150 nearer 144 than 192");
    eq(FlexNet_NetromQualityCost(170, 192, 10), 10, "170 nearer 192 than 144");
    eq(FlexNet_NetromQualityCost(1, 255, 10), 170, "quality 1: 17 hops, finite");
    eq(FlexNet_NetromQualityCost(1, 1, 10), 10, "Qn 1, q 1: 1 hop");
    eq(FlexNet_NetromQualityCost(0, 192, 10), -1, "quality 0 unusable");
    eq(FlexNet_NetromQualityCost(-5, 192, 10), -1, "negative quality");
    eq(FlexNet_NetromQualityCost(100, 0, 10), 10, "unknown Qn: own quality");
    eq(FlexNet_NetromQualityCost(100, 300, 10), 10, "bad Qn: own quality");
    eq(FlexNet_NetromQualityCost(144, 192, 0), 0, "hop cost 0");
    eq(FlexNet_NetromQualityCost(144, 192, -1), -1, "negative hop cost");
    eq(FlexNet_NetromQualityCost(1, 255, 6000), 59999, "clamped below infinity");

    /* INP3: one way 10 ms -> round trip 100 ms, at least 1. */
    eq(FlexNet_Inp3Cost(0), 1, "STT 0 -> 1");
    eq(FlexNet_Inp3Cost(2), 1, "STT 20 ms -> RTT 40 ms -> 1");
    eq(FlexNet_Inp3Cost(25), 5, "STT 250 ms -> 5");
    eq(FlexNet_Inp3Cost(3225), 645, "STT 32.25 s -> 645");
    eq(FlexNet_Inp3Cost(59999), 12000, "largest finite");
    eq(FlexNet_Inp3Cost(60000), -1, "60000 = withdrawn");
    eq(FlexNet_Inp3Cost(-1), -1, "negative");

    /* Decision: FlexNet only when strictly cheaper; a tie stays NET/ROM. */
    eq(FlexNet_CPrefersFlexNet(TRUE, 20, 5), TRUE, "FlexNet cheaper");
    eq(FlexNet_CPrefersFlexNet(TRUE, 5, 20), FALSE, "NET/ROM cheaper");
    eq(FlexNet_CPrefersFlexNet(TRUE, 10, 10), FALSE, "tie -> NET/ROM");
    eq(FlexNet_CPrefersFlexNet(TRUE, -1, 10), TRUE, "no NET/ROM route");
    eq(FlexNet_CPrefersFlexNet(TRUE, 10, -1), FALSE, "no FlexNet route");
    eq(FlexNet_CPrefersFlexNet(TRUE, -1, -1), FALSE, "neither");
    eq(FlexNet_CPrefersFlexNet(TRUE, 10, 60000), FALSE, "FlexNet infinity");
    eq(FlexNet_CPrefersFlexNet(FALSE, 20, 5), FALSE, "switched off");
    eq(FlexNet_CPrefersFlexNet(TRUE, 0, 0), FALSE, "both 0: tie");

    printf("test_cbycost: %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
