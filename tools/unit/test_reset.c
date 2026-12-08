/* v2.12 FLRESET: the sysop's routing reset (PROTOCOL_SPEC §5.3.8).
 *
 * Pins the three pure pieces of the command: the argument parser, the
 * match of a typed callsign against a link callsign as ConvFromAX25
 * prints it, and the wait for the neighbour's answer (after which the
 * table goes out anyway).
 *
 * Extracted verbatim from FlexNetCode.c by tools/unit/extract.sh.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef int BOOL;
#define TRUE  1
#define FALSE 0

#include "extracted_reset.inc"

static int failures = 0, checks = 0;
static void ok(int cond, const char * what)
{
    checks++;
    if (!cond) { failures++; printf("  FAIL: %s\n", what); }
}

static int parse(const char * t, char * call, int * ssid, int * port)
{
    return flex_parse_reset_args(t, call, 8, ssid, port);
}

static void test_parse(void)
{
    char c[8];
    int s, p;

    ok(parse("IR2UFV\r", c, &s, &p) == 0 && strcmp(c, "IR2UFV") == 0 &&
       s == 0 && p == 0, "bare call = SSID 0, any port");
    ok(parse("iw2ohx-14", c, &s, &p) == 0 && strcmp(c, "IW2OHX") == 0 &&
       s == 14 && p == 0, "lower case, SSID");
    ok(parse("  NODEB-2  3 \r", c, &s, &p) == 0 && s == 2 && p == 3,
       "call and port, extra spaces");
    ok(parse("NODEB 14", c, &s, &p) == 0 && s == 0 && p == 14, "port 14");

    ok(parse("", c, &s, &p) == -1, "empty");
    ok(parse("\r", c, &s, &p) == -1, "CR only");
    ok(parse(NULL, c, &s, &p) == -1, "NULL tail");

    ok(parse("TOOLONG1", c, &s, &p) == -2, "7-char call");
    ok(parse("NODE-16", c, &s, &p) == -2, "SSID 16");
    ok(parse("NODE-", c, &s, &p) == -2, "dash, no SSID");
    ok(parse("NODE-123", c, &s, &p) == -2, "3-digit SSID");
    ok(parse("NODE 0", c, &s, &p) == -2, "port 0");
    ok(parse("NODE 123", c, &s, &p) == -2, "3-digit port");
    ok(parse("NODE 3 X", c, &s, &p) == -2, "trailing junk");
    ok(parse("NODE/3", c, &s, &p) == -2, "bad separator");
    ok(parse("-3", c, &s, &p) == -2, "no call");
    ok(flex_parse_reset_args("NODE", c, 6, &s, &p) == -2, "buffer too short");
}

static void test_match(void)
{
    ok(flex_reset_call_match("IR2UFV", "IR2UFV", 0), "SSID 0 link");
    ok(!flex_reset_call_match("IR2UFV-3", "IR2UFV", 0), "bare call != -3");
    ok(flex_reset_call_match("IW2OHX-14", "IW2OHX", 14), "SSID link");
    ok(!flex_reset_call_match("IW2OHX-14", "IW2OHX", 1), "-1 != -14");
    ok(!flex_reset_call_match("IW2OHX-1", "IW2OHX", 14), "-14 != -1");
    ok(!flex_reset_call_match("IR2UFVX", "IR2UFV", 0), "prefix only");
    ok(!flex_reset_call_match("IR2", "IR2UFV", 0), "shorter link call");
    ok(!flex_reset_call_match("", "IR2UFV", 0), "empty link call");
    ok(!flex_reset_call_match("IR2UFV", "", 0), "empty typed call");
    ok(!flex_reset_call_match(NULL, "IR2UFV", 0), "NULL link call");
}

static void test_state(void)
{
    ok(flex_reset_state(0, 1000) == FLEX_RESET_NONE, "none pending");
    ok(flex_reset_state(1000, 1000) == FLEX_RESET_WAITING, "just sent");
    ok(flex_reset_state(1000, 1000 + FLEXNET_RESET_WAIT - 1) ==
       FLEX_RESET_WAITING, "one second inside the wait");
    ok(flex_reset_state(1000, 1000 + FLEXNET_RESET_WAIT) ==
       FLEX_RESET_EXPIRED, "exactly at the wait");
    ok(flex_reset_state(5000, 1000) == FLEX_RESET_EXPIRED,
       "clock stepped back: expire, never wedge");
}

int main(void)
{
    test_parse();
    test_match();
    test_state();
    printf("test_reset: %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
